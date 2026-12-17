# Changelog

## v1.3.0 (2026-12-17)
### Added
- In-game VGUI2 settings & audio diagnostics overlay (**F8**) styled after Half-Life (`Subtitles`, `Appearance & HUD`, `Audio Log` with search/filters, live preview, `custom` style, free window resizing, `Defaults` / `OK` / `Cancel` / `Apply`).
- **F10** quick reload hotkey and VGUI2 HUD toast notifications.
- Comment- and `[Mod:*]`-preserving `subtitles.ini` saving (`SaveIniInPlace`) and `ResetToDefaults`.

### Changed
- Removed the experimental 3D OpenGL flashlight (`flashlight_gl`) to keep the engine focused, reliable, and free of GoldSrc 0-lightmap post-processing compromises.

### Fixed
- **HUD Scaling**: moved HUD composite behind console/ESC/VGUI2 menus, enabled live `hud_scale` / `hud_compact_armor` toggling without map reload, and prevented armor/weapon-menu clipping.

## v1.2.1 (2026-12-14)
### Fixed
- **Stability & Thread-Safety**: removed OS Loader Lock deadlocks and disk I/O from `DllMain`, added clean shutdown barrier, hardened x86 inline hooks and PE scanning, and synchronized cross-thread engine/UI state.
- **Render & Unicode**: fixed OpenGL context/FBO/PBO state preservation, synced chapter titles to game time, and added full Unicode path support across logs, INI, and TSV loaders.
- **Tools & CI**: hardened `tools/dict_tool.py` (`--retranscribe`, atomic writes, TUI input, archive safety) and aligned CI TSV validation with engine rules.

## v1.2 (2026-12-06)
### Added
- Self-contained `hlcc/` directory layout (`hlcc/subtitles.ini`, `hlcc/subtitles_debug.log`, `hlcc/<mod>/`), keeping game directories untouched while preserving legacy fallback.
- `tools/dict_tool.py` CLI/TUI for generating, transcribing, validating, and probing GoldSrc subtitle packs.

## v1.1.3 (2026-12-06)
### Fixed
- Transactional INI/TSV hot-reload, UTF-8 BOM & numeric validation, text wrapping/CJK-safe layout fixes, OpenGL state/resource cleanup, and audio occlusion/WAV probing guards.

## v1.1.2
- Reliable git tag resolution in `package_release.ps1`.

## v1.1.1
- Added `captions_mode=full|dialogue`, MIT `LICENSE`, and updated `README.md` / `MODDER_GUIDE.md`.

## v1.1
- Modular architecture (`core/` ← `render/` ← `goldsrc/` ← `proxy/`), perceived-volume & occlusion filtering, context HL2 speakers, and expanded SFX.

## v1.0c / v1.0b / v1.0
- Initial release for Half-Life, Blue Shift, and Opposing Force with `hl2` style and release packaging.
