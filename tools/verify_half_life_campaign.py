"""Load the installed Half-Life campaign maps on real LakeShark hardware."""

from argparse import ArgumentParser
import csv
from math import ceil
from pathlib import Path
import re
from time import monotonic

from serial import Serial

from benchmark_half_life import ACTIVE_MAP, FRAME_CHUNK, SAMPLE, active_map, launch
from verify_half_life import LIBRARY, InstalledBoard, recover_library, wait_rendered_map


CAMPAIGN = re.compile(r'(?:c[0-5]|t0)a[0-9][a-z0-9]*\Z')


def discover(directory):
    maps = sorted({file.stem.lower() for file in directory.glob('*.bsp') if CAMPAIGN.fullmatch(file.stem.lower())})
    if not maps:
        raise ValueError(f'No original campaign BSP files in {directory}')
    return maps


def sample(board, name, frames):
    board.port.write(f'B{frames}\n'.encode('ascii'))
    hit = board.expect(SAMPLE, timeout=85, poll_status=False, require_game=True,
                       accept=lambda match: match['map'] == name and int(match['frames']) == frames)
    intervals = []
    while len(intervals) < frames:
        chunk = board.expect(FRAME_CHUNK, timeout=5, poll_status=False, require_game=True)
        if int(chunk['start']) != len(intervals):
            raise RuntimeError(f'Frame sequence mismatch on {name}')
        intervals.extend(map(int, chunk['times'].split()))
    if len(intervals) != frames or min(intervals) <= 0:
        raise RuntimeError(f'Invalid frame intervals on {name}')
    fps = 1e6 * frames / sum(intervals)
    p95 = sorted(intervals)[ceil(frames * .95) - 1] / 1000
    return hit['psram'], f'{fps:.3f}', f'{p95:.3f}'


def verify(board, maps, frames, output):
    writer = csv.writer(output)
    writer.writerow(('map', 'boot', 'load_ms', 'width', 'height', 'observed_free_psram',
                     'fps', 'p95_ms', 'state', 'detail'))
    running = False
    failures = 0
    recover_library(board, 20)
    for name in maps:
        for attempt in ('warm', 'cold') if running else ('cold',):
            started = monotonic()
            view = None
            try:
                if attempt == 'cold':
                    _, view = launch(board, boot_map=name)
                else:
                    board.port.write(f'M{name}\n'.encode('ascii'))
                    view = active_map(board, name)
                load_ms = round((monotonic() - started) * 1000)
                psram, fps, p95 = sample(board, name, frames)
                writer.writerow((name, attempt, load_ms, view['width'], view['height'], psram, fps, p95, 'pass', ''))
                print(f'{name} {attempt} load {load_ms} ms, {fps} FPS, {psram} bytes free', flush=True)
                running = True
                break
            except RuntimeError as error:
                writer.writerow((name, attempt, round((monotonic() - started) * 1000),
                                 view['width'] if view else '', view['height'] if view else '',
                                 '', '', '', 'fail', str(error)))
                print(f'{name} {attempt} load failed. {error}', flush=True)
                recover_library(board, 20)
                running = False
                if attempt == 'cold':
                    failures += 1
    if running:
        board.port.write(b'q')
        board.expect(LIBRARY, timeout=25, allow_restart=True)
    return failures


def main():
    cli = ArgumentParser(description=__doc__)
    cli.add_argument('port')
    cli.add_argument('maps_directory', type=Path, help='Map directory from a local retail installation')
    cli.add_argument('output', type=Path)
    cli.add_argument('--maps', nargs='+', help='Override the sweep with specific installed maps in this order')
    cli.add_argument('--frames', type=int, default=30)
    cli.add_argument('--restore-lab', action='store_true')
    args = cli.parse_args()
    if not 1 <= args.frames <= 300:
        cli.error('--frames must be from 1 through 300')
    available = discover(args.maps_directory)
    maps = args.maps or available
    if not set(maps) <= set(available):
        cli.error('Each named map must be an installed campaign map')
    args.output.mkdir(parents=True, exist_ok=True)

    port = Serial(baudrate=115200, timeout=.15, write_timeout=1)
    port.port, port.dtr, port.rts = args.port, False, False
    with (port, (args.output / 'serial.log').open('w', encoding='utf-8', buffering=1) as log,
          (args.output / 'maps.csv').open('w', encoding='utf-8', newline='', buffering=1) as output):
        board = InstalledBoard(port, log)
        errors = verify(board, maps, args.frames, output)
        if args.restore_lab:
            launch(board, isolated=False)
            board.port.write(b'2')
            board.expect(ACTIVE_MAP, timeout=90, poll_status=False, require_game=True,
                         accept=lambda match: match['map'] == 'c1a0b')
            wait_rendered_map(board, 'c1a0b', timeout=15)
    print(f'{len(maps) - errors}/{len(maps)} maps rendered on the selected port', flush=True)
    raise SystemExit(bool(errors))


if __name__ == '__main__':
    main()
