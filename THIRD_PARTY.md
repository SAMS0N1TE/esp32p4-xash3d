# Third-party code and licenses

The code in this repository is GPL-3.0 (see [LICENSE](LICENSE)) except for the parts below.

| Path | Origin | License |
|---|---|---|
| `hlsdk/hlsdk-esp32.patch`, `hlsdk/client_entry.cpp`, `hlsdk/server_entry.cpp` | Changes to and glue for [hlsdk-portable](https://github.com/FWGS/hlsdk-portable) (Half-Life 1 SDK) | Half-Life 1 SDK License, see [hlsdk/LICENSE](hlsdk/LICENSE). Free distribution only. |
| `hlsdk/freevgui-esp32.patch` | Change to FreeVGUI, a submodule of hlsdk-portable | BSD 3-Clause, see [hlsdk/LICENSE.freevgui](hlsdk/LICENSE.freevgui) |
| `components/e3d` | e3d, from [giltal's ESP32-P4 3D Engine](https://github.com/giltal/ESP32_P4_3D_Engine) | MIT, see [components/e3d/LICENSE](components/e3d/LICENSE) |
| `common/waveshare43_panel.inc` | ST7701 register table from the [Waveshare 4.3-inch BSP](https://github.com/waveshareteam/Waveshare-ESP32-components/tree/master/bsp/esp32_p4_wifi6_touch_lcd_4_3) | Apache-2.0, see [LICENSE.waveshare](LICENSE.waveshare) |
| `components/ui_font/ls_font_mono_*.c` | Bitmaps rendered from DejaVu Sans Mono | DejaVu Fonts License, see [components/ui_font/DEJAVU-LICENSE.txt](components/ui_font/DEJAVU-LICENSE.txt) |

## Fetched at build time

These are not included here. The build uses your own checkouts at the commits listed in the README.

| Project | License |
|---|---|
| [Xash3D FWGS](https://github.com/FWGS/xash3d-fwgs) | GPL-3.0-or-later |
| [hlsdk-portable](https://github.com/FWGS/hlsdk-portable) | Half-Life 1 SDK License |
| [minimp3](https://github.com/lieff/minimp3) | CC0-1.0 |
| ESP-IDF and Espressif components | Apache-2.0 |

## Game data

No Valve game data is included or downloaded by the build. Half-Life maps, models, textures,
sounds and other content belong to Valve Corporation. Use your own copy of the game.

Firmware built from this repository links code under the Half-Life 1 SDK License. Distribute
such builds only free of charge, with the SDK license included.
