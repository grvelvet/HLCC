# Changelog

## v1.2.1 (2026-12-14)
### Deep Engineering Audit Fixes (Core, Render, GoldSrc, Proxy, Tools & CI)
- **GoldSrc & Proxy (`src/goldsrc/`, `src/proxy/`)**:
  - Eliminated OS Loader Lock deadlock in `version_proxy.cpp` (replaced `InitOnceExecuteOnce` around `LoadLibraryW` with lock-free `std::atomic<HMODULE>` CAS) and removed all disk I/O / logging from `DllMain` (`InitMod` passes `inDllMain = true`).
  - Added clean shutdown barrier (`ShutdownMod`/`IsShuttingDown`) on `DLL_PROCESS_DETACH` and immortal `EngineContext& g_ctx` allocation to prevent static-destructor UAF while hooks are live.
  - Hardened `InstallInlineHook` (pre-patch `publishOrig`, atomic 8-byte `InterlockedCompareExchange64`, `VirtualQuery` readability, short-function terminator & `rel8`/`rel16` guards), `InsnLen32` (`0x67`, `0x0F 38/3A`, `modrm_len` off-by-one), and `FindFunctionByStringXref` (PE bounds & opcode validation).
  - Hooked `LoadLibraryA/W` and `LoadLibraryExA/W` with exact basename matching (`hw.dll`, `client.dll`, `opengl32.dll`), `LOAD_LIBRARY_AS_DATAFILE*` filtering, and `GetLastError()` preservation.
  - Fixed `TryHookClient` not to wipe `hw.dll`-owned hooks on client reload, cached `clientEngfuncs` before patching `Initialize`, and hardened `FindClientEngfuncs` with instruction-aligned scanning and writable-page verification.
  - Synchronized cross-thread state (`engfuncs`, `screenW/H`, `viewOrg` under `viewLock`, `hudSprHandles` under `sprLock`, atomic `orig*` and `HevRestore::prevHealth`), added sub-ms `clockFracMs` for >1000 FPS, preserved console overrides across hot-reload, and trusted `Flashlight` usermsg when hooked.
  - Hardened `GetEntityModelName` (`if (!ent)` guard, page-safe `ReadSafeCString`, called off-lock) and replaced the mutable `Hook_TextMessageGet` ring buffer with an immutable `static const client_textmessage_t`.
- **Render (`src/render/`)**:
  - Removed GL/ICD calls from static destructors (`~FontAtlas`, `~HudFboScaler`, `~GlFlashlight` defaulted; explicit `Destroy(gl)` retained) and added per-`HGLRC` extension resolution (`GlApi`, `FboApi`, `GlFlashApi`).
  - Added `ScopedUnbindPbo`, `glViewport`/`glColorMask`/FBO/texture-matrix preservation, re-entrant `HudFboScaler` pause depth, vertical corner clamping, and MSAA/blit error guards in `GlFlashlight`.
  - Synced `DrawActiveTitles` to `CaptionState::gameMs` and respected title RGB colors; pre-ensured glyphs in `FontAtlas::DrawText` before `glBegin` with dynamic 2048px atlas for large fonts and failed-glyph caching.
- **Core (`src/core/`)**:
  - Switched `log.cpp` to trivially-destructible `SRWLOCK` + off-lock formatting + Unicode `_wfopen`/`PathFromUtf8`, and fixed `ParseCmdlineGameDir` quote handling.
  - Added full Unicode path support (`PathFromUtf8`/`WideToUtf8`/`FindFirstFileW`), `f.bad()` checks, empty INI key rejection, `REG_SZ` NUL-termination, and ASCII-only case helpers in `config.cpp` and `database.cpp`.
  - Moved disk I/O off `SRWLOCK` in `ReloadAllFromDisk`, added automatic DB reload on language/pattern/fallback changes and page-cache invalidation on font/style changes, and fixed `text_layout.hpp` multi-page word wrapping and duration reservation.
- **Tools, Build, CI & Tests (`tools/dict_tool.py`, `src/build.bat`, `.github/workflows/build.yml`, `tests/core_tests.cpp`)**:
  - Hardened `dict_tool.py` (`--retranscribe` merge, atomic writes, WAV/PyAV/zip-bomb/URL/TSV validation, TUI EOF/`Ctrl+C` handling), made `src/build.bat` cwd-independent, aligned CI TSV checks with C++, and added regression tests #12–#15 with RAII temp dirs.

## v1.2 (2026-12-06)
### Isolated `hlcc/` Layout & Modder Dictionary Tool
- **Self-Contained `hlcc/` Directory**:
  - Runtime config, debug log, and mod dictionaries now live cleanly in `hlcc/` next to `version.dll` (`hlcc/subtitles.ini`, `hlcc/subtitles_debug.log`, `hlcc/<mod_name>/subtitles_*.tsv`, `titles_*.tsv`), keeping Half-Life's `valve/`, `bshift/`, and `gearbox/` directories untouched.
  - Preserved automatic fallback to legacy root paths (`subtitles.ini` and `<mod_name>/`) when `hlcc/` entries are absent.
  - Updated `package_release.ps1` to stage `version.dll`, `README.md`, `LICENSE` at archive root and `subtitles.ini` + mod TSVs under `hlcc/`.
- **Dictionary Tool (`tools/dict_tool.py`)**:
  - Added all-in-one Python CLI for GoldSrc modders (`init`, `build` with `faster-whisper` + `--no-whisper`, `check --fix`, and `probe` with `hlcc/` support).
- **Tests & Docs**:
  - Added unit tests in `tests/core_tests.cpp` for `hlcc/<mod>/` priority, legacy `<mod>/` fallback, and 3-tier third-party mod inheritance (`liblist.gam` + `[Mod:<gameDir>]`).
  - Updated `README.md`, `MODDER_GUIDE.md`, and `docs/CODE_MAP.md` to reflect the `hlcc/` layout and `tools/dict_tool.py`.

## v1.1.3 (2026-12-06)
### Stability, Thread-Safety & Security Fixes
- **Core (`src/core/`)**:
  - Synchronized `CheckIniHotReload` (`lastIniCheckTick`, `iniMtime`, `iniPath`) with `SRWLOCK`; `ReloadAllFromDisk` now returns `bool` and only advances `iniMtime` on successful load.
  - Made `Config::LoadIni` and `Database::ReloadAll` transactional (parse into temporaries and swap only on success) so transient file locks during hot-reload never wipe active settings or subtitles.
  - Added UTF-8 BOM stripping on the first INI line (`[Filtering]`), strict end-pointer validation in `ParseInt`/`ParseFloat`, and `std::isfinite` checks to reject `NaN`/`Inf`.
  - Synchronized `SetLogContext` and `LogMsg` with `std::mutex`.
  - Fixed `DropForChannelLocked` (`lastCapKey` reset and page trimming on `fadeOut`), unsigned underflow in `IsGamePausedLocked`, and speaker-prefix duplication in `AppendSubClausesFitting`.
  - Hardened `WrapTextWith` (consecutive space collapsing & character-level breaking for oversized single words), `SplitSentenceClauses` (`IsCharLowerW` for Cyrillic abbreviations), `LoadSubtitlesTsv` (`DURATION_MS` end-pointer validation), `SfxGroupKey` (token-boundary death matching), and `SelectEvictionIndex` (empty-deque guard).
- **Render (`src/render/`)**:
  - Preserved and restored `GL_CURRENT_PROGRAM` (`glUseProgram(0)`) and moved font atlas `EnsureReady` inside `glPushAttrib`/`glPushClientAttrib` in `OverlayRenderer::Render`; clamped `DrawActiveTitles` screen coordinates and guarded `hl2CapDurMs` against underflow.
  - Disabled `GL_TEXTURE_2D` on texture units `1..3` in `HudFboScaler::CompositeScaled`, clamped corner region widths at `scale > 1.5f` to prevent additive double-blending, and cleaned up `tex_`/`fbo_` on incomplete FBOs.
  - Added GL resource cleanup destructors (`~FontAtlas`, `~HudFboScaler`/`Destroy`, `~GlFlashlight`/`Destroy`), bounded `glGetError()` reset loops, guarded GLSL normal `normalize(cross(...))` against zero-length vectors, and added `GL_SAMPLES == 0` / `glReadBuffer(GL_BACK)` checks in `GlFlashlight`.
- **GoldSrc & Proxy (`src/goldsrc/`, `src/proxy/`)**:
  - Expanded `InsnLen32` prefix/opcode decoding (`F0`/`26`/`36`, `0x66` `imm16`, `F6`/`F7`, `69`/`6B`/`80`/`C6`, `0x0F` table), relocated all `rel32` branches in `InstallInlineHook` (rejecting short `rel8` prologues), and hardened `FindFunctionByStringXref` PE section bounds and backward scan.
  - Synchronized `GetSysVersion()` with `InitOnceExecuteOnce` (`GetSystemDirectoryW` + `LoadLibraryW`) and deferred heavy INI/TSV loading out of `DllMain` (`OS Loader Lock`) into `EnsureModDataLoaded()`.
  - Protected `cfg`, `activeGameDir`, and `db` accesses in `engine_hooks.cpp` with `SRWLOCK`, reset all `client.dll`-dependent `orig*` pointers on reload, and bounded `FindClientEngfuncs` to `SizeOfImage`.
  - Fixed `ProbeWavDurationMs` skipping `0`-byte chunks (`adv == 8`), added `VirtualQuery` readability checks (`IsReadablePtr`) in `GetEntityModelName`, made `HevRestore::voiceEnabled`/`prevBattery` atomic, and expanded `Hook_TextMessageGet` ring buffer to 32 slots.
- **Tests (`tests/core_tests.cpp`)**:
  - Added regression tests for UTF-8 BOM INI headers, `ParseFloat("NaN")`/`"inf"`/`"1.5abc"`, `ParseInt("10px")`, failed reload preservation, `IsGamePausedLocked` underflow, `WrapTextWith`, `SplitSentenceClauses`, `LoadSubtitlesTsv` (`"12abc"`), and `SfxGroupKey`.

## v1.1.2
- `fix(release): reliably resolve git tag in package_release.ps1`

## v1.1.1
- `captions_mode=full|dialogue`, updated `README.md` / `MODDER_GUIDE.md`, MIT `LICENSE`.

## v1.1
- Modular architecture (`core/` ← `render/` ← `goldsrc/` ← `proxy/`), perceived-volume + occlusion filter, context HL2 speakers, expanded SFX.

## v1.0c / v1.0b / v1.0
- Initial release baseline for Half-Life, Blue Shift, and Opposing Force, `hl2` style, and release packaging.
