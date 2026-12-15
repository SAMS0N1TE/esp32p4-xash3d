"""Local installer for the T-Display-P4 LakeShark game slot. Python 3.11+."""
import hashlib
import os
from pathlib import Path
import queue
import re
import struct
import sys
import tempfile
import threading
import zlib

from stage_tdisplay import prepare_card

# The first supported launcher build and the two tested rollback bootloaders.
# Add fingerprints only after testing boot, launch and rollback on hardware.
BOOT = {
    "1c3b67c639d2010b037bfd5ad37dbf7a61ae54b80068766bdeb4055d79c0c8d6",
    "45d9e1442a658ea0527cc5c6fce9f19cb37869becf730c1d2f1585ae11fa5092",
}
TABLE = "c91b25cc183c4723d4589f5853db81ebe808f7579dee4f1ca49c1200192e0d57"
HOME = "55ac5d58acb08f26a56ae6d71839124743a1486d89b3a8e212e0d0b124bba05d"
HOME_SIZE = 4658272
SLOT, SIZE = 0x490000, 0x480000
PROJECT = b"lakeshark_hl_tdp4"


def steam_game():
    import winreg
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r"Software\Valve\Steam") as key:
            steam = Path(winreg.QueryValueEx(key, "SteamPath")[0])
    except OSError:
        return ""
    libraries = [steam]
    try:
        config = (steam / "steamapps/libraryfolders.vdf").read_text(encoding="utf-8")
        libraries.extend(Path(p.replace("\\\\", "\\")) for p in re.findall(r'"path"\s+"([^"]+)"', config))
    except OSError:
        pass
    for folder in libraries:
        valve = folder / "steamapps/common/Half-Life/valve"
        if (valve / "maps/c0a0.bsp").is_file():
            return str(valve)
    return ""


def ports():
    from serial.tools.list_ports import comports
    return {p.device: p.serial_number for p in comports()
            if (p.vid, p.pid) == (0x1A86, 0x55D3) and p.serial_number}


def sha(data):
    return hashlib.sha256(data).hexdigest()


def game_image():
    path = Path(__file__).resolve().with_name("lakeshark_hl_tdp4.bin")
    if not getattr(sys, "frozen", False):
        path = path.parents[1] / "build-td-release" / path.name
    data = path.read_bytes()
    if not (256 < len(data) <= SIZE and data[0] == 0xe9 and data[12:14] == b"\x12\x00"
            and data[80:112].rstrip(b"\0") == PROJECT and data[23] == 1
            and hashlib.sha256(data[:-32]).digest() == data[-32:]):
        raise ValueError("Invalid T-Display game image. Reinstall the package.")
    return data


def check_home(header, ota, home):
    if len(ota) != 8192:
        raise ValueError("Incomplete OTA state.")
    if sha(header[:0x6000]) not in BOOT or sha(header[0x6000:]) != TABLE:
        raise ValueError("Unsupported bootloader or partition layout. Use the tested LakeShark AMOLED build.")
    if sha(home) != HOME:
        raise ValueError("This board needs the supported LakeShark Half-Life launcher build.")
    seq, state, crc = struct.unpack_from("<I20xII", ota)
    second = ota[4096:4128]
    if (seq in (0, 0xffffffff) or seq % 2 != 1 or state != 2
            or crc != zlib.crc32(ota[:4], 0xffffffff)
            or (second != b"\xff"*32 and struct.unpack_from("<I", second, 24)[0] not in (3, 4))):
        raise ValueError("LakeShark must be running from confirmed ota_0. Exit the game or finish the update first.")


def install(port, serial, progress, check_only=False):
    import esptool
    image = game_image()
    if not serial or ports().get(port) != serial:
        raise ValueError("Board changed. Refresh the USB list.")
    progress("Connecting to " + port)
    with esptool.detect_chip(port) as rom:
        esp = rom
        try:
            if (rom.CHIP_NAME != "ESP32-P4" or rom.get_major_chip_version() != 1 or
                    rom.get_flash_encryption_enabled() or rom.get_secure_boot_enabled()):
                raise ValueError("Requires an unencrypted T-Display-P4 AMOLED revision 1.x.")
            esp = esptool.run_stub(rom)
            esp.change_baud(2000000)
            esptool.attach_flash(esp)
            if esptool.detect_flash_size(esp) != "16MB":
                raise ValueError("Unexpected flash capacity.")
            progress("Checking bootloader, partition table and LakeShark launcher")
            header = esp.read_flash(0x2000, 0x7000)
            ota = esp.read_flash(0xd20000, 0x2000)
            def read_region(offset, size, label):
                def report(done, total, address):
                    progress(f"{label}   {100 * done // total}%")
                return esp.read_flash(offset, size, progress_fn=report)

            home = read_region(0x10000, HOME_SIZE, "Checking LakeShark")
            check_home(header, ota, home)
            if check_only:
                return "Compatible board and launcher."
            progress("Backing up the previous game slot on this PC")
            old = read_region(SLOT, SIZE, "Backing up game slot")
            if len(old) != SIZE or esp.flash_md5sum(SLOT, SIZE) != hashlib.md5(old).hexdigest():
                raise IOError("Could not verify the existing slot.")
            # Do not silently overwrite another app or a user's recovery image.
            if old != b"\xff" * SIZE and old[80:112].rstrip(b"\0") != PROJECT:
                raise ValueError("Another image occupies the game slot. No changes made.")
            folder = Path(os.environ["LOCALAPPDATA"]) / "LakeShark" / "Backups"
            folder.mkdir(parents=True, exist_ok=True)
            with tempfile.NamedTemporaryFile(dir=folder, prefix=port+"-ota1-", suffix=".bin", delete=False) as f:
                f.write(old)
                f.flush()
                os.fsync(f.fileno())
            if Path(f.name).read_bytes() != old:
                raise IOError("Could not verify the local backup.")
            if old[:len(image)] != image:
                progress("Writing the game slot. Keep USB connected.")
                esptool.write_flash(esp, [(SLOT, image)], no_progress=True)
                progress("Verifying the installed game")
                if read_region(SLOT, len(image), "Verifying game") != image:
                    raise IOError("Game verification failed. Retry before launching the game.")
            return "Verified. Open Half-Life in LakeShark and choose Play."
        finally:
            esptool.reset_chip(esp)


def gui():
    import tkinter as tk
    from tkinter import filedialog, messagebox, ttk
    root = tk.Tk()
    root.title("Half-Life   /   T-Display-P4 Setup")
    base, fg, amber = "#20211e", "#f6f5ec", "#ffae47"
    root.configure(bg=base, padx=30, pady=22)
    root.columnconfigure(0, weight=1, minsize=430)
    root.resizable(True, False)
    root.minsize(620, 1)
    root.option_add("*Font", "{Segoe UI} 10")
    status = tk.StringVar(value="Start with your Steam copy, or skip to USB if the card is ready.")
    game = tk.StringVar(value=steam_game())
    card = tk.StringVar()
    board = tk.StringVar()
    messages = queue.Queue()
    busy = False
    buttons = []

    def label(text, row, heading=False):
        tk.Label(root, text=text, fg=amber if heading else fg, bg=base,
                 font=("Segoe UI Semibold", 13) if heading else ("Segoe UI", 10),
                 anchor="w").grid(row=row, column=0, columnspan=2, sticky="ew", pady=(12 if heading else 2, 4))

    def button(text, row, command, column=1, primary=False):
        b = tk.Button(root, text=text, command=command, fg=base if primary else fg,
                      bg=amber if primary else "#444640", relief="flat", padx=12, pady=4)
        b.grid(row=row, column=column, columnspan=2-column, sticky="ew", padx=(10 if column else 0, 0), pady=5)
        buttons.append(b)

    def choose(var, title):
        path = filedialog.askdirectory(title=title, mustexist=True)
        if path:
            var.set(path)

    def start(job):
        nonlocal busy
        if busy:
            return
        busy = True
        for b in buttons:
            b.configure(state="disabled")
        bar.start(12)

        def work():
            try:
                messages.put(("ok", job()))
            except Exception as e:
                messages.put(("error", str(e)))
        threading.Thread(target=work).start()

    def poll():
        nonlocal busy
        while not messages.empty():
            kind, text = messages.get_nowait()
            if kind == "progress":
                status.set(text)
                continue
            bar.stop()
            busy = False
            for b in buttons:
                b.configure(state="normal")
            if kind == "error":
                status.set("Installation stopped.")
                messagebox.showerror("Setup stopped", text)
            else:
                status.set(text)
        root.after(100, poll)

    def progress(text):
        messages.put(("progress", text))

    def copy_files():
        if not game.get() or not card.get():
            return messagebox.showinfo("Choose folders", "Choose Half-Life and the root of your microSD card.")
        src, dst = Path(game.get()), Path(card.get())
        if (src / "valve/valve.rc").is_file():
            src = src / "valve"
        if dst != Path(dst.anchor) or dst.drive.upper() == os.environ.get("SystemDrive", "C:").upper():
            return messagebox.showerror("Select the card", "Choose the top level of the microSD drive.")
        if not messagebox.askokcancel("Prepare microSD", f"Copy missing game files to {dst}valve?\nExisting files and saves will be kept."):
            return

        def copy():
            progress("Scanning the Steam installation")
            total, added = prepare_card(src, dst, progress)
            return f"{total:,} files verified, {added:,} added. Eject the card and put it in the powered-off board."
        start(copy)

    def refresh():
        listing = [f"{p}   /   {s}" for p, s in ports().items()]
        box.configure(values=listing)
        board.set(listing[0] if len(listing) == 1 else "")

    def flash():
        if not board.get():
            return messagebox.showinfo("Select the board", "Connect the P4 USB port, refresh and select your board.")
        port, _, serial = board.get().split()
        if messagebox.askokcancel("Install game", f"Install on {port} ({serial})?\n\n"
                "Start from LakeShark Home with no update in progress. This resets the board, "
                "backs up the game slot on this PC, and replaces only that slot. Keep USB connected."):
            start(lambda: install(port, serial, progress))

    tk.Label(root, text="H A L F - L I F E", font=("Segoe UI Semibold", 23), bg=base, fg=fg).grid(row=0, sticky="w")
    label("T-Display-P4 AMOLED   /   Requires the supported LakeShark Half-Life launcher", 1)
    label("1    Prepare your microSD", 2, True)
    label("Steam game folder", 3)
    label("microSD drive", 5)
    for row, var, title in [(4, game, "Select Half-Life or valve"), (6, card, "Select the microSD drive")]:
        ttk.Entry(root, textvariable=var, width=54).grid(row=row, column=0, sticky="ew")
        button("Browse", row, lambda v=var, t=title: choose(v,t))
    button("Copy and verify game files", 7, copy_files, 0, True)
    label("2    Install over USB", 8, True)
    label("Insert the card, connect the P4 USB port and wait for LakeShark Home.", 9)
    box = ttk.Combobox(root, textvariable=board, state="readonly")
    box.grid(row=10, column=0, sticky="ew")
    button("Refresh", 10, refresh)
    button("Install game on selected board", 11, flash, 0, True)
    bar = ttk.Progressbar(root, mode="indeterminate")
    bar.grid(row=12, columnspan=2, sticky="ew", pady=(12, 6))
    tk.Label(root, textvariable=status, fg=fg, bg=base, anchor="w", justify="left",
             wraplength=550, height=2).grid(row=13, columnspan=2, sticky="ew")
    root.protocol("WM_DELETE_WINDOW", lambda: None if busy else root.destroy())
    refresh()
    poll()
    root.mainloop()


if __name__ == "__main__":
    if sys.stdout is None:
        sys.stdout = open(os.devnull, "w")
    if sys.stderr is None:
        sys.stderr = sys.stdout
    if len(sys.argv) == 1:
        gui()
    elif len(sys.argv) == 4 and sys.argv[1] in ("--check-board", "--install-game"):
        try:
            print(install(sys.argv[2], sys.argv[3], print, sys.argv[1] == "--check-board"))
        except Exception as exc:
            print(exc, file=sys.stderr)
            sys.exit(1)
    else:
        sys.exit(2)
