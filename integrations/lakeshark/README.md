# Build for the T-Display-P4 AMOLED

[Install and play](INSTALL.md) · [Game slot layout](../../half-life/app/partitions.tdisplay.csv)

The game needs more free PSRAM than a LakeShark app can use while the shell is running. The Half-Life tile restarts the P4 into the second app slot. Quitting resets it back to LakeShark.

| Hardware | Required |
| --- | --- |
| Display | [T-Display-P4 AMOLED](https://github.com/Xinyuan-LilyGO/T-Display-P4), RM69A10 panel and GT9895 touch |
| P4 | Revision 1.x, 16 MiB flash, 32 MiB PSRAM |
| LakeShark | Confirmed `ota_0` at `0x10000`, rollback enabled |
| Game | `ota_1` at `0x490000`, size `0x480000` |

**Back up flash first. Never run a full project flash on an existing LakeShark install.** It replaces the bootloader and OTA data. Finish any pending firmware update before installing the game.

## Build the game

Follow the [main build instructions](../../README.md#build) through `link_hlsdk.py`. Use ESP-IDF 5.5.4 and 32 history entries. From the repo root, build the game in a separate directory.

```powershell
$root = (Get-Location).Path
python "$env:IDF_PATH/tools/idf.py" -C half-life/app -B "$root/build-td-release" `
  "-DSDKCONFIG=$root/build-td-release/sdkconfig" `
  "-DLAKESHARK_XASH=$root/../xash3d" `
  "-DLAKESHARK_HL_MODULES=$root/build-hlsdk-modules" `
  "-DLAKESHARK_MINIMP3_DIR=$root/../minimp3" `
  -DLAKESHARK_ENTITY_HISTORY=32 -DLAKESHARK_XASH_PACK_BSP=ON `
  -DLAKESHARK_XASH_TDISPLAY=ON -DLAKESHARK_XASH_DIAGNOSTICS=OFF build
```

The client and server modules are part of `build-td-release/lakeshark_hl_tdp4.bin`.

## LakeShark launcher

[tdisplay.patch](tdisplay.patch) adds the Half-Life tile to LakeShark. The patch applies to [this LakeShark source tree](https://github.com/SAMS0N1TE/LakeShark/tree/392519544685cd2c52f7be7a1b2fbe320b0e0c05). From a clean LakeShark checkout, run `git apply --check path/to/tdisplay.patch` before applying it. Rebuild LakeShark for the AMOLED with rollback enabled.

The tile appears when the panel, partitions and game image match. Play checks the SD files and asks ESP-IDF to verify the image. The game leaves the trial pending so [rollback](https://docs.espressif.com/projects/esp-idf/en/v5.5.4/esp32p4/api-reference/system/ota.html) returns to the confirmed launcher on reset.

**A local launcher build has a different fingerprint.** Windows setup accepts only the builds listed in [install_tdisplay.py](../../tools/install_tdisplay.py). Verify the slot layout, launch and rollback on hardware before adding a new build to that list.

## Build the Windows setup app

After the release build above, run these commands from the repository root in
a Windows Python 3.11 environment with Tk.

```powershell
python -m pip install esptool==5.7.0 pyinstaller==6.22.3
python tools/test_install_tdisplay.py
python -m PyInstaller --onefile --windowed --name LakeShark-Half-Life-Setup `
  --collect-data esptool --copy-metadata esptool `
  --add-data "build-td-release/lakeshark_hl_tdp4.bin;." tools/install_tdisplay.py
```

Run `dist/LakeShark-Half-Life-Setup.exe` or use `python tools/install_tdisplay.py` directly. To check a board without installing, run `python tools/install_tdisplay.py --check-board COMx SERIAL` from an idle LakeShark Home. This resets the board and reads flash.

The executable contains the engine and game modules. Bring your own Steam files. Include the [SDK license](../../hlsdk/LICENSE) and follow the [distribution notes](../../THIRD_PARTY.md) when sharing a build.

## Prepare a fresh card from the command line

Use Python 3.11 or newer. No game assets are included. First inspect the plan:

```powershell
python tools/stage_tdisplay.py "path/to/Half-Life/valve"
```

Adding `--copy-to "path/to/staging-root"` creates a fresh `valve` directory
under an existing root. It verifies each file, skips PC binaries, personal
configuration and saved games, and refuses existing game trees. It never
formats the card. Use a clean staging directory if a copy is interrupted.
Put the valve directory at the root of the card. The game stores video settings
and cached title artwork in /lakeshark-half-life and saves in its valve/save
subfolder. A quick save replaces the previous quick save.

## Keyboard and diagnostics

The LilyGO keyboard uses a TCA8418 on GPIO 46 and 45 with interrupt on 48. Keep the expansion header clear of conflicting devices.

| Keys | Action |
| --- | --- |
| WASD, arrows | Move, look |
| Space, C, Shift | Jump, crouch, walk |
| E, F, R | Use, flashlight, reload |
| Ctrl or J, Alt or K | Primary and alternate fire |
| Tab, Q | Cycle, previous weapon |
| Esc, arrows, Enter | Pause or back, navigate, select |

Run `python tools/test_tdisplay.py` with a C11 compiler on PATH. It tests touch, keyboard, text rendering, video presets and settings recovery. Run `python tools/test_install_tdisplay.py` for card and slot checks.

Serial test commands require a separate build with `LAKESHARK_XASH_DIAGNOSTICS=ON`. Send `T0 75 50` to begin a drag and `T0 -1 -1` to release. Send `@150` then `@22` for W down and up. End each command with a newline. Send `C` to sample the panel as 308 x 142 RGB565 pixels.
