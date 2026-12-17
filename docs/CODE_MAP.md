# HLCC Engine Code Map

Auto-scanned map of `src/` and `tests/` (`core/` ← `render/` ← `goldsrc/` ← `proxy/`).

## `src/core/` — Pure Subtitle Logic (Zero OpenGL / GoldSrc Dependencies)
- `core/log.hpp` (16) / `core/log.cpp` (132) — `SetLogContext`, `LogMsg` (`SRWLOCK`-synchronized, off-lock formatting, Unicode `_wfopen` to `hlcc/subtitles_debug.log`), `Utf8ToWide`, `WideToUtf8`, `PathFromUtf8`, `ParseCmdlineGameDir`.
- `core/config.hpp` (153) / `core/config.cpp` (733) — `Rgb`, `RoleCat`, `RoleRule`, `Config`; atomic/BOM/Unicode-safe INI/profile parser (`LoadIni`), comment- & `[Mod:*]`-preserving atomic `SaveIniInPlace`, `ResetToDefaults`, `DetectAutoLanguage`, `InitDefaultRoles`, `Classify`.
- `core/database.hpp` (43) / `core/database.cpp` (238) — `SubtitleEntry`, `ReloadResult`, `Database`; `NormalizeKey`, transactional Unicode `ReloadAll` (`hlcc/<mod>/` with legacy `<mod>/` fallback), `ReadLiblistFallbackDir`, `FindSubtitle`.
- `core/caption_state.hpp` (161) / `core/caption_state.cpp` (256) — `ActiveCaption`, `ActiveTitle`, `AudioLogEntry`, `CaptionState`; priority eviction (`CaptionPriority`, `SelectEvictionIndex`), `SfxGroupKey`, `DropForChannelLocked`, `IsGamePausedLocked`, `PushAudioLogLocked`, `SetToastLocked`, off-lock `ReloadAllFromDisk`/`SaveIniToDisk`, `CheckIniHotReload`.
- `core/text_layout.hpp` (243) / `core/text_layout.cpp` (35) — `WrapTextWith`, `SplitSentenceClauses`, `AppendWordChunksFitting`, `AppendSubClausesFitting`, `BuildCaptionPages`.
- `core/input_capture_logic.hpp` (140) — Win32-free `VirtualMouse` & `CursorModeResolver` (hardware vs software cursor switching for the F8 overlay).

## `src/render/` — OpenGL Overlay & Visual Extras (Depends on `core/` only)
- `render/gl_font.hpp` (203) / `render/gl_font.cpp` (415) — `GlApi` (per-`HGLRC` extension resolution, `ScopedUnbindPbo`), `Glyph`, `FontAtlas` (GDI glyph rasterization, dynamic 1024/2048 atlas, failed-glyph cache, explicit `Destroy`).
- `render/ui_input.hpp` (25) — `UiInput` per-frame mouse/wheel/keyboard snapshot for `SettingsOverlay`.
- `render/overlay_render.hpp` (35) / `render/overlay_render.cpp` (456) — `OverlayRenderer::Render` (`default`/`hl2`/`custom` caption styles, live F8 preview banner, VGUI2 top HUD toast notifications, game-time chapter titles, `GL_CURRENT_PROGRAM`/`glViewport`/attrib preservation).
- `render/settings_overlay.hpp` (95) / `render/settings_overlay.cpp` (1336) — zero-dependency OpenGL 1.x F8 settings & diagnostics window styled after Half-Life VGUI2 (`TrackerScheme.res`): `Subtitles`, `Appearance & HUD`, `Audio Log` tabs, `PropertySheet` tabs, `ComboBox` dropdowns, radio groups, free resizing with corner grip, `Defaults` / `OK` / `Cancel` / `Apply` footer, software cursor.
- `render/hud_fbo_scaler.hpp` (74) / `render/hud_fbo_scaler.cpp` (296) — `FboApi` (per-`HGLRC`), `HudFboScaler` (offscreen RGBA8 FBO HUD capture, re-entrant `PauseCapture`/`ResumeCapture` depth, multitexture/shader/scissor-safe scaled composite with adaptive weapon-menu bounds, explicit `Destroy`).

## `src/goldsrc/` — Engine ABI, Hooks & Audio Pipeline
- `goldsrc/goldsrc.hpp` (221) — GoldSrc structs (`cl_enginefunc_t`, `sfx_t`, `pmtrace_t`, `ref_params_t`, `triangleapi_t`, `VGuiSurface`).
- `goldsrc/hook_x86.hpp` (27) / `goldsrc/hook_x86.cpp` (346) — `InsnLen32` (full 0x66/0x67/0x0F38/0x0F3A), `InstallInlineHook` (atomic 8-byte patch, pre-patch `publishOrig`, `rel32` relocation, `rel8`/short-fn guards), `FindFunctionByStringXref` (PE bounds & opcode-validated xref scan).
- `goldsrc/input_capture.hpp` (31) / `goldsrc/input_capture.cpp` (595) — Win32/SDL2 F8 input capture (`WndProc` subclassing + `user32` cursor/key/RawInput hooks, hardware/software cursor resolution, closing-click suppression).
- `goldsrc/hev_restore.hpp` (50) / `goldsrc/hev_restore.cpp` (171) — `HevCue`, `HevRestore` (unused HEV suit cue restoration, `hev_voice`, atomic `voiceEnabled`/`prevBattery`/`prevHealth`).
- `goldsrc/sound_handler.hpp` (29) / `goldsrc/sound_handler.cpp` (607) — sound filtering, `ComputePerceivedVolume`, `ComputeOcclusionFactor`, `ProbeWavDurationMs`, page-safe `ReadSafeCString`/`GetEntityModelName` (off-lock), Audio Log recording, immutable suppressed `Hook_TextMessageGet`.
- `goldsrc/engine_hooks.hpp` (134) / `goldsrc/engine_hooks.cpp` (1088) — immortal `EngineContext& g_ctx`, `ShutdownMod`/`IsShuttingDown`, Loader-Lock-safe `InitMod`, exact-basename `LoadLibrary{A,W,ExA,ExW}` hooks, F8/F10 hotkeys, `hw.dll`/`client.dll`/`opengl32.dll` hooks, `HUD_Redraw`-ordered FBO HUD composite, sub-ms `clockFracMs`, `CompactHudAdjustX`, `subtitles_*` console commands.

## `src/proxy/`, Build, `tools/` & `tests/`
- `proxy/main.cpp` (18), `proxy/version_proxy.cpp` (134), `proxy/version.def` (19) — `DllMain` (`InitMod` / `ShutdownMod`) and lock-free `std::atomic<HMODULE>` Win32 `version.dll` export forwarder.
- `src/build.bat` (30) — 32-bit `LLVM-MinGW` build script for `version.dll` (cwd-independent via `pushd "%~dp0"`).
- `tools/dict_tool.py` (1209) — GoldSrc modder CLI & TUI (`init`, `build` with `faster-whisper`/`--asr` external CLI/batch/HTTP backends/`--retranscribe`, `check`, `probe` with `hlcc/` support) for `subtitles_*.tsv` and `titles_*.tsv`.
- `tests/core_tests.cpp` (519), `tests/run_tests.bat` (18) — standalone unit tests for `core/` (19 test suites with RAII temp dir).
