# Half-Life on the ESP32-P4

A port of the [Xash3D FWGS](https://github.com/FWGS/xash3d-fwgs) engine and the
[hlsdk-portable](https://github.com/FWGS/hlsdk-portable) game code to the ESP32-P4.
It plays the Half-Life campaign and a practice deathmatch from your own copy of the game
on a microSD card.

This repository holds no game files. You need a legal copy of Half-Life, and you copy its
`valve` folder to the card yourself.

## Features

- Full campaign from the FWGS main menu: New Game, Load Game, Save, and level transitions.
- Practice deathmatch against one bot on `frenzy`.
- Software renderer at 200 x 120 (default), 320 x 192 or 400 x 240, scaled to the panel by the PPA.
- 22.05 kHz audio through the ES8311 codec, with MP3 soundtrack playback.
- One or two TK21 analog sticks, plus touch look.
- Pause menu settings for volume, brightness, look speed, stick sensitivity, dead zone and stick layout. Settings are saved in NVS.
- The server and client game modules are cross-built to RV32 and loaded with Espressif's ELF loader. The server module is embedded in the firmware by default.

## Hardware

- Waveshare ESP32-P4-WIFI6-Touch-LCD-4.3: 480 x 800 MIPI DSI panel (ST7701), GT911 touch.
- 32 MB flash and PSRAM, ESP32-P4 revision 1.x.
- microSD card, FAT32 or exFAT.
- Speaker on the board's ES8311 output.
- One or two Lonely Binary TK21 stick modules.

| Stick | X | Y | Buttons | Stick click |
|---|---|---|---|---|
| Left (required) | GPIO21 | GPIO22 | GPIO49 | GPIO5 |
| Right (optional) | GPIO50 | GPIO51 | GPIO52 | GPIO3 |

## Build

You need ESP-IDF 5.5.4 with the ESP32-P4 toolchain, CMake, Ninja and Python on PATH. Run
the commands from the repository root in an ESP-IDF shell.

Get the pinned upstream sources:

```powershell
git clone https://github.com/FWGS/xash3d-fwgs.git ../xash3d
git -C ../xash3d checkout 11ed246c885d710ca1682370c66ee6594ac2d25a
git -C ../xash3d submodule update --init --recursive 3rdparty/library_suffix 3rdparty/mainui

git clone https://github.com/FWGS/hlsdk-portable.git ../hlsdk-portable
git -C ../hlsdk-portable checkout 89e83b92d561f5ceb11594c2f15e2e1519bc6c36
git -C ../hlsdk-portable submodule update --init

git clone https://github.com/lieff/minimp3.git ../minimp3
git -C ../minimp3 checkout 142823796ab8efa55e1bf11406028f3be77ecceb
```

Cross-build the game modules:

```powershell
git -C ../hlsdk-portable apply (Resolve-Path hlsdk/hlsdk-esp32.patch)
git -C ../hlsdk-portable/freevgui apply (Resolve-Path hlsdk/freevgui-esp32.patch)
cmake -S ../hlsdk-portable -B build-hlsdk -G Ninja "-DCMAKE_TOOLCHAIN_FILE=$(Resolve-Path half-life/esp32p4-toolchain.cmake)" -DCMAKE_BUILD_TYPE=MinSizeRel -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DLAKESHARK_ENTITY_HISTORY=32
cmake --build build-hlsdk --target client server
python half-life/link_hlsdk.py ../hlsdk-portable build-hlsdk build-hlsdk-modules
```

Build the app:

```powershell
$root = (Get-Location).Path
Push-Location half-life/app
idf.py -B "$root/build-app" "-D SDKCONFIG=$root/build-app/sdkconfig" "-D LAKESHARK_XASH=$root/../xash3d" "-D LAKESHARK_HL_MODULES=$root/build-hlsdk-modules" "-D LAKESHARK_MINIMP3_DIR=$root/../minimp3" -D LAKESHARK_ENTITY_HISTORY=32 -D LAKESHARK_XASH_PACK_BSP=ON build
Pop-Location
```

`LAKESHARK_ENTITY_HISTORY` changes the client ABI. Use the same value for the modules and the app.

## Install

Flash the bootloader, partition table and app. The app goes in the factory slot at `0x10000`.

```powershell
idf.py -B build-app -p <PORT> flash
```

Prepare the microSD card:

1. Copy the `valve` folder from your Half-Life installation to the root of the card.
2. Insert the card and power the board.

Saves and configuration go to `lakeshark-half-life/valve` on the card. To load the server
module from the card instead of the firmware, build with `-D LAKESHARK_XASH_EMBED_SERVER=OFF`
and copy `build-hlsdk-modules/hl.so` to `valve/dlls/lakeshark-hl-p4-v3.so`.

## Controls

One stick:

- Stick: move. Hold Alt to look instead.
- A jump, B use, X fire, Y reload, stick click crouch.
- Start pauses. Hold Start for the system panel.

Two sticks:

- Left pod: move, D-pad, Start, LT. Right pod: look, A, B, X, Y, RT, RB.
- A jump, B crouch, X reload, Y use.
- RT fire, LT secondary fire, RB next weapon, right stick click last weapon, left stick click crouch.
- D-pad up flashlight, down walk, left and right change weapon.

Both layouts:

- Drag one finger on the screen to look around.
- In menus, A selects and B goes back.
- Pause, then Controls, sets touch look, stick pods (flat or enclosure) and pod sides. A layout change is a 10 second trial: press A to keep it.
- To reset the controls, hold both stick clicks for 3 seconds. With one stick, hold the stick click and Start.

## Options

Pass these with `-D` when you configure the app.

| Option | Default | Effect |
|---|---|---|
| `LAKESHARK_XASH_RESOLUTION` | `200x120` | Render size: `200x120`, `320x192` or `400x240` |
| `LAKESHARK_XASH_EMBED_SERVER` | `ON` | Embed `hl.so` in the firmware |
| `LAKESHARK_XASH_AUDIO` | `ON` | ES8311 playback |
| `LAKESHARK_XASH_PACK_BSP` | `OFF` | Stream map lumps to lower peak memory use |
| `LAKESHARK_XASH_DIAGNOSTICS` | `OFF` | UART frame capture and test commands for the tools in `tools/` |
| `LAKESHARK_XASH_RENDER_IRAM` | `OFF` | Run selected raster routines from internal RAM |

Keep a separate `SDKCONFIG` for each build folder. ESP-IDF only applies new defaults when it
creates a configuration.

## Test tools

The scripts in `tools/` drive a diagnostics build over UART:

- `verify_half_life.py`: launch, level transitions, frame capture and exit.
- `benchmark_half_life.py`: timed scenes from the campaign, with CSV output.
- `verify_half_life_campaign.py`: loads every map and records load time and frame rate.
- `verify_half_life_deathmatch.py`: checks that the practice bot joins, moves and renders.
- `verify_half_life_lighting.py`: compares the generated lighting routines on the host.

## Known limits

- Some late maps run close to the PSRAM limit. A map can fail to load after a long session; restart the app to recover.
- Level loads take about 10 seconds.
- No multiplayer over a network.
- Built firmware contains code under the Half-Life SDK license. Do not distribute builds commercially.

## Credits

- [Xash3D FWGS](https://github.com/FWGS/xash3d-fwgs) and its MainUI menu by the FWGS team.
- [hlsdk-portable](https://github.com/FWGS/hlsdk-portable) and FreeVGUI.
- [minimp3](https://github.com/lieff/minimp3) by lieff.
- Espressif's [ELF loader](https://components.espressif.com/components/espressif/elf_loader).
- [e3d](https://github.com/giltal/ESP32_P4_3D_Engine) by giltal, used for the splash and diagnostics renderer.
- The ST7701 register table from the Waveshare 4.3-inch BSP.
- DejaVu Sans Mono for the on-screen fonts.

Half-Life is a trademark of Valve Corporation. This project is not affiliated with or endorsed by Valve.

## License

The code in this repository is GPL-3.0, the same as Xash3D FWGS. See [LICENSE](LICENSE).

Some parts use other licenses. See [THIRD_PARTY.md](THIRD_PARTY.md).
