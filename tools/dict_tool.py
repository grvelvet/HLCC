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
import json
import os
import shlex
import shutil
import struct
import subprocess
import sys
import sysconfig
import tempfile
import urllib.request
import uuid
import wave
import zipfile
from collections.abc import Callable
from pathlib import Path

AUDIO_EXTS = {".wav", ".mp3", ".ogg", ".flac"}
HALLUCINATIONS = {
    "", ".", "..", "...", "you", "you.", "thank you", "thank you.",
    "thanks for watching", "thanks for watching.", "bye", "bye.",
    "subtitles by", "amara.org",
}


def write_text_atomic(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(
        mode="w",
        encoding="utf-8",
        newline="\n",
        dir=path.parent,
        prefix=f".{path.name}.",
        suffix=".tmp",
        delete=False,
    ) as tf:
        tmp_path = Path(tf.name)
        tf.write(text)
    try:
        os.replace(tmp_path, path)
    except Exception:
        tmp_path.unlink(missing_ok=True)
        raise


def normalize_key(raw: str) -> str:
    s = raw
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
        except (wave.Error, EOFError, struct.error):
            pass
    container = None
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
        for rf in resampler.resample(None):
            chunks.append(bytes(rf.planes[0]))
        return b"".join(chunks), sr, 1, 16
    except Exception:
        return None
    finally:
        if container is not None:
            try:
                container.close()
            except Exception:
                pass


def pcm_to_s16_16k(pcm: bytes, sr: int, channels: int, bps: int) -> bytes:
    if not pcm or sr <= 0 or channels <= 0 or bps not in (8, 16):
        return b""
    frame_bytes = channels * (bps // 8)
    aligned_len = (len(pcm) // frame_bytes) * frame_bytes
    if aligned_len == 0:
        return b""
    if aligned_len != len(pcm):
        pcm = pcm[:aligned_len]
    if sr == 16000 and channels == 1 and bps == 16:
        return pcm
    try:
        import av  # type: ignore
        import numpy as np  # type: ignore

        dtype = np.int16 if bps == 16 else np.uint8
        arr = np.frombuffer(pcm, dtype=dtype)
        frames = len(arr) // channels
        if frames == 0:
            return b""
        packed = arr[: frames * channels].reshape(1, frames * channels)
        layout = "mono" if channels == 1 else ("stereo" if channels == 2 else f"{channels}c")
        frame = av.AudioFrame.from_ndarray(packed, format="s16" if bps == 16 else "u8", layout=layout)
        frame.sample_rate = sr
        resampler = av.AudioResampler(format="s16", layout="mono", rate=16000)
        chunks = [bytes(rf.planes[0]) for rf in resampler.resample(frame)]
        chunks.extend(bytes(rf.planes[0]) for rf in resampler.resample(None))
        return b"".join(chunks)
    except Exception:
        pass

    try:
        import numpy as np  # type: ignore

        if bps == 16:
            arr = np.frombuffer(pcm, dtype=np.int16).astype(np.float32) / 32768.0
        else:
            arr = (np.frombuffer(pcm, dtype=np.uint8).astype(np.float32) - 128.0) / 128.0
        if channels > 1:
            frames = len(arr) // channels
            arr = arr[: frames * channels].reshape(frames, channels).mean(axis=1)
        if len(arr) == 0:
            return b""
        if sr != 16000:
            new_len = max(1, int(round(len(arr) * 16000.0 / float(sr))))
            x_old = np.linspace(0.0, 1.0, len(arr), endpoint=False)
            x_new = np.linspace(0.0, 1.0, new_len, endpoint=False)
            arr = np.interp(x_new, x_old, arr)
        return np.clip(arr * 32767.0, -32768.0, 32767.0).astype(np.int16).tobytes()
    except ImportError:
        frame_bytes = channels * (bps // 8)
        total = len(pcm) // frame_bytes
        if total == 0:
            return b""
        if bps == 16:
            raw_s = struct.unpack_from(f"<{total * channels}h", pcm, 0)
            mono = [sum(raw_s[i * channels + c] for c in range(channels)) / float(channels) for i in range(total)]
        else:
            mono = [sum((pcm[i * channels + c] - 128) * 256.0 for c in range(channels)) / float(channels) for i in range(total)]
        new_len = total if sr == 16000 else max(1, int(round(total * 16000.0 / float(sr))))
        out: list[int] = []
        for i in range(new_len):
            pos = i * (total / float(new_len))
            idx = min(int(pos), total - 1)
            nxt = min(idx + 1, total - 1)
            frac = pos - idx
            val = mono[idx] + (mono[nxt] - mono[idx]) * frac
            out.append(max(-32768, min(32767, int(round(val)))))
        return struct.pack(f"<{len(out)}h", *out)


def pcm_to_float16k(pcm: bytes, sr: int, channels: int, bps: int):
    import numpy as np  # type: ignore

    s16 = pcm_to_s16_16k(pcm, sr, channels, bps)
    if not s16:
        return np.zeros(0, dtype=np.float32)
    return np.frombuffer(s16, dtype=np.int16).astype(np.float32) / 32768.0


def s16_to_wav_bytes(s16_pcm: bytes, sr: int = 16000) -> bytes:
    buf = io.BytesIO()
    with wave.open(buf, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(sr)
        w.writeframes(s16_pcm)
    return buf.getvalue()


class ToolError(RuntimeError):
    pass


def split_cmd_tokens(cmd_tmpl: str) -> list[str]:
    try:
        tokens = shlex.split(cmd_tmpl, posix=(os.name != "nt"))
    except ValueError as exc:
        raise ToolError(f"Invalid ASR command quoting: {exc}") from exc
    if os.name == "nt":
        cleaned: list[str] = []
        for p in tokens:
            if len(p) >= 2 and ((p[0] == p[-1] == '"') or (p[0] == p[-1] == "'")):
                cleaned.append(p[1:-1])
            else:
                cleaned.append(p)
        tokens = cleaned
    if not tokens:
        raise ToolError("ASR command cannot be empty")
    return tokens


def transcribe_via_cmd(cmd_tmpl: str, s16_16k: bytes) -> str:
    wav_bytes = s16_to_wav_bytes(s16_16k, 16000)
    with tempfile.NamedTemporaryFile(suffix=".wav", delete=False) as tf:
        tf.write(wav_bytes)
        wav_path = tf.name
    try:
        raw_parts = split_cmd_tokens(cmd_tmpl)
        if "{wav}" in cmd_tmpl:
            parts = [p.replace("{wav}", wav_path) for p in raw_parts]
        else:
            parts = raw_parts + [wav_path]
        try:
            res = subprocess.run(parts, capture_output=True, text=True, encoding="utf-8", errors="replace")
        except FileNotFoundError as exc:
            raise ToolError(f"ASR command not found: {parts[0]} ({exc})") from exc
        except OSError as exc:
            raise ToolError(f"Failed to run ASR command '{parts[0]}': {exc}") from exc
        if res.returncode != 0:
            print(f"[asr-cmd error rc={res.returncode}] {res.stderr.strip()}")
            return ""
        return res.stdout.strip()
    finally:
        try:
            os.unlink(wav_path)
        except OSError:
            pass


def transcribe_via_batch_cmd(cmd_tmpl: str, items: list[tuple[str, bytes]]) -> dict[str, str]:
    if not items:
        return {}
    with tempfile.TemporaryDirectory(prefix="hlcc_asr_batch_") as td:
        tmp_dir = Path(td)
        out_file = tmp_dir / "_asr_results.tsv"
        manifest_lines: list[str] = []
        fname_to_key: dict[str, str] = {}
        for idx, (key, s16_16k) in enumerate(items):
            fname = f"{idx:06d}.wav"
            (tmp_dir / fname).write_bytes(s16_to_wav_bytes(s16_16k, 16000))
            manifest_lines.append(f"{fname}\t{key}")
            fname_to_key[fname.lower()] = key
            fname_to_key[Path(fname).stem.lower()] = key
            fname_to_key[key.lower()] = key
        (tmp_dir / "manifest.tsv").write_text("\n".join(manifest_lines) + "\n", encoding="utf-8")

        raw_parts = split_cmd_tokens(cmd_tmpl)
        parts = [p.replace("{dir}", str(tmp_dir)).replace("{out}", str(out_file)) for p in raw_parts]
        if "{dir}" not in cmd_tmpl:
            parts.append(str(tmp_dir))
        try:
            res = subprocess.run(parts, capture_output=True, text=True, encoding="utf-8", errors="replace")
        except FileNotFoundError as exc:
            raise ToolError(f"ASR command not found: {parts[0]} ({exc})") from exc
        except OSError as exc:
            raise ToolError(f"Failed to run ASR command '{parts[0]}': {exc}") from exc
        if res.returncode != 0:
            print(f"[asr-batch-cmd error rc={res.returncode}] {res.stderr.strip()}")
            return {}
        try:
            raw_out = out_file.read_text(encoding="utf-8-sig") if out_file.exists() else res.stdout
        except UnicodeDecodeError as exc:
            raise ToolError(f"Batch ASR output is not valid UTF-8: {exc}") from exc
        results: dict[str, str] = {}
        for line in raw_out.splitlines():
            if "\t" not in line:
                continue
            ident, txt = line.split("\t", 1)
            mapped = fname_to_key.get(ident.strip().lower())
            if mapped:
                results[mapped] = txt.strip()
        return results


def transcribe_via_url(url: str, s16_16k: bytes, lang: str, model: str, prompt: str) -> str:
    if not url.lower().startswith(("http://", "https://")):
        raise ToolError(f"Invalid ASR URL (must start with http:// or https://): {url}")
    wav_bytes = s16_to_wav_bytes(s16_16k, 16000)
    boundary = f"----HLCC{uuid.uuid4().hex}"
    fields: list[tuple[str, str]] = [("language", lang)]
    if model:
        fields.append(("model", model))
    if prompt:
        fields.append(("prompt", prompt))
    body = bytearray()
    for name, val in fields:
        body.extend(f"--{boundary}\r\nContent-Disposition: form-data; name=\"{name}\"\r\n\r\n{val}\r\n".encode("utf-8"))
    body.extend(
        f"--{boundary}\r\nContent-Disposition: form-data; name=\"file\"; filename=\"audio.wav\"\r\nContent-Type: audio/wav\r\n\r\n".encode("utf-8")
    )
    body.extend(wav_bytes)
    body.extend(f"\r\n--{boundary}--\r\n".encode("utf-8"))

    try:
        req = urllib.request.Request(
            url,
            data=bytes(body),
            headers={"Content-Type": f"multipart/form-data; boundary={boundary}"},
            method="POST",
        )
        with urllib.request.urlopen(req, timeout=60) as resp:
            raw = resp.read().decode("utf-8", errors="replace").strip()
    except Exception as exc:
        print(f"[asr-url error] {exc}")
        return ""
    if raw.startswith("{"):
        try:
            obj = json.loads(raw)
            if isinstance(obj, dict):
                val = obj.get("text")
                return str(val).strip() if val is not None else ""
        except json.JSONDecodeError:
            pass
    return raw


def load_whisper(model_name: str, device_pref: str, batch_size: int = 1):
    add_nvidia_dll_dirs()
    try:
        from faster_whisper import WhisperModel  # type: ignore
    except ModuleNotFoundError as exc:
        raise ToolError(
            f"Missing Python package '{exc.name}' for built-in Whisper. "
            "Install 'pip install faster-whisper', or pass --asr none / --asr \"<external>\""
        ) from exc

    candidates = (
        [(device_pref, "float16" if device_pref == "cuda" else "int8")]
        if device_pref != "auto"
        else [("cuda", "float16"), ("cuda", "int8_float16"), ("cpu", "int8")]
    )
    last_err: Exception | None = None
    for dev, comp in candidates:
        try:
            print(f"Loading Whisper '{model_name}' on {dev} ({comp})...")
            m = WhisperModel(model_name, device=dev, compute_type=comp)
            pipe = None
            if batch_size > 1:
                try:
                    from faster_whisper import BatchedInferencePipeline  # type: ignore

                    pipe = BatchedInferencePipeline(model=m)
                except Exception:
                    pipe = None
            return m, pipe
        except Exception as exc:
            last_err = exc
    raise ToolError(f"Failed to load Whisper model '{model_name}': {last_err}")


def iter_audio_sources(src: Path):
    if not src.exists():
        raise ToolError(f"Audio source does not exist: {src}")
    max_entry_bytes = 256 * 1024 * 1024
    if src.is_file() and src.suffix.lower() == ".zip":
        try:
            with zipfile.ZipFile(src, "r") as zf:
                for info in sorted(zf.infolist(), key=lambda i: i.filename.lower()):
                    if info.is_dir():
                        continue
                    ext = Path(info.filename).suffix.lower()
                    if ext in AUDIO_EXTS:
                        if info.file_size > max_entry_bytes:
                            print(f"[skip] archive entry too large ({info.file_size} bytes): {info.filename}")
                            continue
                        yield info.filename.replace("\\", "/"), zf.read(info), ext
            return
        except (zipfile.BadZipFile, RuntimeError) as exc:
            raise ToolError(f"Cannot read archive '{src}': {exc}") from exc
    if src.is_dir():
        files = sorted(
            (p for p in src.rglob("*") if p.is_file() and p.suffix.lower() in AUDIO_EXTS),
            key=lambda p: p.as_posix().lower(),
        )
        for p in files:
            yield p.relative_to(src).as_posix(), p.read_bytes(), p.suffix.lower()
        return
    raise ToolError(f"Audio source must be a directory or .zip archive: {src}")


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
        if not s.strip() or s.startswith("#"):
            continue
        cols = s.split("\t")
        if len(cols) != 3:
            print(f"{path.name}:{line_no}: expected exactly 3 tab columns (key\\tduration_ms\\ttext)")
            errors += 1
            continue
        if cols[0] != cols[0].strip():
            print(f"{path.name}:{line_no}: leading/trailing whitespace in key '{cols[0]}'")
            errors += 1
        key = normalize_key(cols[0].strip())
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
        if not s.strip() or s.startswith("#"):
            continue
        cols = s.split("\t")
        if len(cols) != 2:
            print(f"{path.name}:{line_no}: expected exactly 2 tab columns (KEY\\tTEXT)")
            errors += 1
            continue
        key = cols[0].strip().upper()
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


def count_audio_sources(src: Path) -> int:
    if src.is_file() and src.suffix.lower() == ".zip":
        try:
            with zipfile.ZipFile(src, "r") as zf:
                return sum(
                    1 for info in zf.infolist()
                    if not info.is_dir() and Path(info.filename).suffix.lower() in AUDIO_EXTS
                )
        except zipfile.BadZipFile as exc:
            raise ToolError(f"Corrupted archive '{src}': {exc}") from exc
    if src.is_dir():
        return sum(1 for p in src.rglob("*") if p.is_file() and p.suffix.lower() in AUDIO_EXTS)
    return 0


def cmd_build(args: argparse.Namespace, on_progress: Callable[[int, int, int, int, str], None] | None = None) -> int:
    src = Path(args.sound_src)
    out_tsv = Path(args.out_tsv)
    out_tsv.parent.mkdir(parents=True, exist_ok=True)

    comments: list[str] = []
    rows: list[list[str]] = []
    by_key: dict[str, int] = {}
    retranscribe = getattr(args, "retranscribe", False)
    done_keys: set[str] = set()
    if out_tsv.exists():
        try:
            existing_lines = out_tsv.read_text(encoding="utf-8-sig").splitlines()
        except UnicodeDecodeError as exc:
            raise ToolError(f"Existing TSV '{out_tsv}' is not valid UTF-8: {exc}") from exc
        for raw_line in existing_lines:
            if not raw_line.strip():
                continue
            if raw_line.startswith("#"):
                comments.append(raw_line)
                continue
            cols = raw_line.split("\t", 2)
            if len(cols) < 3:
                continue
            k = normalize_key(clean_cell(cols[0]))
            if not k or k in by_key:
                continue
            by_key[k] = len(rows)
            rows.append([k, cols[1].strip(), clean_cell(cols[2])])
            if not retranscribe and not is_placeholder(cols[2]):
                done_keys.add(k)
    if not comments:
        comments.append("# HLCC Subtitles (UTF-8 TSV: key\\tduration_ms\\ttext)")

    use_external_asr = bool(args.asr_cmd or args.asr_url or args.asr_batch_cmd)
    model, batched_pipe = None, None
    whisper_loaded = False
    expected_total = count_audio_sources(src) if on_progress else 0
    generated: list[tuple[str, int, str]] = []
    batch_items: list[tuple[int, str, bytes]] = []
    total = 0
    decode_failed = 0
    sfx_count = 0
    skipped_existing = 0
    recognized = 0

    seen_gen: set[str] = set()
    role_clean = clean_cell(args.role)
    for rel_path, raw, ext in iter_audio_sources(src):
        total += 1
        decoded = decode_audio_bytes(raw, ext)
        if decoded is None:
            print(f"[skip] cannot decode {rel_path}")
            decode_failed += 1
            continue
        pcm, sr, ch, bps = decoded
        frame_bytes = ch * (bps // 8)
        dur_ms = int(round((len(pcm) // frame_bytes) * 1000.0 / float(sr))) if (sr > 0 and frame_bytes > 0) else 0
        if dur_ms <= 0:
            decode_failed += 1
            continue

        safe_rel = clean_cell(rel_path)
        key = normalize_key(safe_rel)
        if not key or key in seen_gen:
            continue
        seen_gen.add(key)
        text = f"[TODO:{clean_cell(Path(safe_rel).stem)}]"
        if dur_ms < args.min_speech_ms:
            text = "[SFX]"
            sfx_count += 1
        elif not retranscribe and key in done_keys:
            skipped_existing += 1
        elif not args.no_whisper:
            if args.asr_batch_cmd:
                batch_items.append((len(generated), key, pcm_to_s16_16k(pcm, sr, ch, bps)))
            else:
                raw_text = ""
                if args.asr_cmd:
                    raw_text = transcribe_via_cmd(args.asr_cmd, pcm_to_s16_16k(pcm, sr, ch, bps))
                elif args.asr_url:
                    raw_text = transcribe_via_url(args.asr_url, pcm_to_s16_16k(pcm, sr, ch, bps), args.lang, args.model, args.prompt)
                else:
                    if not whisper_loaded:
                        model, batched_pipe = load_whisper(args.model, args.device, args.batch_size)
                        whisper_loaded = True
                    audio16k = pcm_to_float16k(pcm, sr, ch, bps)
                    if batched_pipe is not None:
                        segs, _ = batched_pipe.transcribe(
                            audio16k,
                            language=args.lang,
                            initial_prompt=args.prompt or None,
                            vad_filter=True,
                            batch_size=args.batch_size,
                        )
                    else:
                        segs, _ = model.transcribe(
                            audio16k,
                            language=args.lang,
                            initial_prompt=args.prompt or None,
                            vad_filter=True,
                            beam_size=5,
                        )
                    raw_text = " ".join(s.text.strip() for s in segs if s.text.strip())
                joined = clean_cell(raw_text)
                if joined and not is_hallucination(joined):
                    text = f"[{role_clean}] {joined}" if role_clean else joined
                    recognized += 1

        generated.append((key, dur_ms, text))
        if on_progress:
            on_progress(total, expected_total, recognized, sfx_count, rel_path)
        elif total % 50 == 0:
            print(f"  processed {total} files (recognized={recognized})...")

    if args.asr_batch_cmd and batch_items:
        print(f"Running batch ASR on {len(batch_items)} clips...")
        batch_out = transcribe_via_batch_cmd(args.asr_batch_cmd, [(k, b) for _, k, b in batch_items])
        for row_idx, key, _ in batch_items:
            joined = clean_cell(batch_out.get(key, ""))
            if joined and not is_hallucination(joined):
                generated[row_idx] = (
                    generated[row_idx][0],
                    generated[row_idx][1],
                    f"[{role_clean}] {joined}" if role_clean else joined,
                )
                recognized += 1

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
            if (retranscribe or not cur[1]) and cur[1] != str(dur_ms):
                cur[1] = str(dur_ms)
                changed = True
            should_replace_text = (
                (is_placeholder(cur[2]) and (not is_placeholder(text) or (cur[2].startswith("[TODO") and text == "[SFX]")))
                or (retranscribe and not is_placeholder(text) and cur[2] != text)
            )
            if should_replace_text:
                cur[2] = text
                changed = True
            if changed:
                updated += 1

    if out_tsv.exists():
        shutil.copy2(out_tsv, out_tsv.with_suffix(".tsv.bak"))
    out_lines = comments + ["\t".join(r) for r in rows]
    write_text_atomic(out_tsv, "\n".join(out_lines) + "\n")
    if on_progress and total > 0:
        print()
    todo_count = max(0, len(generated) - sfx_count - recognized - skipped_existing)
    print(
        f"Build summary -> {out_tsv}:\n"
        f"  scanned={total} | decoded={len(generated)} | decode_failed={decode_failed}\n"
        f"  recognized={recognized} | skipped_existing={skipped_existing} | sfx={sfx_count} | todo={todo_count}\n"
        f"  tsv_total={len(rows)} (added={added}, updated={updated})"
    )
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
            try:
                txt = p.read_text(encoding="utf-8-sig").replace("\r\n", "\n").replace("\r", "\n")
            except UnicodeDecodeError as exc:
                print(f"ERROR ({p.name}): Not valid UTF-8: {exc}", file=sys.stderr)
                rc |= 1
                continue
            fixed = [line.rstrip(" ") for line in txt.splitlines()]
            write_text_atomic(p, "\n".join(fixed) + ("\n" if fixed else ""))
            print(f"[fixed] {p}")
        if p.name.startswith("titles_"):
            rc |= validate_titles_tsv(p)
        else:
            rc |= validate_subtitles_tsv(p)
    return rc


def cmd_probe(args: argparse.Namespace) -> int:
    d = Path(args.mod_dir).resolve()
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
        try:
            tsv_lines = t.read_text(encoding="utf-8-sig").splitlines()
        except UnicodeDecodeError as exc:
            print(f"TSV      : {t.name} (ERROR: not valid UTF-8: {exc})")
            continue
        keys = {
            normalize_key(line.split("\t", 1)[0].strip())
            for line in tsv_lines
            if line.strip() and not line.startswith("#") and "\t" in line
        }
        missing = len(sound_keys - keys) if sound_keys else 0
        extra = f", missing_from_tsv={missing}" if sound_keys else ""
        label = f"hlcc/{d.name}/{t.name}" if t.parent == hlcc_mod_dir else t.name
        print(f"TSV      : {label} ({len(keys)} keys{extra})")
    if not tsvs:
        print(f"TSV      : none (run 'dict_tool.py init hlcc/{d.name}' or 'dict_tool.py build')")
    return 0


def enable_vt_mode() -> bool:
    if not sys.stdout.isatty():
        return False
    if os.name != "nt":
        return True
    try:
        import ctypes

        kernel32 = ctypes.windll.kernel32  # type: ignore[attr-defined]
        handle = kernel32.GetStdHandle(-11)
        mode = ctypes.c_uint32()
        if kernel32.GetConsoleMode(handle, ctypes.byref(mode)):
            kernel32.SetConsoleMode(handle, mode.value | 0x0004)
        return True
    except Exception:
        return False


def tui_clear(vt: bool) -> None:
    if vt:
        sys.stdout.write("\x1b[2J\x1b[H")
        sys.stdout.flush()
    else:
        print("\n" + "=" * 60)


TUI_STRINGS: dict[str, dict[str, str]] = {
    "ru": {
        "title": "HLCC Dictionary Tool",
        "main_menu": "Главное меню (стрелки или 1-5)",
        "m_probe": "Разведка мода (probe)",
        "m_build": "Собрать / обновить словарь (build)",
        "m_check": "Проверить / починить словарь (check)",
        "m_init": "Создать шаблон словаря (init)",
        "m_exit": "Выход",
        "bye": "Выход.",
        "empty_err": "  Значение не может быть пустым (Ctrl+C — отмена).",
        "nav_ok": "↑/↓ выбор, Enter — ОК",
        "nav_esc": ", Esc — назад",
        "or_num": "или",
        "choice": "Выбор",
        "pause": "\nНажмите Enter для возврата в меню...",
        "cancelled": "\nОтменено пользователем.",
        "processed": "Обработано",
        "probe_sub": "Разведка мода: укажите путь к папке мода (где sound/ и liblist.gam)",
        "probe_in": "Путь к папке мода",
        "build_sub": "Сборка / обновление словаря (путь можно перетащить мышкой)",
        "build_src": "Папка sound/ или .zip",
        "build_out": "Файл результата (например, ...\\subtitles_ru.tsv)",
        "asr_title": "Шаг 3/4: выбор нейросети распознавания",
        "asr_w": "Whisper (встроенный, auto GPU/CPU)",
        "asr_none": "Без нейронки (только заготовки [TODO])",
        "asr_cmd": "Внешняя команда ({dir} для пакета или {wav})",
        "asr_url": "HTTP-сервер (/v1/audio/transcriptions)",
        "asr_cmd_sub": "Внешняя команда ASR",
        "asr_cmd_in": "Команда (с {dir} {out} или {wav})",
        "asr_url_sub": "HTTP ASR сервер",
        "w_model": "Модель Whisper",
        "w_base": "base (быстрая)",
        "w_medium": "medium (точнее)",
        "w_large": "large-v3 (макс. качество)",
        "w_params": "Параметры распознавания",
        "w_lang": "Язык озвучки",
        "role_in": "Префикс роли [Role] (Enter = без префикса)",
        "chk_sub": "Проверка / автопочинка словаря",
        "chk_in": "Папка мода или файл .tsv",
        "chk_mode": "Режим проверки",
        "chk_only": "Только проверить",
        "chk_fix": "Проверить и починить (--fix: BOM/CRLF/пробелы)",
        "init_sub": "Создание шаблона словаря",
        "init_in": "Целевая папка мода",
    },
    "en": {
        "title": "HLCC Dictionary Tool",
        "main_menu": "Main Menu (arrows or 1-5)",
        "m_probe": "Inspect mod (probe)",
        "m_build": "Build / update dictionary (build)",
        "m_check": "Validate / fix dictionary (check)",
        "m_init": "Create starter template (init)",
        "m_exit": "Exit",
        "bye": "Bye.",
        "empty_err": "  Value cannot be empty (Ctrl+C to cancel).",
        "nav_ok": "↑/↓ move, Enter — OK",
        "nav_esc": ", Esc — back",
        "or_num": "or",
        "choice": "Choice",
        "pause": "\nPress Enter to return to menu...",
        "cancelled": "\nCancelled by user.",
        "processed": "Processed",
        "probe_sub": "Mod recon: enter path to mod folder (with sound/ and liblist.gam)",
        "probe_in": "Mod folder path",
        "build_sub": "Build / update dictionary (drag-and-drop paths supported)",
        "build_src": "sound/ folder or .zip archive",
        "build_out": "Output file (e.g. ...\\subtitles_en.tsv)",
        "asr_title": "Step 3/4: select speech recognition backend",
        "asr_w": "Whisper (built-in, auto GPU/CPU)",
        "asr_none": "No ASR ([TODO] placeholders only)",
        "asr_cmd": "External command ({dir} for batch or {wav})",
        "asr_url": "HTTP server (/v1/audio/transcriptions)",
        "asr_cmd_sub": "External ASR command",
        "asr_cmd_in": "Command (with {dir} {out} or {wav})",
        "asr_url_sub": "HTTP ASR server",
        "w_model": "Whisper model",
        "w_base": "base (fast)",
        "w_medium": "medium (more accurate)",
        "w_large": "large-v3 (best quality)",
        "w_params": "Recognition settings",
        "w_lang": "Spoken audio language",
        "role_in": "Role prefix [Role] (Enter = none)",
        "chk_sub": "Validate / fix dictionary",
        "chk_in": "Mod folder or .tsv file",
        "chk_mode": "Check mode",
        "chk_only": "Validate only",
        "chk_fix": "Validate and fix (--fix: BOM/CRLF/spaces)",
        "init_sub": "Create starter template",
        "init_in": "Target mod folder",
    },
}


def detect_ui_lang() -> str:
    for var in ("HLCC_LANG", "RETROCC_LANG", "LC_ALL", "LANG"):
        val = os.environ.get(var, "").strip().lower()
        if val.startswith("ru"):
            return "ru"
        if val.startswith("en"):
            return "en"
    if os.name == "nt":
        try:
            import ctypes

            lang_id = ctypes.windll.kernel32.GetUserDefaultUILanguage()  # type: ignore[attr-defined]
            if (lang_id & 0x3FF) == 0x19:
                return "ru"
            return "en"
        except Exception:
            pass
    try:
        import locale

        loc = (locale.getlocale()[0] or "").lower()
        if loc.startswith("ru") or "russian" in loc:
            return "ru"
    except Exception:
        pass
    return "en"


def tui_header(vt: bool, lang: str, subtitle: str) -> None:
    tui_clear(vt)
    title = TUI_STRINGS[lang]["title"]
    if vt:
        print(f"\x1b[1;36m=== {title} ===\x1b[0m")
        print(f"\x1b[2m{subtitle}\x1b[0m\n")
    else:
        print(f"=== {title} ===")
        print(f"{subtitle}\n")


def tui_prompt(lang: str, label: str, default: str = "", required: bool = False) -> str | None:
    while True:
        suffix = f" [{default}]" if default else ""
        try:
            raw = input(f"{label}{suffix}: ").strip()
        except EOFError:
            return None
        if len(raw) >= 2 and ((raw[0] == '"' and raw[-1] == '"') or (raw[0] == "'" and raw[-1] == "'")):
            raw = raw[1:-1].strip()
        if raw:
            return raw
        if default:
            return default
        if not required:
            return ""
        print(TUI_STRINGS[lang]["empty_err"])


def tui_select(vt: bool, lang: str, title: str, options: list[str], allow_esc: bool = True) -> int | None:
    s = TUI_STRINGS[lang]
    if os.name == "nt" and sys.stdin.isatty():
        import msvcrt

        idx = 0
        while True:
            tui_header(vt, lang, title)
            for i, opt in enumerate(options):
                if i == idx:
                    print(f"  \x1b[1;32m> {i + 1}. {opt}\x1b[0m" if vt else f"  > {i + 1}. {opt}")
                else:
                    print(f"    {i + 1}. {opt}")
            hint = s["nav_ok"] + (s["nav_esc"] if allow_esc else "")
            print(f"\n  \x1b[2m{hint} ({s['or_num']} 1-{len(options)})\x1b[0m" if vt else f"\n  {hint} ({s['or_num']} 1-{len(options)})")

            ch = msvcrt.getwch()
            if ch == "\x03":
                raise KeyboardInterrupt
            if ch in ("\r", "\n"):
                return idx
            if allow_esc and ch == "\x1b":
                return None
            if ch in ("\x00", "\xe0"):
                code = msvcrt.getwch()
                if code == "H":
                    idx = (idx - 1) % len(options)
                elif code == "P":
                    idx = (idx + 1) % len(options)
            elif "1" <= ch <= "9":
                num = int(ch) - 1
                if 0 <= num < len(options):
                    return num
    else:
        tui_header(vt, lang, title)
        for i, opt in enumerate(options):
            print(f"  {i + 1}. {opt}")
        raw = tui_prompt(lang, s["choice"], "1")
        if raw is None:
            return None
        try:
            num = int(raw) - 1
            if 0 <= num < len(options):
                return num
        except ValueError:
            pass
        return 0


def tui_pause(lang: str) -> None:
    try:
        input(TUI_STRINGS[lang]["pause"])
    except EOFError:
        pass


def make_tui_progress(lang: str) -> Callable[[int, int, int, int, str], None]:
    label = TUI_STRINGS[lang]["processed"]

    def _cb(done: int, total: int, recognized: int, sfx: int, rel_path: str) -> None:
        if total > 0:
            pct = int(done * 100 / total)
            filled = int(done * 20 / total)
            bar = "#" * filled + "-" * (20 - filled)
            name = Path(rel_path).name[:24]
            sys.stdout.write(f"\r  [{bar}] {done}/{total} ({pct}%) | ok={recognized} | sfx={sfx} | {name:<24}")
        else:
            sys.stdout.write(f"\r  {label}: {done} | ok={recognized} | sfx={sfx}")
        sys.stdout.flush()

    return _cb


def run_tui() -> int:
    vt = enable_vt_mode()
    lang = detect_ui_lang()
    s = TUI_STRINGS[lang]
    menu_items = [s["m_probe"], s["m_build"], s["m_check"], s["m_init"], s["m_exit"]]
    while True:
        choice = tui_select(vt, lang, s["main_menu"], menu_items, allow_esc=False)
        if choice is None or choice == 4:
            print(f"\n{s['bye']}")
            return 0
        try:
            if choice == 0:
                tui_header(vt, lang, s["probe_sub"])
                target = tui_prompt(lang, s["probe_in"], required=True)
                if target:
                    print()
                    cmd_probe(argparse.Namespace(mod_dir=target))
            elif choice == 1:
                tui_header(vt, lang, s["build_sub"])
                sound_src = tui_prompt(lang, s["build_src"], required=True)
                out_tsv = tui_prompt(lang, s["build_out"], required=True)
                asr_choice = tui_select(vt, lang, s["asr_title"], [s["asr_w"], s["asr_none"], s["asr_cmd"], s["asr_url"]])
                if asr_choice is None or not sound_src or not out_tsv:
                    continue
                asr_val = ""
                model_val = "base"
                lang_val = "en"
                if asr_choice == 1:
                    asr_val = "none"
                elif asr_choice == 2:
                    tui_header(vt, lang, s["asr_cmd_sub"])
                    asr_val = tui_prompt(lang, s["asr_cmd_in"], required=True) or ""
                elif asr_choice == 3:
                    tui_header(vt, lang, s["asr_url_sub"])
                    asr_val = tui_prompt(lang, "URL", "http://127.0.0.1:8000/v1/audio/transcriptions") or ""
                    if asr_val and not asr_val.lower().startswith(("http://", "https://")):
                        asr_val = "http://" + asr_val
                    lang_val = tui_prompt(lang, s["w_lang"], "en") or "en"
                else:
                    m_idx = tui_select(vt, lang, s["w_model"], [s["w_base"], "small", s["w_medium"], s["w_large"]])
                    if m_idx is None:
                        continue
                    model_val = ("base", "small", "medium", "large-v3")[m_idx]
                    tui_header(vt, lang, s["w_params"])
                    lang_val = tui_prompt(lang, s["w_lang"], "en") or "en"
                role_val = tui_prompt(lang, s["role_in"], "") or ""
                ns = argparse.Namespace(
                    sound_src=sound_src,
                    out_tsv=out_tsv,
                    model=model_val,
                    lang=lang_val,
                    role=role_val,
                    asr=asr_val,
                    device="auto",
                    batch_size=1,
                    prompt="",
                    min_speech_ms=450,
                    asr_cmd="",
                    asr_batch_cmd="",
                    asr_url="",
                    no_whisper=False,
                )
                resolve_asr_options(ns)
                print()
                cmd_build(ns, on_progress=make_tui_progress(lang))
                print()
            elif choice == 2:
                tui_header(vt, lang, s["chk_sub"])
                p = tui_prompt(lang, s["chk_in"], required=True)
                fix_idx = tui_select(vt, lang, s["chk_mode"], [s["chk_only"], s["chk_fix"]])
                if p and fix_idx is not None:
                    print()
                    cmd_check(argparse.Namespace(path=p, fix=(fix_idx == 1)))
            elif choice == 3:
                tui_header(vt, lang, s["init_sub"])
                d = tui_prompt(lang, s["init_in"], required=True)
                if d:
                    print()
                    cmd_init(argparse.Namespace(mod_dir=d))
        except (ToolError, OSError, UnicodeDecodeError, ValueError) as exc:
            print(f"\nERROR: {exc}")
        except KeyboardInterrupt:
            print(s["cancelled"])
        tui_pause(lang)


def resolve_asr_options(args: argparse.Namespace) -> None:
    asr = getattr(args, "asr", "").strip()
    if not asr:
        return
    low = asr.lower()
    if low in ("none", "off", "no"):
        args.no_whisper = True
    elif low.startswith(("http://", "https://")):
        args.no_whisper = False
        args.asr_url = asr
    elif "{dir}" in asr:
        args.no_whisper = False
        args.asr_batch_cmd = asr
    else:
        args.no_whisper = False
        args.asr_cmd = asr


def main() -> int:
    ap = argparse.ArgumentParser(description="HLCC all-in-one dictionary tool for GoldSrc modders.")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_init = sub.add_parser("init", help="Create starter subtitles/titles TSV files in <mod_dir>")
    p_init.add_argument("mod_dir")

    p_build = sub.add_parser(
        "build",
        help="Scan sound/ or .zip + run Whisper/ASR -> build/merge subtitles_<lang>.tsv",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=(
            "Examples:\n"
            "  python tools/dict_tool.py build mymod\\sound mymod\\subtitles_en.tsv\n"
            "  python tools/dict_tool.py build mymod\\sound mymod\\subtitles_en.tsv --model medium --asr none\n"
            "  python tools/dict_tool.py build mymod\\sound mymod\\subtitles_en.tsv --asr http://127.0.0.1:8000/v1/audio/transcriptions"
        ),
    )
    p_build.add_argument("sound_src", help="Mod sound/ folder or .zip archive")
    p_build.add_argument("out_tsv", help="Output subtitles_<lang>.tsv path")
    p_build.add_argument("--model", default="base", help="Whisper model (tiny/base/small/medium/large-v3)")
    p_build.add_argument("--lang", default="en", help="Spoken audio language code")
    p_build.add_argument("--role", default="", help="Optional [Role] prefix for recognized lines")
    p_build.add_argument(
        "--asr",
        default="",
        help="ASR backend: 'none' (skip), http(s)://... (API), '... {dir} ...' (batch CLI), or '... {wav} ...' (CLI)",
    )

    adv = p_build.add_argument_group("advanced")
    adv.add_argument("--device", default="auto", choices=("auto", "cuda", "cpu"), help="Whisper compute device")
    adv.add_argument("--batch-size", type=int, default=1, help="Whisper batch size (>1 uses BatchedInferencePipeline)")
    adv.add_argument("--prompt", default="", help="Optional Whisper initial_prompt")
    adv.add_argument("--min-speech-ms", type=int, default=450, help="Clips shorter than this become [SFX]")
    adv.add_argument("--retranscribe", action="store_true", help="Re-run ASR even for keys already in subtitles TSV")

    # Backward-compatible hidden aliases
    p_build.add_argument("--asr-cmd", default="", help=argparse.SUPPRESS)
    p_build.add_argument("--asr-batch-cmd", default="", help=argparse.SUPPRESS)
    p_build.add_argument("--asr-url", default="", help=argparse.SUPPRESS)
    p_build.add_argument("--no-whisper", action="store_true", help=argparse.SUPPRESS)

    p_chk = sub.add_parser("check", help="Validate (and optionally --fix) subtitles_*.tsv / titles_*.tsv")
    p_chk.add_argument("path", help="TSV file or mod directory")
    p_chk.add_argument("--fix", action="store_true", help="Strip BOM, normalize LF, trim trailing spaces")

    p_probe = sub.add_parser("probe", help="Inspect GoldSrc mod directory (sound/ vs subtitles_*.tsv)")
    p_probe.add_argument("mod_dir")

    sub.add_parser("tui", help="Launch interactive TUI menu (also default when run with no arguments)")

    if len(sys.argv) == 1:
        return run_tui()

    args = ap.parse_args()
    try:
        if args.cmd == "tui":
            return run_tui()
        if args.cmd == "init":
            return cmd_init(args)
        if args.cmd == "build":
            resolve_asr_options(args)
            return cmd_build(args)
        if args.cmd == "probe":
            return cmd_probe(args)
        return cmd_check(args)
    except ToolError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
