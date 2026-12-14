"""Verify an installed Half-Life practice deathmatch and return to the library."""

from argparse import ArgumentParser
from pathlib import Path
from re import escape
import sys

from serial import Serial

from verify_half_life import (
    LIBRARY,
    PROJECT,
    RETURNING,
    InstalledBoard,
    capture,
    diagnostic_map,
    installed_status,
    positive_int,
    recover_library,
)


def launch_deathmatch(board, map_name, timeout):
    library = board.expect(LIBRARY, timeout=12, allow_restart=True)
    app_row = library["half_life_row"]
    if app_row is None or int(app_row) < 0:
        raise RuntimeError("The library did not report an installed Half-Life app slot")
    delta = int(app_row) - int(library["library_row"])
    if delta:
        board.command(("S" if delta > 0 else "W") * abs(delta))
        board.expect(LIBRARY, timeout=8, accept=lambda match: match["library_row"] == app_row)

    board.command("6")  # A in the LakeShark library.
    board.expect(PROJECT, timeout=12, allow_restart=True, poll_status=False)
    board.expect(r"lakeshark_half_life: Audio test ready", timeout=25, poll_status=False)
    board.port.write(f"J{map_name}\n".encode("ascii"))
    name = rf"{escape(map_name)}(?![A-Za-z0-9_-])"
    board.expect(rf"Starting diagnostic deathmatch {name}", timeout=5, poll_status=False)
    board.expect(rf"Spawn Server: {name}", timeout=timeout, poll_status=False, require_game=True)
    board.expect(r"\b2 player server started\b", timeout=timeout,
                 poll_status=False, require_game=True)


def verify_practice(board, map_name, timeout):
    milestones = {
        "frame": r"xash_video: Presented first active client frame",
        "identity": r'#\s*2\s+"LakeShark Bot"\s+\d+\s+BOT\b',
        "motion": r"xash_deathmatch: Practice opponent moved: slot=2 distance=\d+(?:\.\d+)?",
    }
    seen = set()

    def finished(match):
        seen.add(match.lastgroup)
        return seen == milestones.keys()

    pattern = "|".join(f"(?P<{name}>{pattern})" for name, pattern in milestones.items())
    try:
        board.expect(pattern, timeout=timeout, accept=finished, poll_status=False, require_game=True)
    except RuntimeError as error:
        raise RuntimeError(f"Deathmatch milestones missing: {', '.join(milestones.keys() - seen)}. "
                           f"{error}") from error
    installed_status(board, map_name)


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("port", help="UART serial port")
    parser.add_argument("output", type=Path, help="Directory for the UART log and optional frame")
    parser.add_argument("--map", type=diagnostic_map, default="frenzy", help="Retail deathmatch map")
    parser.add_argument("--startup-timeout", type=positive_int, default=120, help="Seconds per startup stage")
    parser.add_argument("--capture", action="store_true", help="Capture the active RGB565 framebuffer")
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)

    port = Serial(baudrate=115200, timeout=0.15, write_timeout=1)
    port.dtr = False
    port.rts = False
    port.port = args.port
    with port, (args.output / "half-life-deathmatch.log").open("w", encoding="utf-8", buffering=1) as log:
        board = InstalledBoard(port, log)
        try:
            launch_deathmatch(board, args.map, args.startup_timeout)
            verify_practice(board, args.map, args.startup_timeout)
            if args.capture:
                capture(board, args.output / f"half-life-deathmatch-{args.map}.rgb565", min_colors=4)
            board.command("q")
            board.expect(RETURNING, timeout=15, poll_status=False, require_game=True)
            board.expect(LIBRARY, timeout=15, allow_restart=True)
        except (Exception, KeyboardInterrupt):
            try:
                recover_library(board, args.startup_timeout)
            except (Exception, KeyboardInterrupt) as error:
                print(f"Library recovery could not be verified: {error}", file=sys.stderr, flush=True)
            raise

    print(f"Verified {args.map} practice deathmatch, stock bot identity and motion, and library return.",
          flush=True)


if __name__ == "__main__":
    main()
