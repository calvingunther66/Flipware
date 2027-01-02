# Main-menu styles as SD card plugins

Roadmap 2.7, issue [#125](https://github.com/calvingunther66/Flipware/issues/125).

## Why

Flipware's main menu (`applications/services/gui/modules/menu.c`) supports fourteen styles (`MenuStyle` in `lib/momentum/settings.h`), but only one style is active at a time. Keeping the drawing and navigation of the first nine in resident flash cost ~2.5 KB of internal flash in `menu.c` even when unused.

Moving the eight non-default styles into loadable `.fal` plugins on the SD card frees internal firmware flash while keeping every existing style working identically and consuming zero RAM when the menu is closed.

## What stays in firmware

- **Resident `MenuStyleList` fallback:** drawing and `Up`/`Down`/`Ok` handling for `MenuStyleList` remain resident in `applications/services/gui/modules/menu.c`, so the main menu still opens and navigates cleanly when no SD card is inserted or a plugin fails to load.
- **Public API unchanged:** `applications/services/gui/modules/menu.h` and `targets/f7/api_symbols.csv` (API 88.1) are untouched.
- **Internal plugin ABI:** `applications/services/gui/modules/menu_style_plugin.h` (not exported in `sdk_headers`) defines `MenuStylePlugin` (`draw`, `input`) and the `MenuStyleHelpers` vtable (`items_count`, `get_item`, `get_position`, `set_position`, `get_vertical_offset`, `set_vertical_offset`, `scroll_counter`, `get_name`, `centered_icon`, `centered_icon_scaled`, `set_orientation`, `dolphin_level`, `input_horizontal`, `input_two_column`). Keeping this vtable in resident `menu.c` prevents plugins from depending on private `M_ARRAY` internals, `canvas_i.h`, `icon_i.h`, or `dolphin_i.h`.

## Style plugins

Each non-List style lives under `applications/services/gui/modules/menu_styles/` and is declared as a `FlipperAppType.PLUGIN` (`requires=["gui"]`, `targets=["f7"]`) in `applications/services/gui/application.fam`, which packages it to `/ext/apps_data/gui/plugins/<appid>.fal`:

| Style | App ID / Plugin file | Source | `.fal` size |
| --- | --- | --- | ---: |
| `MenuStyleWii` | `menu_style_wii.fal` | `menu_styles/menu_style_wii.c` | 2,016 B |
| `MenuStyleDsi` | `menu_style_dsi.fal` | `menu_styles/menu_style_dsi.c` | 2,508 B |
| `MenuStylePs4` | `menu_style_ps4.fal` | `menu_styles/menu_style_ps4.c` | 2,384 B |
| `MenuStyleVertical` | `menu_style_vertical.fal` | `menu_styles/menu_style_vertical.c` | 2,052 B |
| `MenuStyleC64` | `menu_style_c64.fal` | `menu_styles/menu_style_c64.c` | 2,272 B |
| `MenuStyleCompact` | `menu_style_compact.fal` | `menu_styles/menu_style_compact.c` | 1,832 B |
| `MenuStyleMNTM` | `menu_style_mntm.fal` | `menu_styles/menu_style_mntm.c` | 3,132 B |
| `MenuStyleCoverFlow` | `menu_style_coverflow.fal` | `menu_styles/menu_style_coverflow.c` | 2,444 B |
| `MenuStyleGrid` | `menu_style_grid.fal` | `menu_styles/menu_style_grid.c` | 2,268 B |
| `MenuStyleMacintosh` | `menu_style_macintosh.fal` | `menu_styles/menu_style_macintosh.c` | 3,160 B |
| `MenuStyle3D` | `menu_style_3d.fal` | `menu_styles/menu_style_3d.c` | 2,252 B |
| `MenuStyleTerminal` | `menu_style_terminal.fal` | `menu_styles/menu_style_terminal.c` | 2,676 B |
| `MenuStyleEurocorp` | `menu_style_eurocorp.fal` | `menu_styles/menu_style_eurocorp.c` | 2,712 B |

The last five were added once styles no longer cost firmware flash (only their names do). They take their names from styles in RogueMaster's firmware, but were drawn from scratch for Flipware and share no code with it:

- **Grid:** pages of 4 by 2 icons, the name of the selected one in a bar on top. Up and Down change the row.
- **Macintosh:** a menu bar with a clock and one window with a striped title bar. Three icons a row, with labels.
- **3D:** boxes on a floor that runs to the horizon, the selected one up front.
- **Terminal:** white on black, a prompt, the list, and the command that OK runs. Left and Right move four lines.
- **Eurocorp:** a company terminal with the icon in a target frame, item number, level and battery bar. Left and Right move five lines.

A new style goes at the end of `MenuStyle`, because the setting is saved as a number.

## Lifecycle and fallback

1. **Async load on enter and style switch:** When `menu_enter()` runs (or if `momentum_settings.menu_style` changes while open) and the active style is not `MenuStyleList`, `menu.c` queues a non-blocking request on its internal background worker thread (`MenuStyleWorker`) to load `/ext/apps_data/gui/plugins/<name>.fal` via `PluginManager` (`MENU_STYLE_PLUGIN_APP_ID = "gui"`, `MENU_STYLE_PLUGIN_API_VERSION = 2`). Resident `MenuStyleList` renders immediately while the plugin loads, and the worker updates `MenuModel` and triggers a redraw once ready.
2. **Unload on free:** `menu_free()` signals and joins `MenuStyleWorker`, clears the model pointer, and frees the `PluginManager`, leaving 0 bytes of plugin RAM allocated when the menu is closed.
3. **Fallback:** If the SD card is absent, the `.fal` file is missing, or the plugin API version mismatches, `menu.c` logs `FURI_LOG_W("Menu", "Failed to load menu style ..., falling back to List")` once per enter and falls back seamlessly to resident `MenuStyleList`.

## Measured flash savings (`f7`, `COMPACT=1 DEBUG=0`)

| Metric | Baseline (`dev`) | After plugin split | Change |
|---|---:|---:|---:|
| Firmware image size | 814,036 B | 811,804 B | -2,232 B |
| `.text` | 637,784 B | 635,276 B | -2,508 B |
| `.rodata` | 175,052 B | 175,324 B | +272 B |
| Free flash below radio stack | 66,604 B | 68,836 B | +2,232 B |
| `menu.o` (`text` + `rodata`) | 4,597 B | 2,368 B | -2,229 B |
| `menu_draw_callback` | 2,928 B | 276 B | -2,652 B |
| `menu_input_callback` | 576 B | 274 B | -302 B |

## Emulator check

`scripts/menu_style_check.py` (the `menus` emulator check) picks every style in the Flipware app, opens the main menu, and checks that the style draws something of its own, reacts to the arrow keys and opens an app on OK. Then it takes a style's `.fal` off the card and checks that the menu shows List.

## Host test

`tests/host/menu_styles/run.sh` (run with `./fbt test_host`) verifies that every `MenuStyle` entry in `lib/momentum/settings.h` matches the plugin table in `applications/services/gui/modules/menu.c`, the `.c` sources in `applications/services/gui/modules/menu_styles/`, and the `FlipperAppType.PLUGIN` entries in `applications/services/gui/application.fam` (and that `menu_style_plugin.h` is not in `sdk_headers`).
