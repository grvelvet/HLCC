#!/usr/bin/env python3
"""All-in-one HLCC dictionary tool for GoldSrc modders.

Matches HLCC's exact TSV formats (see src/core/database.cpp):
  - subtitles_<lang>.tsv : UTF-8 TSV, `#` comments, 3 columns: key\tduration_ms\ttext
  - titles_<lang>.tsv    : UTF-8 TSV, `#` comments, 2 columns: KEY\tTEXT_WITH_\\n

Commands:
  init <mod_dir>                Create starter subtitles_en.tsv, subtitles_ru.tsv, titles_ru.tsv
  build <sound_src> <out_tsv>   Scan sound folder or .zip, run Whisper, build/merge subtitles TSV
  check <path> [--fix]          Validate subtitles_*.tsv / titles_*.tsv (and optionally clean BOM/CRLF)
  probe <mod_dir>               Inspect GoldSrc mod folder (sound/ files vs existing subtitles_*.tsv)
"""

from __future__ import annotations

import argparse
import io
import os
import shutil
import sys
import sysconfig
import wave
import zipfile
from pathlib import Path

AUDIO_EXTS = {".wav", ".mp3", ".ogg", ".flac"}
HALLUCINATIONS = {
    "", ".", "..", "...", "you", "you.", "thank you", "thank you.",
    "thanks for watching", "thanks for watching.", "bye", "bye.",
    "subtitles by", "amara.org",
}


def normalize_key(raw: str) -> str:
    s = raw.strip()
    while s and s[0] in "!*#@/\\":
        s = s[1:]
    s = s.replace("\\", "/").lower()
    if s.startswith("sound/"):
        s = s[6:]
    if s.endswith(".wav") or s.endswith(".mp3"):
        s = s[:-4]
    return s


def add_nvidia_dll_dirs() -> None:
    for sp in (sysconfig.get_path("purelib"), sysconfig.get_path("platlib")):
        if not sp:
            continue
        for sub in ("nvidia/cublas/bin", "nvidia/cudnn/bin"):
            p = Path(sp) / sub
            if p.is_dir():
                if hasattr(os, "add_dll_directory"):
                    os.add_dll_directory(str(p))
                os.environ["PATH"] = str(p) + os.pathsep + os.environ.get("PATH", "")


def clean_cell(text: str) -> str:
    return " ".join(text.replace("\t", " ").replace("\r", " ").replace("\n", " ").split())


def is_placeholder(val: str) -> bool:
    v = val.strip()
    return not v or v.startswith("[TODO") or v == "[SFX]"


def is_hallucination(text: str) -> bool:
    t = clean_cell(text).lower()
    return t in HALLUCINATIONS or len(t) <= 1


def decode_audio_bytes(raw: bytes, ext: str) -> tuple[bytes, int, int, int] | None:
    if ext.lower() == ".wav":
        try:
            with wave.open(io.BytesIO(raw), "rb") as w:
                ch = w.getnchannels()
                bps = w.getsampwidth() * 8
                sr = w.getframerate()
                pcm = w.readframes(w.getnframes())
                if bps in (8, 16):
                    return pcm, sr, ch, bps
        except wave.Error:
            pass
    try:
        import av  # type: ignore

        container = av.open(io.BytesIO(raw))
        stream = next((s for s in container.streams if s.type == "audio"), None)
        if stream is None:
            return None
        sr = stream.rate or 22050
        resampler = av.AudioResampler(format="s16", layout="mono", rate=sr)
        chunks: list[bytes] = []
        for frame in container.decode(stream):
            for rf in resampler.resample(frame):
                chunks.append(bytes(rf.planes[0]))
        return b"".join(chunks), sr, 1, 16
    except Exception:
        return None


def pcm_to_float16k(pcm: bytes, sr: int, channels: int, bps: int):
    import numpy as np  # type: ignore

    if bps == 16:
        arr = np.frombuffer(pcm, dtype=np.int16).astype(np.float32) / 32768.0
    else:
        arr = (np.frombuffer(pcm, dtype=np.uint8).astype(np.float32) - 128.0) / 128.0
    if channels > 1:
        frames = len(arr) // channels
        arr = arr[: frames * channels].reshape(frames, channels).mean(axis=1)
    if len(arr) == 0 or sr == 16000:
        return arr
    new_len = max(1, int(round(len(arr) * 16000.0 / float(sr))))
    x_old = np.linspace(0.0, 1.0, len(arr), endpoint=False)
    x_new = np.linspace(0.0, 1.0, new_len, endpoint=False)
    return np.interp(x_new, x_old, arr).astype(np.float32)


def load_whisper(model_name: str, device_pref: str):
    add_nvidia_dll_dirs()
    from faster_whisper import WhisperModel  # type: ignore

    candidates = (
        [(device_pref, "float16" if device_pref == "cuda" else "int8")]
        if device_pref != "auto"
        else [("cuda", "float16"), ("cuda", "int8_float16"), ("cpu", "int8")]
    )
    last_err: Exception | None = None
    for dev, comp in candidates:
        try:
            print(f"Loading Whisper '{model_name}' on {dev} ({comp})...")
            return WhisperModel(model_name, device=dev, compute_type=comp)
        except Exception as exc:
            last_err = exc
    raise RuntimeError(f"Failed to load Whisper model '{model_name}': {last_err}")


def iter_audio_sources(src: Path):
    if src.is_file() and src.suffix.lower() == ".zip":
        with zipfile.ZipFile(src, "r") as zf:
            for info in sorted(zf.infolist(), key=lambda i: i.filename.lower()):
                if info.is_dir():
                    continue
                ext = Path(info.filename).suffix.lower()
                if ext in AUDIO_EXTS:
                    yield info.filename.replace("\\", "/"), zf.read(info.filename), ext
        return
    if src.is_dir():
        files = sorted(
            (p for p in src.rglob("*") if p.is_file() and p.suffix.lower() in AUDIO_EXTS),
            key=lambda p: p.as_posix().lower(),
        )
        for p in files:
            yield p.relative_to(src).as_posix(), p.read_bytes(), p.suffix.lower()
        return
    raise FileNotFoundError(f"Audio source must be a directory or .zip archive: {src}")


def validate_subtitles_tsv(path: Path) -> int:
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
    except UnicodeDecodeError as exc:
        print(f"ERROR ({path.name}): Not valid UTF-8: {exc}")
        return 1
    seen: set[str] = set()
    errors = 0
    count = 0
    for line_no, raw in enumerate(lines, start=1):
        s = raw.lstrip("\ufeff")
        if not s.strip() or s.lstrip().startswith("#"):
            continue
        cols = s.split("\t", 2)
        if len(cols) < 3:
            print(f"{path.name}:{line_no}: expected 3 tab columns (key\\tduration_ms\\ttext)")
            errors += 1
            continue
        key = normalize_key(cols[0])
        if not key:
            print(f"{path.name}:{line_no}: empty key")
            errors += 1
        elif key in seen:
            print(f"{path.name}:{line_no}: duplicate normalized key '{key}'")
            errors += 1
        seen.add(key)
        try:
            dur = int(cols[1].strip())
            if dur < 0:
                print(f"{path.name}:{line_no} ({key}): duration_ms must be >= 0")
                errors += 1
        except ValueError:
            print(f"{path.name}:{line_no} ({key}): invalid duration_ms '{cols[1]}'")
            errors += 1
        if not cols[2].strip():
            print(f"{path.name}:{line_no} ({key}): empty text")
            errors += 1
        count += 1
    print(f"Checked {count} rows in {path}: {errors} error(s)")
    return 1 if errors else 0


def validate_titles_tsv(path: Path) -> int:
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
    except UnicodeDecodeError as exc:
        print(f"ERROR ({path.name}): Not valid UTF-8: {exc}")
        return 1
    seen: set[str] = set()
    errors = 0
    count = 0
    for line_no, raw in enumerate(lines, start=1):
        s = raw.lstrip("\ufeff")
        if not s.strip() or s.lstrip().startswith("#"):
            continue
        cols = s.split("\t", 1)
        if len(cols) < 2:
            print(f"{path.name}:{line_no}: expected 2 tab columns (KEY\\tTEXT)")
            errors += 1
            continue
        key = cols[0].strip()
        if not key:
            print(f"{path.name}:{line_no}: empty key")
            errors += 1
        elif key in seen:
            print(f"{path.name}:{line_no}: duplicate title key '{key}'")
            errors += 1
        seen.add(key)
        if not cols[1].strip():
            print(f"{path.name}:{line_no} ({key}): empty text")
            errors += 1
        count += 1
    print(f"Checked {count} rows in {path}: {errors} error(s)")
    return 1 if errors else 0


def cmd_init(args: argparse.Namespace) -> int:
    out = Path(args.mod_dir)
    out.mkdir(parents=True, exist_ok=True)
    templates = {
        "subtitles_en.tsv": "# HLCC English Subtitles (UTF-8 TSV: key\\tduration_ms\\ttext)\nexample/line1\t2500\tSample line.\n",
        "subtitles_ru.tsv": "# HLCC Russian Subtitles (UTF-8 TSV: key\\tduration_ms\\ttext)\nexample/line1\t2500\tПример реплики.\n",
        "titles_ru.tsv": "# HLCC HUD Titles (UTF-8 TSV: KEY\\tTEXT_WITH_\\n)\nEXAMPLE_TITLE\tПРИМЕР ЗАГОЛОВКА\\nВТОРАЯ СТРОКА\n",
    }
    for name, body in templates.items():
        p = out / name
        if p.exists():
            print(f"[skip] {p} already exists")
        else:
            p.write_text(body, encoding="utf-8")
            print(f"[ok] created {p}")
    return 0


def cmd_build(args: argparse.Namespace) -> int:
    src = Path(args.sound_src)
    out_tsv = Path(args.out_tsv)
    out_tsv.parent.mkdir(parents=True, exist_ok=True)

    model = None if args.no_whisper else load_whisper(args.model, args.device)
    generated: list[tuple[str, int, str]] = []
    total = 0
    recognized = 0

    for rel_path, raw, ext in iter_audio_sources(src):
        total += 1
        decoded = decode_audio_bytes(raw, ext)
        if decoded is None:
            print(f"[skip] cannot decode {rel_path}")
            continue
        pcm, sr, ch, bps = decoded
        frame_bytes = ch * (bps // 8)
        dur_ms = int(round((len(pcm) // frame_bytes) * 1000.0 / float(sr))) if (sr > 0 and frame_bytes > 0) else 0
        if dur_ms <= 0:
            continue

        key = normalize_key(rel_path)
        text = f"[TODO:{Path(rel_path).stem}]"
        if dur_ms < args.min_speech_ms:
            text = "[SFX]"
        elif model is not None:
            audio16k = pcm_to_float16k(pcm, sr, ch, bps)
            segs, _ = model.transcribe(
                audio16k,
                language=args.lang,
                initial_prompt=args.prompt or None,
                vad_filter=True,
                beam_size=5,
            )
            joined = clean_cell(" ".join(s.text.strip() for s in segs if s.text.strip()))
            if joined and not is_hallucination(joined):
                text = f"[{args.role}] {joined}" if args.role else joined
                recognized += 1

        generated.append((key, dur_ms, text))
        if total % 50 == 0:
            print(f"  processed {total} files (recognized={recognized})...")

    comments: list[str] = []
    rows: list[list[str]] = []
    by_key: dict[str, int] = {}
    if out_tsv.exists():
        for raw_line in out_tsv.read_text(encoding="utf-8-sig").splitlines():
            if not raw_line.strip():
                continue
            if raw_line.lstrip().startswith("#"):
                comments.append(raw_line)
                continue
            cols = raw_line.split("\t", 2)
            if len(cols) < 3:
                continue
            k = normalize_key(cols[0])
            by_key[k] = len(rows)
            rows.append([k, cols[1].strip(), cols[2]])
    if not comments:
        comments.append("# HLCC Subtitles (UTF-8 TSV: key\\tduration_ms\\ttext)")

    added = 0
    updated = 0
    for key, dur_ms, text in generated:
        idx = by_key.get(key)
        if idx is None:
            by_key[key] = len(rows)
            rows.append([key, str(dur_ms), text])
            added += 1
        else:
            cur = rows[idx]
            changed = False
            if cur[1] != str(dur_ms):
                cur[1] = str(dur_ms)
                changed = True
            if is_placeholder(cur[2]) and not is_placeholder(text):
                cur[2] = text
                changed = True
            if changed:
                updated += 1

    if out_tsv.exists():
        shutil.copy2(out_tsv, out_tsv.with_suffix(".tsv.bak"))
    out_lines = comments + ["\t".join(r) for r in rows]
    out_tsv.write_text("\n".join(out_lines) + "\n", encoding="utf-8")
    print(f"Saved {out_tsv} (total={len(rows)}, added={added}, updated={updated}, recognized={recognized})")
    return validate_subtitles_tsv(out_tsv)


def cmd_check(args: argparse.Namespace) -> int:
    target = Path(args.path)
    if target.is_file():
        files = [target]
    elif target.is_dir():
        files = sorted(target.glob("subtitles_*.tsv")) + sorted(target.glob("titles_*.tsv"))
    else:
        print(f"ERROR: Not found: {target}", file=sys.stderr)
        return 1

    if not files:
        print(f"ERROR: No subtitles_*.tsv or titles_*.tsv found in {target}", file=sys.stderr)
        return 1

    rc = 0
    for p in files:
        if args.fix:
            txt = p.read_text(encoding="utf-8-sig").replace("\r\n", "\n").replace("\r", "\n")
            fixed = [line.rstrip(" ") for line in txt.splitlines() if line.strip()]
            p.write_text("\n".join(fixed) + "\n", encoding="utf-8")
            print(f"[fixed] {p}")
        if p.name.startswith("titles_"):
            rc |= validate_titles_tsv(p)
        else:
            rc |= validate_subtitles_tsv(p)
    return rc


def cmd_probe(args: argparse.Namespace) -> int:
    d = Path(args.mod_dir)
    if not d.is_dir():
        print(f"ERROR: Not a directory: {d}", file=sys.stderr)
        return 1
    sound_dir = d / "sound" if (d / "sound").is_dir() else None
    sound_keys: set[str] = set()
    if sound_dir:
        for p in sound_dir.rglob("*"):
            if p.is_file() and p.suffix.lower() in AUDIO_EXTS:
                sound_keys.add(normalize_key(p.relative_to(sound_dir).as_posix()))

    tsvs = sorted(d.glob("subtitles_*.tsv"))
    hlcc_mod_dir = d.parent / "hlcc" / d.name
    if hlcc_mod_dir.is_dir():
        tsvs.extend(sorted(hlcc_mod_dir.glob("subtitles_*.tsv")))
    print(f"Mod dir  : {d.name}")
    print(f"liblist  : {'found' if (d / 'liblist.gam').exists() else 'not found'}")
    print(f"sound/   : {len(sound_keys)} audio files" if sound_dir else "sound/   : not found")
    for t in tsvs:
        keys = {
            normalize_key(line.split("\t", 1)[0])
            for line in t.read_text(encoding="utf-8-sig").splitlines()
            if line.strip() and not line.lstrip().startswith("#") and "\t" in line
        }
        missing = len(sound_keys - keys) if sound_keys else 0
        extra = f", missing_from_tsv={missing}" if sound_keys else ""
        label = f"hlcc/{d.name}/{t.name}" if t.parent == hlcc_mod_dir else t.name
        print(f"TSV      : {label} ({len(keys)} keys{extra})")
    if not tsvs:
        print(f"TSV      : none (run 'dict_tool.py init hlcc/{d.name}' or 'dict_tool.py build')")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="HLCC all-in-one dictionary tool for GoldSrc modders.")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_init = sub.add_parser("init", help="Create starter subtitles/titles TSV files in <mod_dir>")
    p_init.add_argument("mod_dir")

    p_build = sub.add_parser("build", help="Scan sound/ or .zip + run Whisper -> build/merge subtitles_<lang>.tsv")
    p_build.add_argument("sound_src", help="Mod sound/ folder or .zip archive")
    p_build.add_argument("out_tsv", help="Output subtitles_<lang>.tsv path")
    p_build.add_argument("--model", default="base", help="Whisper model (tiny/base/small/medium/large-v3)")
    p_build.add_argument("--lang", default="en", help="Spoken audio language code")
    p_build.add_argument("--device", default="auto", choices=("auto", "cuda", "cpu"))
    p_build.add_argument("--role", default="", help="Optional [Role] prefix for recognized lines")
    p_build.add_argument("--prompt", default="", help="Optional Whisper initial_prompt")
    p_build.add_argument("--min-speech-ms", type=int, default=450, help="Clips shorter than this become [SFX]")
    p_build.add_argument("--no-whisper", action="store_true", help="Skip Whisper and create [TODO] placeholders")

    p_chk = sub.add_parser("check", help="Validate (and optionally --fix) subtitles_*.tsv / titles_*.tsv")
    p_chk.add_argument("path", help="TSV file or mod directory")
    p_chk.add_argument("--fix", action="store_true", help="Strip BOM, normalize LF, trim trailing spaces")

    p_probe = sub.add_parser("probe", help="Inspect GoldSrc mod directory (sound/ vs subtitles_*.tsv)")
    p_probe.add_argument("mod_dir")

    args = ap.parse_args()
    if args.cmd == "init":
        return cmd_init(args)
    if args.cmd == "build":
        return cmd_build(args)
    if args.cmd == "probe":
        return cmd_probe(args)
    return cmd_check(args)


if __name__ == "__main__":
    raise SystemExit(main())
