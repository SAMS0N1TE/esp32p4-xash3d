<p align="center">
  <img src="assets/handheld-hero.jpg" alt="ESP32-P4 handheld with two TK21 sticks" width="900">
</p>

<h3 align="center">Half-Life on a microcontroller</h3>

<p align="center">
  Xash3D FWGS and the Half-Life game code, running natively on an ESP32-P4.<br>
</p>

<p align="center">
  <strong><a href="integrations/lakeshark/INSTALL.md">T-Display walkthrough</a></strong>
  &nbsp;·&nbsp;
  <strong><a href="#build">Build</a></strong>
  &nbsp;·&nbsp;
  <strong><a href="#play">Play</a></strong>
  &nbsp;·&nbsp;
  <strong><a href="#tuning">Tuning</a></strong>
  &nbsp;·&nbsp;
  <strong><a href="THIRD_PARTY.md">Licenses</a></strong>
</p>

---

## T-Display-P4 AMOLED

<p>
  <img src="assets/tdisplay/title-v1.png" width="308" alt="Half-Life title menu on the T-Display-P4">
  <img src="assets/tdisplay/pause-v1.png" width="308" alt="Touch pause menu with Options and Save Game">
</p>

Launch Half-Life from LakeShark. Drag to look, tap with two fingers to pause and use the LilyGO keyboard to move. Pick Fast, Balanced or Quality in **Options**.

**[Install from your Steam copy](integrations/lakeshark/INSTALL.md)** · [Build for the T-Display](integrations/lakeshark/README.md)

Requires a supported LakeShark launcher and rollback bootloader. The Waveshare flashing commands below will overwrite LakeShark.

---

<h2 align="center">What runs</h2>

<table align="center">
  <tr><td><strong>Campaign</strong></td><td>New Game, Load, Save and every level transition, from the stock FWGS menu</td></tr>
  <tr><td><strong>Deathmatch</strong></td><td>Practice match on <code>frenzy</code> against a bot</td></tr>
  <tr><td><strong>Renderer</strong></td><td>Software, 200 x 120 up to 400 x 240, scaled to the panel by the P4's PPA</td></tr>
  <tr><td><strong>Sound</strong></td><td>22 kHz effects and the MP3 soundtrack through the ES8311</td></tr>
  <tr><td><strong>Game code</strong></td><td>hlsdk-portable cross-built to RV32, loaded as ELF modules on the chip</td></tr>
  <tr><td><strong>Controls</strong></td><td>One or two TK21 sticks, touch look, a pause menu that saves everything</td></tr>
</table>

<h2 align="center">Hardware</h2>

<table align="center">
  <thead><tr><th>Part</th><th>Notes</th></tr></thead>
  <tbody>
    <tr><td><strong>Waveshare ESP32-P4-WIFI6-Touch-LCD-4.3</strong></td><td>480 x 800 ST7701 panel, GT911 touch, ES8311 speaker</td></tr>
    <tr><td><strong>Lonely Binary TK21</strong></td><td>Left stick on GPIO 21 / 22 / 49 / 5, optional right on 50 / 51 / 52 / 3</td></tr>
    <tr><td><strong>microSD</strong></td><td>FAT32 or exFAT, with your <code>valve</code> folder at the root</td></tr>
  </tbody>
</table>

<p align="center"><em>No game data lives here or gets downloaded. Bring your own copy of Half-Life.</em></p>

---

## Build

ESP-IDF 5.5.4. The engine, game code and MP3 decoder come from upstream at pinned commits. This repo carries the port and the patches.

```powershell
git clone https://github.com/FWGS/xash3d-fwgs ../xash3d
git -C ../xash3d checkout 11ed246c885d710ca1682370c66ee6594ac2d25a
git -C ../xash3d submodule update --init --recursive 3rdparty/library_suffix 3rdparty/mainui

git clone https://github.com/FWGS/hlsdk-portable ../hlsdk-portable
git -C ../hlsdk-portable checkout 89e83b92d561f5ceb11594c2f15e2e1519bc6c36
git -C ../hlsdk-portable submodule update --init

git clone https://github.com/lieff/minimp3 ../minimp3
git -C ../minimp3 checkout 142823796ab8efa55e1bf11406028f3be77ecceb
```

Game modules, cross-built for the P4:

```powershell
git -C ../hlsdk-portable apply (Resolve-Path hlsdk/hlsdk-esp32.patch)
git -C ../hlsdk-portable/freevgui apply (Resolve-Path hlsdk/freevgui-esp32.patch)
cmake -S ../hlsdk-portable -B build-hlsdk -G Ninja "-DCMAKE_TOOLCHAIN_FILE=$(Resolve-Path half-life/esp32p4-toolchain.cmake)" -DCMAKE_BUILD_TYPE=MinSizeRel -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DLAKESHARK_ENTITY_HISTORY=32
cmake --build build-hlsdk --target client server
python half-life/link_hlsdk.py ../hlsdk-portable build-hlsdk build-hlsdk-modules
```

**T-Display-P4 owners, stop here.** Continue with the [T-Display build](integrations/lakeshark/README.md#build-the-game).

Waveshare 4.3-inch firmware and flash:

```powershell
$r = (Get-Location).Path
idf.py -C half-life/app -B "$r/build-app" "-DSDKCONFIG=$r/build-app/sdkconfig" "-DLAKESHARK_XASH=$r/../xash3d" "-DLAKESHARK_HL_MODULES=$r/build-hlsdk-modules" "-DLAKESHARK_MINIMP3_DIR=$r/../minimp3" -DLAKESHARK_ENTITY_HISTORY=32 -DLAKESHARK_XASH_PACK_BSP=ON build
idf.py -C half-life/app -B "$r/build-app" -p PORT flash
```

It lands in the factory slot and boots straight into the menu. Saves go to `lakeshark-half-life/valve` on the card.

## WiFi6-DB headless benchmark

Waveshare ESP32-P4-WIFI6-DB, P4 rev 3.1 or later in the 3.x series. Runs at 400 MHz with no display, input devices or audio. Code and constants use about 4 MiB of PSRAM.

**Flashing this standalone image replaces the installed firmware.** Build in a separate directory with the game modules above.

```powershell
$r = (Get-Location).Path
idf.py -C half-life/app -B "$r/build-db" "-DSDKCONFIG=$r/build-db/sdkconfig" "-DLAKESHARK_XASH=$r/../xash3d" "-DLAKESHARK_HL_MODULES=$r/build-hlsdk-modules" -DLAKESHARK_ENTITY_HISTORY=32 -DLAKESHARK_XASH_PACK_BSP=ON -DLAKESHARK_XASH_DB_HEADLESS=ON build
```

- PSRAM defaults to 200 MHz. For 250 MHz on rev 3.2, add `-DLAKESHARK_XASH_DB_PSRAM_250M=ON` on a fresh build with a new sdkconfig.
- The opening tram at 200x120 ran at 38.3 FPS at 200 MHz PSRAM and 39.7 FPS at 250 MHz (rev 3.2, median of three 120-frame runs).
- Test saves use `lakeshark-half-life-db-bench` on the card.

With the benchmark installed, use pyserial and replace `PORT` with the serial port.

```powershell
python tools/benchmark_half_life.py PORT build-db/results --section headless --frames 120 --repeats 3 --lab
python tools/verify_half_life_frames.py PORT build-db/frames
```

Use `--memory color` or `--memory depth` to test one buffer in internal RAM. For RGB565 comparisons, run the frame check again with a new output directory and `--reference build-db/frames/SHA256SUMS`.

## Play

For the T-Display, see [keyboard and touch controls](integrations/lakeshark/INSTALL.md#3-take-the-tram). The Waveshare handheld uses the TK21 layout below.

<table>
  <thead><tr><th></th><th>One stick</th><th>Two sticks</th></tr></thead>
  <tbody>
    <tr><td><strong>Move / look</strong></td><td>Stick moves, hold Alt to look</td><td>Left moves, right looks</td></tr>
    <tr><td><strong>A</strong></td><td>Jump</td><td>Jump</td></tr>
    <tr><td><strong>B</strong></td><td>Use</td><td>Crouch</td></tr>
    <tr><td><strong>X</strong></td><td>Fire</td><td>Reload</td></tr>
    <tr><td><strong>Y</strong></td><td>Reload</td><td>Use</td></tr>
    <tr><td><strong>RT / LT</strong></td><td></td><td>Fire / alt fire</td></tr>
    <tr><td><strong>RB, D-pad</strong></td><td></td><td>Weapons, flashlight, walk</td></tr>
    <tr><td><strong>Stick click</strong></td><td>Crouch</td><td>Crouch / last weapon</td></tr>
    <tr><td><strong>Start</strong></td><td>Pause, hold for system</td><td>Pause, hold for system</td></tr>
  </tbody>
</table>

- One finger on the glass looks around.
- **Pause, Controls** swaps pods and sides. A new layout runs on a 10 second trial; press A to keep it.
- Stuck with a bad layout? Hold both stick clicks (or stick click and Start) for 3 seconds.

## Tuning

| Option | Default | |
|---|---|---|
| `LAKESHARK_XASH_RESOLUTION` | `200x120` | `320x192` and `400x240` trade speed for detail |
| `LAKESHARK_XASH_PACK_BSP` | `OFF` | Streams map lumps, lower peak memory on big maps |
| `LAKESHARK_XASH_RENDER_IRAM` | `OFF` | Hot raster loops in internal RAM |
| `LAKESHARK_XASH_EMBED_SERVER` | `ON` | `OFF` loads the server from `valve/dlls/lakeshark-hl-p4-v3.so` |
| `LAKESHARK_XASH_AUDIO` | `ON` | ES8311 playback |
| `LAKESHARK_XASH_DIAGNOSTICS` | `OFF` | UART capture and test hooks for `tools/` |

`LAKESHARK_ENTITY_HISTORY` is part of the client ABI. Build the modules and the firmware with the same value.

`tools/` holds the bench scripts: launch and transition checks, a full campaign walk, a deathmatch check and a timed benchmark with CSV output.

## Limits

- The late maps sit close to the 32 MB PSRAM ceiling. A long session can fail a load; restart to recover.
- Level loads take around 10 seconds.
- No network multiplayer.

---

<p align="center">
  Built on <a href="https://github.com/FWGS/xash3d-fwgs">Xash3D FWGS</a>, <a href="https://github.com/FWGS/hlsdk-portable">hlsdk-portable</a>, <a href="https://github.com/lieff/minimp3">minimp3</a>, Espressif's ELF loader and <a href="https://github.com/giltal/ESP32_P4_3D_Engine">e3d</a>.<br>
  GPL-3.0, with the HLSDK parts under the Half-Life 1 SDK License. See <a href="THIRD_PARTY.md">THIRD_PARTY.md</a>.<br>
  Firmware built from this repo may only be shared free of charge.<br>
  <sub>The screen in the render is a frame captured from the port. Half-Life and its imagery belong to Valve Corporation. Not affiliated with or endorsed by Valve.</sub>
</p>
