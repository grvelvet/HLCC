# HLCC Engine Code Map

Auto-scanned map of `src/` and `tests/` (`core/` ← `render/` ← `goldsrc/` ← `proxy/`).

## `src/core/` — Pure Subtitle Logic (Zero OpenGL / GoldSrc Dependencies)
- `core/log.hpp` (12) / `core/log.cpp` (82) — `SetLogContext`, `LogMsg` (`std::mutex`-synchronized, writes to `hlcc/subtitles_debug.log` when `hlcc/` exists), `Utf8ToWide`, `ParseCmdlineGameDir`.
- `core/config.hpp` (127) / `core/config.cpp` (399) — `Rgb`, `RoleCat`, `RoleRule`, `Config`; atomic/BOM-safe INI/profile parser (`LoadIni`, `ParseInt`/`ParseFloat` with `NaN`/trailing checks), `DetectAutoLanguage`, `InitDefaultRoles`, `Classify`.
- `core/database.hpp` (37) / `core/database.cpp` (207) — `SubtitleEntry`, `Database`; `NormalizeKey`, transactional `ReloadAll` (`hlcc/<mod>/` with legacy `<mod>/` fallback), `ReadLiblistFallbackDir`, `FindSubtitle`.
- `core/caption_state.hpp` (130) / `core/caption_state.cpp` (141) — `ActiveCaption`, `ActiveTitle`, `CaptionState`; priority eviction (`CaptionPriority`, `SelectEvictionIndex`), `SfxGroupKey`, `DropForChannelLocked`, `IsGamePausedLocked`, `ReloadAllFromDisk`, lock-safe `CheckIniHotReload`.
- `core/text_layout.hpp` (238) / `core/text_layout.cpp` (35) — `WrapTextWith`, `SplitSentenceClauses`, `AppendSubClausesFitting`, `BuildCaptionPages`.

## `src/render/` — OpenGL Overlay & Visual Extras (Depends on `core/` only)
- `render/gl_font.hpp` (174) / `render/gl_font.cpp` (376) — `GlApi`, `Glyph`, `FontAtlas` (GDI glyph rasterization, GL texture atlas, `~FontAtlas` GL cleanup).
- `render/overlay_render.hpp` (34) / `render/overlay_render.cpp` (386) — `OverlayRenderer::Render` (`default` and `hl2` caption styles, chapter titles, `GL_CURRENT_PROGRAM` & attrib preservation).
- `render/hud_fbo_scaler.hpp` (71) / `render/hud_fbo_scaler.cpp` (251) — `FboApi`, `HudFboScaler` (offscreen RGBA8 FBO HUD capture, multitexture-safe scaled composite, `~HudFboScaler`/`Destroy`).
- `render/flashlight_gl.hpp` (127) / `render/flashlight_gl.cpp` (487) — `GlFlashApi`, `GlFlashlight` (depth-buffer 3D projected OpenGL flashlight, MSAA-guarded `glCopyTexSubImage2D`, `~GlFlashlight`/`Destroy`).

## `src/goldsrc/` — Engine ABI, Hooks & Audio Pipeline
- `goldsrc/goldsrc.hpp` (239) — GoldSrc structs (`cl_enginefunc_t`, `sfx_t`, `pmtrace_t`, `ref_params_t`, `triangleapi_t`, `efx_api_t`, `dlight_t`, `VGuiSurface`).
- `goldsrc/hook_x86.hpp` (26) / `goldsrc/hook_x86.cpp` (241) — `InsnLen32`, `InstallInlineHook` (full `rel32` relocation & `rel8` guard), `FindFunctionByStringXref` (PE section-bounds & read-flag safe).
- `goldsrc/hev_restore.hpp` (50) / `goldsrc/hev_restore.cpp` (172) — `HevCue`, `HevRestore` (unused HEV suit cue restoration, `hev_voice`, atomic `voiceEnabled`/`prevBattery`).
- `goldsrc/sound_handler.hpp` (29) / `goldsrc/sound_handler.cpp` (526) — sound filtering, `ComputePerceivedVolume`, `ComputeOcclusionFactor`, `ProbeWavDurationMs`, `IsReadablePtr` / `ResolveSpecialistTagFromEntity`, `Hook_TextMessageGet`.
- `goldsrc/engine_hooks.hpp` (131) / `goldsrc/engine_hooks.cpp` (775) — `EngineContext`, deferred `EnsureModDataLoaded`, `hw.dll`/`client.dll`/`opengl32.dll` hooks, `CompactHudAdjustX`, `subtitles_*` console commands.

## `src/proxy/`, Build, `tools/` & `tests/`
- `proxy/main.cpp` (16), `proxy/version_proxy.cpp` (130), `proxy/version.def` (19) — `DllMain` entry point and `InitOnceExecuteOnce`-synchronized Win32 `version.dll` export forwarder.
- `src/build.bat` (25) — 32-bit `LLVM-MinGW` build script for `version.dll`.
- `tools/dict_tool.py` (444) — GoldSrc modder CLI (`init`, `build` with `faster-whisper`, `check`, `probe` with `hlcc/` support) for `subtitles_*.tsv` and `titles_*.tsv`.
- `tests/core_tests.cpp` (286), `tests/run_tests.bat` (18) — standalone unit tests for `core/`.
