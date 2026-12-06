# HLCC Engine Code Map

Auto-scanned map of `src/` and `tests/` (`core/` ← `render/` ← `goldsrc/` ← `proxy/`).

## `src/core/` — Pure Subtitle Logic (Zero OpenGL / GoldSrc Dependencies)
- `core/log.hpp` (12) / `core/log.cpp` (74) — `SetLogContext`, `LogMsg`, `Utf8ToWide`, `ParseCmdlineGameDir`.
- `core/config.hpp` (127) / `core/config.cpp` (389) — `Rgb`, `RoleCat`, `RoleRule`, `Config`; INI/profile parser (`LoadIni`), language detection (`DetectAutoLanguage`), `InitDefaultRoles`, `Classify`.
- `core/database.hpp` (37) / `core/database.cpp` (188) — `SubtitleEntry`, `Database`; `NormalizeKey`, `ReloadAll`, `ReadLiblistFallbackDir`, `FindSubtitle`.
- `core/caption_state.hpp` (126) / `core/caption_state.cpp` (103) — `ActiveCaption`, `ActiveTitle`, `CaptionState`; priority eviction (`CaptionPriority`, `SelectEvictionIndex`), `SfxGroupKey`, `DropForChannelLocked`, `IsGamePausedLocked`, `CheckIniHotReload`.
- `core/text_layout.hpp` (210) / `core/text_layout.cpp` (35) — `WrapTextWith`, `SplitSentenceClauses`.

## `src/render/` — OpenGL Overlay & Visual Extras (Depends on `core/` only)
- `render/gl_font.hpp` (168) / `render/gl_font.cpp` (359) — `GlApi`, `Glyph`, `FontAtlas` (GDI glyph rasterization & GL texture atlas).
- `render/overlay_render.hpp` (34) / `render/overlay_render.cpp` (367) — `OverlayRenderer::Render` (`default` and `hl2` caption styles, chapter titles).
- `render/hud_fbo_scaler.hpp` (67) / `render/hud_fbo_scaler.cpp` (206) — `FboApi`, `HudFboScaler` (offscreen RGBA8 FBO HUD capture & scaled composite).
- `render/flashlight_gl.hpp` (120) / `render/flashlight_gl.cpp` (441) — `GlFlashApi`, `GlFlashlight` (depth-buffer 3D projected OpenGL flashlight).

## `src/goldsrc/` — Engine ABI, Hooks & Audio Pipeline
- `goldsrc/goldsrc.hpp` (239) — GoldSrc structs (`cl_enginefunc_t`, `sfx_t`, `pmtrace_t`, `ref_params_t`, `triangleapi_t`, `efx_api_t`, `dlight_t`, `VGuiSurface`).
- `goldsrc/hook_x86.hpp` (26) / `goldsrc/hook_x86.cpp` (159) — `InsnLen32`, `InstallInlineHook`, `FindFunctionByStringXref`.
- `goldsrc/hev_restore.hpp` (49) / `goldsrc/hev_restore.cpp` (167) — `HevCue`, `HevRestore` (unused HEV suit cue restoration, `hev_voice`).
- `goldsrc/sound_handler.hpp` (29) / `goldsrc/sound_handler.cpp` (512) — sound filtering, `ComputePerceivedVolume`, `ComputeOcclusionFactor`, `ProbeWavDurationMs`, `ResolveSpecialistTagFromEntity`, `Hook_TextMessageGet`.
- `goldsrc/engine_hooks.hpp` (131) / `goldsrc/engine_hooks.cpp` (717) — `EngineContext`, `hw.dll`/`client.dll`/`opengl32.dll` hooks, `CompactHudAdjustX`, `subtitles_*` console commands.

## `src/proxy/`, Build & `tests/`
- `proxy/main.cpp` (16), `proxy/version_proxy.cpp` (126), `proxy/version.def` (19) — `DllMain` entry point and Win32 `version.dll` export forwarder.
- `src/build.bat` (25) — 32-bit `LLVM-MinGW` build script for `version.dll`.
- `tests/core_tests.cpp` (161), `tests/run_tests.bat` (18) — standalone unit tests for `core/`.
