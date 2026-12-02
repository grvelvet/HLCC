# Half-Life Closed Captions (HLCC)

<p align="center">
  <img src="docs/hlcc_logo.jpg" alt="HLCC — Closed Captions Engine" width="640">
</p>

<p align="center">
  <a href="#english">English</a> | <a href="#русский">Русский</a>
</p>

![HLCC Preview](docs/screenshots/preview.gif)

| English (`hl2`) | Русский (`hl2`) | Combat / Multi-role (`default`) |
| :---: | :---: | :---: |
| ![English](docs/screenshots/preview_en.jpg) | ![Russian](docs/screenshots/preview_ru.jpg) | ![Combat](docs/screenshots/preview_combat.jpg) |

---

## English

**HLCC** is a closed-captions and OpenGL overlay `version.dll` proxy for the Steam GoldSrc trilogy (**Half-Life**, **Opposing Force**, and **Blue Shift**). It hooks engine audio (`hw.dll`) and client state (`client.dll`) at runtime without modifying game files. Supports `default` and `hl2` visual styles, **EN / RU / INT** localization (auto-detected EN/RU plus custom `subtitles_*.tsv` in `[Files]`), per-mod `[Mod:*]` profiles, FBO HUD scaling, and an optional 3D OpenGL flashlight.

### Installation
1. Download `HLCC-v*-win32.zip` from **Releases** and extract it next to `hl.exe`.
2. Launch the game in **OpenGL** video mode.
3. **Linux / Steam Deck:** enable **Proton** in Steam compatibility properties and add to Launch Options:
   ```text
   WINEDLLOVERRIDES="version=n,b" %command%
   ```

### Quick `subtitles.ini` Reference
Changes hot-reload in-game within ~1 second. Console commands: `subtitles_style [default|hl2]`, `subtitles_mode [full|dialogue]`, `subtitles_debug [0|1]`, `subtitles_reload`, `subtitles_clear`, `hev_voice`.

| Section / Key | Description |
| :--- | :--- |
| `[Visual]` `style` / `font_name` / `font_size` | `default` (dynamic plate with `[Speaker]` tags) or `hl2` (scrolling box, color & italic without NPC/HEV tags); GDI font and height (`0` = auto) |
| `[Visual]` `bottom_margin_pct` / `max_width_pct` / `max_lines` | Screen position, plate width (`%`), and max visible lines |
| `[Visual]` `bg_color` / `bg_alpha` / `bg_radius` | Plate RGB background color, opacity (`0..255`), and corner radius |
| `[Colors]` `color_scientist`, `color_hev`, `color_sfx`, ... | Custom RGB colors per speaker/SFX role |
| `[Filtering]` `captions_mode` / `min_volume` / `check_occlusion` | `full` (speech + SFX) or `dialogue` (speech only), audibility threshold (`use_attenuation_cutoff`), wall/glass occlusion |
| `[Filtering]` `restore_unused_hev` / `auto_wav_timing` | Restores unused HEV suit cues; optional `.wav` duration probing (`1`) |
| `[HUD]` `hud_scale` / `hud_compact_armor` / `enable_gl_flashlight` | Offscreen FBO HUD scaling, compact armor spacing, and 3D OpenGL flashlight |
| `[Mod:<gameDir>]` | Per-mod overrides (e.g. `[Mod:bshift]`, `[Mod:gearbox]`, `[Mod:hl1mmod]`) |
| `[Files]` `language` / `subtitles_pattern` / `titles_pattern` | `auto`, `ru`, `en`, or custom **INT** TSV filename patterns (`subtitles_de.tsv`) |

Architecture, building from source (`LLVM-MinGW`), mod adaptation, and translation rules: **[MODDER_GUIDE.md](MODDER_GUIDE.md)** · License: **[MIT](LICENSE)**.

---

## Русский

**HLCC** — прокси `version.dll` с субтитрами и OpenGL-оверлеем для Steam-трилогии на GoldSrc (**Half-Life**, **Opposing Force**, **Blue Shift**). Подключается к `hw.dll` и `client.dll` на лету без изменения оригинальных файлов игры. Поддерживает стили `default` и `hl2`, локализацию **RU / EN / INT** (автоопределение RU/EN + любой свой перевод через `subtitles_*.tsv` в `[Files]`), профили модов `[Mod:*]`, масштабирование HUD и опциональный 3D OpenGL-фонарик.

### Установка
1. Скачайте `HLCC-v*-win32.zip` из **Releases** и распакуйте в корневую папку с `hl.exe`.
2. Запускайте игру в режиме **OpenGL**.
3. **Linux / Steam Deck:** включите **Proton** в свойствах совместимости Steam и добавьте в параметры запуска:
   ```text
   WINEDLLOVERRIDES="version=n,b" %command%
   ```

### Краткая справка по `subtitles.ini`
Настройки подхватываются в игре автоматически за ~1 секунду. Консольные команды: `subtitles_style [default|hl2]`, `subtitles_mode [full|dialogue]`, `subtitles_debug [0|1]`, `subtitles_reload`, `subtitles_clear`, `hev_voice`.

| Секция / Ключ | Назначение |
| :--- | :--- |
| `[Visual]` `style` / `font_name` / `font_size` | Пресет `default` (плашка со `[Спикерами]`) или `hl2` (окно со скроллом, цвет и курсив без тегов NPC/HEV); шрифт и размер (`0` = авто) |
| `[Visual]` `bottom_margin_pct` / `max_width_pct` / `max_lines` | Отступ снизу (`%`), ширина плашки (`%`) и лимит строк на экране |
| `[Visual]` `bg_color` / `bg_alpha` / `bg_radius` | Цвет фона (RGB), прозрачность (`0..255`) и скругление углов |
| `[Colors]` `color_scientist`, `color_hev`, `color_sfx`, ... | RGB-цвета для каждой роли и SFX |
| `[Filtering]` `captions_mode` / `min_volume` / `check_occlusion` | `full` (речь + SFX) или `dialogue` (только реплики), порог слышимости (`use_attenuation_cutoff`), учёт стен/стекла |
| `[Filtering]` `restore_unused_hev` / `auto_wav_timing` | Восстановление неиспользуемых фраз HEV; замер длительности по `.wav` (`1`) |
| `[HUD]` `hud_scale` / `hud_compact_armor` / `enable_gl_flashlight` | Масштаб HUD через FBO, компактная броня и 3D OpenGL-фонарик |
| `[Mod:<gameDir>]` | Переопределения под конкретный мод (`[Mod:bshift]`, `[Mod:gearbox]`, `[Mod:hl1mmod]`) |
| `[Files]` `language` / `subtitles_pattern` / `titles_pattern` | `auto`, `ru`, `en` или свой **INT**-перевод (`subtitles_de.tsv`, `titles_de.tsv`) |

Архитектура (`core` / `render` / `goldsrc` / `proxy`), сборка из исходников (`LLVM-MinGW`) и руководство для моддеров: **[MODDER_GUIDE.md](MODDER_GUIDE.md)** · Лицензия: **[MIT](LICENSE)**.
