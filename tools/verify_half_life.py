"""Exercise Half-Life over UART and leave the device at the LakeShark library."""

from argparse import ArgumentParser, ArgumentTypeError
from pathlib import Path
from re import IGNORECASE, compile, escape
import sys
from time import monotonic, sleep

from serial import Serial


LIBRARY = (r"game_menu: page=library row=(?P<library_row>\d+)"
           r"(?:.* half_life_row=(?P<half_life_row>-?\d+))?")
ACTIVE = (r"xash_input: state=4 menu=(?P<menu>[01]) mode=(?P<mode>\w+)"
          r" row=(?P<row>\d+) map=(?P<map>[A-Za-z0-9_-]+) origin=(?P<origin>[-\d.,]+)")
TITLE = r"xash_title: Main menu visible=1"
PROJECT = r"app_init: Project name:\s+lakeshark_half_life\b"
RETURNING = r"lakeshark_half_life: Returning to the LakeShark library"
BOOT = compile(r"\brst:0x[\da-f]+\b", IGNORECASE)
FAULT = compile(
    r"Guru Meditation|assert failed|abort\(\) was called|panic'ed|Host_Error:"
    r"|watchdog (?:got triggered|timeout)|\bWDT timeout|CPU has been reset by WDT"
    r"|\brst:[^\n]*\b(?:\w*WDT\w*|\w*PANIC\w*)\b"
    r"|Could not return to the LakeShark library",
    IGNORECASE,
)
MAP_KEYS = {"c1a0": "m", "c2a5f": "4", "c4a1f": "5", "c5a1": "6"}


class InstalledBoard:
    def __init__(self, port, log):
        self.port, self.log = port, log

    def command(self, keys):
        self.port.write(keys.encode("ascii"))

    def reset(self):
        self.port.dtr = False
        self.port.rts = True
        sleep(.12)
        self.port.rts = False

    def _keep_fault_dump(self, seconds=4.0):
        """Log the panic registers and backtrace that follow the fault line."""
        end = monotonic() + seconds
        while monotonic() < end:
            line = self.port.readline().decode("utf-8", errors="replace").rstrip()
            if line:
                self.log.write(line + "\n")
                print(line, flush=True)
                if BOOT.search(line):
                    break

    def expect(self, pattern, timeout=5, accept=None, poll_status=True, *,
               allow_restart=False, require_game=False, recovering=False):
        wanted = compile(pattern)
        deadline = monotonic() + timeout
        poll = 0.0
        while monotonic() < deadline:
            if poll_status and monotonic() >= poll:
                self.port.write(b"?")
                poll = monotonic() + 0.5
            line = self.port.readline().decode("utf-8", errors="replace").strip()
            if not line:
                continue
            self.log.write(line + "\n")
            if not recovering:
                if FAULT.search(line):
                    self._keep_fault_dump()
                    raise RuntimeError(f"Board fault while waiting for {pattern!r}: {line}")
                if not allow_restart and BOOT.search(line):
                    raise RuntimeError(f"Unexpected restart while waiting for {pattern!r}: {line}")
                if require_game and "game_menu: page=library " in line:
                    raise RuntimeError(f"Half-Life returned to the library while waiting for {pattern!r}")
            match = wanted.search(line)
            if match and (accept is None or accept(match)):
                print(line, flush=True)
                return match
        raise RuntimeError(f"Board did not report {pattern!r} in {timeout:g}s")


def capture(board, path, command=b"c", min_colors=16):
    port = board.port
    port.write(command)
    dimensions = board.expect(r"^RGB565 (400 240|320 192|200 120)", timeout=15, poll_status=False)
    width, height = map(int, dimensions[1].split())
    frame = bytearray()
    size = width * height * 2
    deadline = monotonic() + 25
    while len(frame) < size and monotonic() < deadline:
        frame.extend(port.read(min(4096, size - len(frame))))
    if len(frame) != size:
        raise RuntimeError(f"Read {len(frame)} of {size} screenshot bytes")
    colors = len({frame[i] | frame[i + 1] << 8 for i in range(0, len(frame), 2)})
    path.write_bytes(frame)
    if colors < min_colors:
        raise RuntimeError(f"Expected a rendered world, captured only {colors} colors")
    print(f"Captured {colors} colors to {path}", flush=True)


def status(board, menu, mode, map_name=None):
    board.port.write(b"?")
    level = rf" row=\d+ map={map_name} origin=([-\d.,]+)" if map_name else ""
    return board.expect(rf"xash_input: state=4 menu={menu} mode={mode}{level}", timeout=55)


def installed_status(board, map_name, *, menu=0, row=None, timeout=10):
    return board.expect(
        ACTIVE, timeout=timeout, require_game=True,
        accept=lambda m: (m["map"] == map_name and int(m["menu"]) == menu
                          and (row is None or int(m["row"]) == row)),
    )


def wait_rendered_map(board, map_name, timeout):
    board.expect(rf"xash_video:\s+{escape(map_name)}\s+(\d+(?:\.\d+)?) fps\b",
                 timeout=timeout, poll_status=False, require_game=True,
                 accept=lambda m: float(m[1]) > 0.0)
    installed_status(board, map_name)


def launch_from_library(board, startup_timeout, boot_map=None):
    library = board.expect(LIBRARY, timeout=6)
    campaign_row = library["half_life_row"]
    if campaign_row is None:
        # Older library builds put Half-Life last, after Settings.
        board.command("S" * 8)
        board.expect(LIBRARY, timeout=6, accept=lambda m: int(m["library_row"]) in (4, 6))
    elif campaign_row == "-1":
        raise RuntimeError("The library could not find the Half-Life app in its slot")
    elif library["library_row"] != campaign_row:
        delta = int(campaign_row) - int(library["library_row"])
        board.command(("S" if delta > 0 else "W") * abs(delta))
        board.expect(LIBRARY, timeout=6, accept=lambda m: m["library_row"] == campaign_row)
    board.command("6")  # A on the LakeShark library.
    board.expect(PROJECT, timeout=12, allow_restart=True, poll_status=False)
    # Leave UART clear of status requests until the startup command arrives.
    board.expect(r"lakeshark_half_life: Audio test ready", timeout=12, poll_status=False)
    board.port.write(b"Q")  # Session mute before the first sound plays.
    if boot_map:
        board.port.write(f"M{boot_map}\n".encode("ascii"))
        name = rf"{escape(boot_map)}(?![A-Za-z0-9_-])"
        board.expect(rf"Starting diagnostic map {name}", timeout=5, poll_status=False)
        board.expect(rf"Spawn Server: {name}", timeout=startup_timeout,
                     poll_status=False, require_game=True)
    else:
        board.port.write(b"D")
    board.expect(r"xash_video: Presented first active client frame", timeout=startup_timeout,
                 require_game=True)
    board.port.write(b"Q")  # Mute the speaker for this test session only.
    map_name = boot_map or "c0a0"
    installed_status(board, map_name)
    return map_name


def exit_to_library(board, map_name):
    board.command("p")
    installed_status(board, map_name, menu=1, row=0)
    sleep(0.5)  # Give the pause menu a neutral-stick frame before tilting.
    board.command("w")
    wrapped = board.expect(ACTIVE, timeout=10, require_game=True,
                           accept=lambda m: m["map"] == map_name and m["menu"] == "1" and m["row"] in ("6", "7"))
    if wrapped["row"] == "7":  # A campaign started from MainUI also offers a return to its title.
        sleep(1.1)
        board.command("w")
        installed_status(board, map_name, menu=1, row=6)
    board.command("a")
    board.expect(RETURNING, timeout=15, poll_status=False, require_game=True)
    board.expect(LIBRARY, timeout=15, allow_restart=True, accept=lambda m: m["library_row"] == "0")


def recover_library(board, startup_timeout):
    # The OTA app normally returns to the factory library after a panic. If it
    # stayed responsive, q invokes the same quit handler as the Exit menu item.
    for reset in (False, True):
        if reset:
            print("Restarting the unresponsive installed app with RTS for library recovery.", flush=True)
            board.reset()
        try:
            state = board.expect(rf"(?:{LIBRARY}|{ACTIVE}|{TITLE})",
                                 timeout=startup_timeout if reset else 12, recovering=True)
            if state["library_row"] is None:
                board.command("q")
                board.expect(LIBRARY, timeout=15, recovering=True)
            return
        except RuntimeError:
            if reset:
                raise


def verify_installed(args):
    args.output.mkdir(parents=True, exist_ok=True)
    # Configure the UART control lines before opening the port so a verification run
    # begins in the displayed library rather than deliberately resetting it.
    port = Serial(baudrate=115200, timeout=0.15, write_timeout=1)
    port.dtr = False
    port.rts = False
    port.port = args.port
    runs = args.transition_runs or 1
    with port, (args.output / "half-life-installed.log").open("w", encoding="utf-8", buffering=1) as log:
        board = InstalledBoard(port, log)
        board.expect(LIBRARY, timeout=12, allow_restart=True)
        for run in range(1, runs + 1):
            print(f"Installed Half-Life verification {run}/{runs}", flush=True)
            try:
                map_name = launch_from_library(board, args.startup_timeout, args.boot_map)
                if args.transition_runs:
                    map_name = "c0a0a"
                    print("Waiting for the natural c0a0 to c0a0a tram transition.", flush=True)
                    wait_rendered_map(board, map_name, args.transition_timeout)
                elif args.map:
                    map_name = args.map
                    board.command(MAP_KEYS[map_name])
                    wait_rendered_map(board, map_name, args.startup_timeout)
                elif args.adjacent:
                    map_name, landmark = args.adjacent
                    board.port.write(f"L{map_name} {landmark}\n".encode("ascii"))
                    board.expect(rf"Spawn Server: {escape(map_name)} \[{escape(landmark)}\]",
                                 timeout=30, poll_status=False, require_game=True)
                    wait_rendered_map(board, map_name, args.transition_timeout)
                if args.checkpoint:
                    board.command("1")
                    board.expect(r"Saving game to .*lakeshark-verify", timeout=25,
                                 poll_status=False, require_game=True)
                    sleep(1)
                    board.command("2")
                    board.expect(r"Loading game from .*lakeshark-verify", timeout=40,
                                 poll_status=False, require_game=True)
                    board.expect(r"level loaded", timeout=args.startup_timeout,
                                 poll_status=False, require_game=True)
                    wait_rendered_map(board, map_name, args.startup_timeout)
                for _ in range(args.fps_samples or 0):
                    wait_rendered_map(board, map_name, args.startup_timeout)
                if args.capture:
                    if not (args.transition_runs or args.map or args.adjacent or args.checkpoint or args.fps_samples):
                        wait_rendered_map(board, map_name, args.startup_timeout)
                    capture(board, args.output / f"half-life-{map_name}-{run:02}.rgb565", min_colors=4)
                exit_to_library(board, map_name)
            except (Exception, KeyboardInterrupt) as error:
                print(f"Installed Half-Life verification failed: {error}", file=sys.stderr, flush=True)
                try:
                    recover_library(board, args.startup_timeout)
                except (Exception, KeyboardInterrupt) as recovery_error:
                    print(f"Library recovery could not be verified: {recovery_error}", file=sys.stderr, flush=True)
                raise
    print(f"Verified {runs} installed launch(es) and return(s) to the library.", flush=True)


def verify_legacy(args, cli):
    # Only the legacy two-image test depends on the external LakeShark tools.
    from verify_elf_probe import flash
    from verify_menu import Board

    if args.half_life.resolve() == args.library.resolve():
        cli.error("Supply separate Half-Life and LakeShark firmware images")
    for image in (args.half_life, args.library):
        if not image.is_file() or not 0 < image.stat().st_size <= 6 * 1024 * 1024:
            cli.error(f"Image must fit the factory partition: {image}")

    args.output.mkdir(parents=True, exist_ok=True)
    with (args.output / "half-life-board.log").open("w", encoding="utf-8", buffering=1) as log:
        try:
            flash(args.port, args.half_life)
            with Serial(args.port, 115200, timeout=0.15) as port:
                board = Board(port, log)
                board.reset()
                board.expect(r"Presented first active client frame", timeout=80, poll_status=False)
                status(board, 0, "move")
                sleep(8)
                capture(board, args.output / "black-mesa-inbound.rgb565")
                port.write(b"t")
                status(board, 0, "look")
                port.write(b"p")
                status(board, 1, "look")
                capture(board, args.output / "half-life-pause.rgb565")
                port.write(b"b")
                status(board, 0, "look")
                if args.checkpoint:
                    port.write(b"1")
                    board.expect(r"Saving game to .*lakeshark-verify", timeout=25, poll_status=False)
                    log.flush()
                    if "Invalid function pointer in entity" in (args.output / "half-life-board.log").read_text(encoding="utf-8"):
                        raise RuntimeError("Checkpoint omitted game entity callbacks")
                    sleep(1)
                    port.write(b"2")
                    board.expect(r"Loading game from .*lakeshark-verify", timeout=40, poll_status=False)
                    board.expect(r"Game started|level loaded", timeout=80, poll_status=False)
                    status(board, 0, "look")
                if args.chapter:
                    port.write(b"m")
                    board.expect(r"Spawn Server: c1a0", timeout=20, poll_status=False)
                    status(board, 0, "look", "c1a0")
                    port.write(b"t")
                    initial = status(board, 0, "move", "c1a0")[1]
                    port.write(b"w")
                    sleep(1.3)
                    moved = status(board, 0, "move", "c1a0")[1]
                    if initial == moved:
                        raise RuntimeError(f"Forward input did not move the player from {initial}")
                    capture(board, args.output / "anomalous-materials.rgb565")
        finally:
            flash(args.port, args.library)
            with Serial(args.port, 115200, timeout=0.15) as port:
                Board(port, log).expect(r"page=library row=0", timeout=12)


def positive_int(value):
    number = int(value)
    if number <= 0:
        raise ArgumentTypeError("must be greater than zero")
    return number


def diagnostic_map(value):
    if not compile(r"[A-Za-z0-9_-]{1,31}").fullmatch(value):
        raise ArgumentTypeError("expected 1 to 31 ASCII letters, digits, underscores, or hyphens")
    return value.lower()


def parse_args():
    cli = ArgumentParser(
        description=__doc__,
        epilog="Installed example: %(prog)s PORT OUT --installed --transition-runs 2 --capture",
    )
    cli.add_argument("port")
    cli.add_argument("half_life", type=Path, nargs="?", help="Half-Life image for legacy flash mode")
    cli.add_argument("library", type=Path, nargs="?", help="LakeShark image for legacy flash mode")
    cli.add_argument("output", type=Path)
    cli.add_argument("--checkpoint", action="store_true", help="Save and reload the dedicated UART test slot")
    cli.add_argument("--chapter", action="store_true", help="Load Anomalous Materials and verify movement in legacy mode")
    cli.add_argument("--installed", action="store_true", help="Launch the installed game from the library over UART")
    installed = cli.add_mutually_exclusive_group()
    installed.add_argument("--map", choices=MAP_KEYS, help="Load and test a later map in installed mode")
    installed.add_argument("--boot-map", type=diagnostic_map,
                           help="Start a BSP through the installed diagnostic boot prompt")
    installed.add_argument("--transition-runs", type=positive_int,
                           help="Repeat the natural opening tram transition in installed mode")
    cli.add_argument("--adjacent", nargs=2, metavar=("MAP", "LANDMARK"),
                     help="Run a named campaign transition from the diagnostic boot map")
    cli.add_argument("--capture", action="store_true", help="Save an RGB565 frame in installed mode")
    cli.add_argument("--fps-samples", type=positive_int,
                     help="Collect additional FPS windows before exiting in installed mode")
    cli.add_argument("--startup-timeout", type=positive_int,
                     help="Seconds to wait for an active or requested map in installed mode (default: 120)")
    cli.add_argument("--transition-timeout", type=positive_int,
                     help="Seconds to wait for each natural tram transition (default: 240)")
    args = cli.parse_args()
    installed_only = (args.map, args.boot_map, args.transition_runs, args.adjacent, args.capture, args.fps_samples,
                      args.startup_timeout, args.transition_timeout)
    if args.installed:
        if args.half_life is not None or args.library is not None or args.chapter:
            cli.error("Use PORT OUTPUT --installed without firmware images or legacy test options")
        if args.adjacent:
            if not args.boot_map:
                cli.error("--adjacent requires --boot-map")
            destination, landmark = args.adjacent
            try:
                destination = diagnostic_map(destination)
            except ArgumentTypeError as error:
                cli.error(str(error))
            if not compile(r"[A-Za-z0-9_/-]{1,62}").fullmatch(landmark):
                cli.error("invalid adjacent map landmark")
            args.adjacent = destination, landmark
        args.startup_timeout = args.startup_timeout or 120
        args.transition_timeout = args.transition_timeout or 240
    elif args.half_life is None or args.library is None or any(installed_only):
        cli.error("Legacy mode requires PORT HALF_LIFE LIBRARY OUTPUT and legacy options")
    return args, cli


def main():
    args, cli = parse_args()
    if args.installed:
        verify_installed(args)
    else:
        verify_legacy(args, cli)


if __name__ == "__main__":
    main()
