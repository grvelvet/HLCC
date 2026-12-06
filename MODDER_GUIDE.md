# HLCC Architecture & Modder Guide

Guide to building **HLCC (Half-Life Closed Captions)**, adapting it to GoldSrc mods, and creating translations.

---

## 1. Architecture (`src/`)

HLCC compiles as a 32-bit `version.dll` proxy placed next to `hl.exe`, split into four strictly layered modules (`core/` ← `render/` ← `goldsrc/` ← `proxy/`):

| Layer | Responsibility |
| :--- | :--- |
| **`core/`** | Pure C++23 subtitle logic (no OpenGL or GoldSrc dependencies; compiles standalone for unit tests): INI/profile parser, TSV loader, key normalization, thread-safe caption queue, SFX cooldowns, and text wrapping/pagination. |
| **`render/`** | OpenGL overlay and visual extras: GDI glyph atlas (`gl_font`), `default`/`hl2` subtitle & title renderer (`overlay_render`), FBO HUD scaler (`hud_fbo_scaler`), and 3D OpenGL flashlight (`flashlight_gl`). |
| **`goldsrc/`** | Engine ABI, x86 inline hooks (`hw.dll`, `client.dll`, `opengl32.dll`), sound filtering/attenuation/occlusion, HEV cue restoration, and console commands. |
| **`proxy/`** | Thin `version.dll` forwarder to `%SystemRoot%\System32\version.dll` that starts `goldsrc::InitMod()`. |

For a file-by-file symbol index, see [docs/CODE_MAP.md](docs/CODE_MAP.md).

---

## 2. Building, Testing & Packaging

- **Toolchain**: `LLVM-MinGW (UCRT)` (`winget install MartinStorsjo.LLVM-MinGW.UCRT`), 32-bit target `i686-w64-mingw32`.
- **Run unit tests**:
  ```bat
  tests\run_tests.bat
  ```
- **Build `version.dll`**:
  ```bat
  cd src
  build.bat
  ```
- **Package release archive** (uses `-Version`, or auto-detects the current git tag):
  ```powershell
  powershell -ExecutionPolicy Bypass -File package_release.ps1
  ```

---

## 3. Adapting HLCC to Another GoldSrc Mod

1. **Subtitles Without Recompiling**:
   - Create `<mod_dir>/subtitles_en.tsv` (and/or `subtitles_ru.tsv`, `titles_ru.tsv`).
   - Keep `fallback_dir=valve` in `subtitles.ini` so base Half-Life lines are inherited automatically.
   - Use `[Mod:<gameDir>]` in `subtitles.ini` for per-mod overrides (`hud_scale`, `hud_compact_armor`, `enable_gl_flashlight`, `enable_hev`, `restore_unused_hev`, `no_occlusion_max_distance`).
   - Optionally add a `[Roles]` section (`prefix=color_name, category`) for mod-specific sound folders, or `no_occlusion_prefixes=` for scripted behind-wall scenes.
2. **Debugging In-Game**:
   - Set `debug_log=1` in `subtitles.ini` (or `subtitles_debug 1` in console) and check `subtitles_debug.log` next to `hl.exe` for raw/normalized sound keys, `[sfx-miss]` entries, distances, and occlusion checks.
   - Console toggles (`subtitles_style`, `subtitles_mode`, `subtitles_reload`, `subtitles_clear`) apply without restarting the game.

---

## 4. Translation Guide

### Source Files

| Game | Subtitles Source (English) | HUD Titles Reference |
| :--- | :--- | :--- |
| Half-Life (`valve`) | `valve/subtitles_en.tsv` (1,912 keys) | `valve/titles_ru.tsv` (66 keys) |
| Blue Shift (`bshift`) | `bshift/subtitles_en.tsv` (464 keys) | `bshift/titles_ru.tsv` (28 keys) |
| Opposing Force (`gearbox`) | `gearbox/subtitles_en.tsv` (625 keys) | `gearbox/titles_ru.tsv` (35 keys) |

> Because `fallback_dir=valve` is enabled, shared Half-Life lines are inherited by `bshift` and `gearbox` automatically.

### TSV Format & Rules
- Save as **UTF-8 without BOM**.
- **`subtitles_<lang>.tsv`**: 3 tab-separated columns — `KEY<TAB>DURATION_MS<TAB>TEXT`.
  - Keep `KEY` and `DURATION_MS` unchanged (`0` = auto duration). Use `||` for explicit page/line breaks; never put literal tabs or newlines inside `TEXT`.
  - Spoken lines start with a speaker tag (`[Scientist]`, `[Otis]`, `[HEV]`, `[Intercom]`, etc.) used in `style=default`; SFX lines are wrapped completely in `[...]`. Role colors are matched by sound key, not tag text.
- **`titles_<lang>.tsv`**: 2 tab-separated columns — `KEY<TAB>TEXT` (use literal `\n` for line breaks; `#` lines are comments).

### Testing a Custom Translation
Place `subtitles_<lang>.tsv` and `titles_<lang>.tsv` in `valve/`, `bshift/`, `gearbox/`, comment out `language=auto` in `subtitles.ini`, and set the patterns under `[Files]`:
```ini
[Files]
; language=auto
fallback_dir=valve
subtitles_pattern=subtitles_de.tsv
titles_pattern=titles_de.tsv
```
Run `subtitles_reload` in console (or wait ~1s for hot-reload). CI (`.github/workflows/build.yml`) automatically validates TSV column count, key parity, durations, and encoding on push.
