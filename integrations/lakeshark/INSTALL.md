# Half-Life on the T-Display-P4 AMOLED

<p>
  <img src="../../assets/tdisplay/title-v1.png" width="308" alt="Title screen with Continue selected">
  <img src="../../assets/tdisplay/tram-v1.png" width="308" alt="The opening tram ride into Black Mesa">
</p>

The game runs on the P4. The PC copies your Half-Life files to the card and installs the engine over USB. You can unplug it once setup finishes.

**Check your board first.** This build is for the 16 MiB T-Display-P4 AMOLED with a revision 1.x P4. Setup only accepts the [LakeShark launcher and bootloader builds it recognizes](../../tools/install_tdisplay.py). It can't set up a stock board. If you're building your own launcher, see the [build notes](README.md) first.

You'll need Half-Life installed through Steam, a card reader, a USB data cable and about 1 GiB free on a card LakeShark can read. Fit the LilyGO keyboard if you want to move around. Touch handles the menus and camera.

## 1. Copy the game

Open **LakeShark-Half-Life-Setup.exe**. If you cloned this repo, [build the game and setup app](README.md#build-the-game) first. The executable goes in `dist`.

Put the microSD in your PC. Setup looks for Half-Life in your Steam libraries. If the first box is empty, browse to `steamapps\common\Half-Life\valve`.

![Windows setup with an example Steam library on D and a card on F](../../assets/tdisplay/setup-v1.png)

Choose the card drive itself in the second box. In the example above, that's `F:\`. Click **Copy and verify game files**. When it finishes, you should be able to find `F:\valve\maps\c0a0.bsp`. That's the first tram map.

Already have the files on the card? You can run this step again. Setup checks what's there, adds missing files and stops if a file differs. It leaves your saves alone.

## 2. Install the engine

1. Eject the card and put it in the powered-off display.
2. Plug in the P4 USB port. Wait for LakeShark Home and close any serial monitor.
3. Click **Refresh**, select your board and click **Install game on selected board**. Check the port and serial number before confirming.
4. Keep USB connected until verification finishes and the board restarts.

Setup backs up the second app slot under `%LOCALAPPDATA%\LakeShark\Backups`. It writes only that slot and refuses to replace a different app. A LakeShark update can reuse the slot, so check compatibility again after an update.

## 3. Take the tram

Open **User > Games > Half-Life** and tap **Play**. On some layouts the tile is under **System > Advanced**. The first launch takes a few extra seconds while the P4 reads the menu artwork from your card.

Pick **New Game** for the tram or **Hazard Course** for training. Drag a finger across the screen to look around. Use **WASD** to move, **Space** to jump and **E** to use things.

![Pause menu on the T-Display](../../assets/tdisplay/pause-v1.png)

Touch with two fingers to pause, then lift both before picking an item. **Esc** works too. **Save Game** reuses the quick-save slot. Choose **LakeShark** to quit. Next time, **Continue** loads the newest save.

## 4. Tune the picture

Open **Options** from the title or pause menu. Tap the arrows or use the arrow keys. **Back** saves your changes to the card.

<img src="../../assets/tdisplay/video-v1.png" width="720" alt="Video menu preview with Quality selected, sharp world textures, dithering and dynamic lights enabled">

Start with **Balanced**. Try **Quality** if the walls and signs look soft. It keeps sharper textures in view farther down the track and turns on dithering. **Fast** uses lower detail and switches off dynamic lights.

On the opening stretch all three presets ran around 27 FPS. Once the tram got moving they ran at 35 to 36 FPS. Turn on **FPS counter** to check the part of the game you're playing.

If the tunnels are too dark, set **Shadows** to **Lifted**. You can change that without switching presets. **Brightness** in the pause menu adjusts the panel itself.
