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

**HLCC** framework adds customizable closed captions to the Steam GoldSrc trilogy (**Half-Life**, **Opposing Force**, and **Blue Shift**) without modifying original game files. Includes `default` / `hl2` / `custom` visual styles, an in-game **F8** settings & audio diagnostics overlay (`F10` reload), built-in **EN / RU** translations (plus custom `.tsv` languages), per-mod profiles, and FBO HUD scaling.

### Installation
1. Download `HLCC-v*-win32.zip` from **Releases** and extract it next to `hl.exe` (only `version.dll` and the `hlcc/` folder are added to the game root).
2. Launch the game in **OpenGL** video mode.
3. **Linux / Steam Deck:** enable **Proton** in Steam compatibility properties and add to Launch Options:
   ```text
   WINEDLLOVERRIDES="version=n,b" %command%
   ```

### Quick `hlcc/subtitles.ini` & In-Game UI (`F8`) Reference
Press **`F8`** in-game to open the VGUI2 settings & audio diagnostics overlay (live preview, `Subtitles`, `Appearance & HUD`, `Audio Log`, atomic `Save`), or **`F10`** to reload config and dictionaries. Changes to `hlcc/subtitles.ini` also hot-reload within ~1 second. Console commands: `subtitles_style [default|hl2]`, `subtitles_mode [full|dialogue]`, `subtitles_debug [0|1]`, `subtitles_reload`, `subtitles_clear`, `hev_voice`.

| Section / Key | Description |
| :--- | :--- |
| `[Visual]` `style` / `font_name` / `font_size` | `default` (dynamic plate with `[Speaker]` tags), `hl2` (scrolling box, color & italic without NPC/HEV tags), or `custom`; GDI font and height (`0` = auto) |
| `[Visual]` `enable_f8_menu` / `enable_f10_reload` / `ui_lang` | Toggle `F8` overlay / `F10` reload hotkeys (`1`/`0`), or override overlay UI language (`ru`/`en`) |
| `[Visual]` `bottom_margin_pct` / `max_width_pct` / `max_lines` | Screen position, plate width (`%`), and max visible lines |
| `[Visual]` `bg_color` / `bg_alpha` / `bg_radius` | Plate RGB background color, opacity (`0..255`), and corner radius |
| `[Colors]` `color_scientist`, `color_hev`, `color_sfx`, ... | Custom RGB colors per speaker/SFX role |
| `[Filtering]` `captions_mode` / `min_volume` / `check_occlusion` | `full` (speech + SFX) or `dialogue` (speech only), audibility threshold (`use_attenuation_cutoff`), wall/glass occlusion |
| `[Filtering]` `restore_unused_hev` / `auto_wav_timing` | Restores unused HEV suit cues; optional `.wav` duration probing (`1`) |
| `[HUD]` `hud_scale` / `hud_compact_armor` | Offscreen FBO HUD scaling and compact armor spacing |
| `[Mod:<gameDir>]` | Per-mod overrides (e.g. `[Mod:bshift]`, `[Mod:gearbox]`, `[Mod:hl1mmod]`) |
| `[Files]` `language` / `subtitles_pattern` / `titles_pattern` | `auto`, `ru`, `en`, or custom **INT** TSV filename patterns (`subtitles_de.tsv`) |

Architecture, building from source (`LLVM-MinGW`), mod adaptation, and translation rules: **[MODDER_GUIDE.md](MODDER_GUIDE.md)** · License: **[MIT](LICENSE)**.

---

## Русский

**HLCC** фреймворк добавляет настраиваемые субтитры в Steam-трилогию на GoldSrc (**Half-Life**, **Opposing Force** и **Blue Shift**), не затрагивая оригинальные файлы игры. В комплекте стили оформления (`default`, `hl2`, `custom`), внутриигровое меню настроек и диагностики по **`F8`** (перезагрузка по **`F10`**), русский и английский переводы из коробки (плюс подключение своих `.tsv`), отдельные профили для модов и масштабирование HUD через FBO.

### Установка
1. Скачайте `HLCC-v*-win32.zip` из **Releases** и распакуйте в корневую папку с `hl.exe` (рядом с `hl.exe` появятся только `version.dll` и папка `hlcc/`).
2. Запускайте игру в режиме **OpenGL**.
3. **Linux / Steam Deck:** включите **Proton** в свойствах совместимости Steam и добавьте в параметры запуска:
   ```text
   WINEDLLOVERRIDES="version=n,b" %command%
   ```

### Быстрая настройка (`F8` и `hlcc/subtitles.ini`)
Нажмите **`F8`** в игре, чтобы открыть оверлей настроек и диагностики звука в стиле Half-Life (`Субтитры`, `Внешний вид и HUD`, `Диагностика звука`, живой предпросмотр, `ОК`/`Применить`), или **`F10`** для перезагрузки. Правки в `hlcc/subtitles.ini` также подхватываются автоматически за ~1 секунду. Консольные команды: `subtitles_style [default|hl2]`, `subtitles_mode [full|dialogue]`, `subtitles_debug [0|1]`, `subtitles_reload`, `subtitles_clear`, `hev_voice`.

| Секция / Ключ | Назначение |
| :--- | :--- |
| `[Visual]` `style` / `font_name` / `font_size` | Пресет `default` (плашка со `[Спикерами]`), `hl2` (окно со скроллом, цвет и курсив без тегов NPC/HEV) или `custom`; шрифт и размер (`0` = авто) |
| `[Visual]` `enable_f8_menu` / `enable_f10_reload` / `ui_lang` | Включение горячих клавиш `F8` / `F10` (`1`/`0`) и язык интерфейса оверлея (`ru`/`en`) |
| `[Visual]` `bottom_margin_pct` / `max_width_pct` / `max_lines` | Отступ снизу (`%`), ширина плашки (`%`) и лимит строк на экране |
| `[Visual]` `bg_color` / `bg_alpha` / `bg_radius` | Цвет фона (RGB), прозрачность (`0..255`) и скругление углов |
| `[Colors]` `color_scientist`, `color_hev`, `color_sfx`, ... | RGB-цвета для каждой роли и SFX |
| `[Filtering]` `captions_mode` / `min_volume` / `check_occlusion` | `full` (речь + SFX) или `dialogue` (только реплики), порог слышимости (`use_attenuation_cutoff`), учёт стен/стекла |
| `[Filtering]` `restore_unused_hev` / `auto_wav_timing` | Восстановление неиспользуемых фраз HEV; замер длительности по `.wav` (`1`) |
| `[HUD]` `hud_scale` / `hud_compact_armor` | Масштаб HUD через FBO и компактная броня |
| `[Mod:<gameDir>]` | Переопределения под конкретный мод (`[Mod:bshift]`, `[Mod:gearbox]`, `[Mod:hl1mmod]`) |
| `[Files]` `language` / `subtitles_pattern` / `titles_pattern` | `auto`, `ru`, `en` или свой **INT**-перевод (`subtitles_de.tsv`, `titles_de.tsv`) |

Архитектура (`core` / `render` / `goldsrc` / `proxy`), сборка из исходников (`LLVM-MinGW`) и руководство для моддеров: **[MODDER_GUIDE.md](MODDER_GUIDE.md)** · Лицензия: **[MIT](LICENSE)**.
