"""Run the Half-Life campaign benchmark on an installed LakeShark device."""

from argparse import ArgumentParser, ArgumentTypeError
import csv
from math import ceil, dist
from pathlib import Path
from re import escape
from time import monotonic, sleep

from serial import Serial

from verify_half_life import (
    ACTIVE, LIBRARY, PROJECT, InstalledBoard, capture, exit_to_library,
    installed_status, recover_library,
)


ACTIVE_MAP = r"xash_bench: active map=(?P<map>\w+) us=(?P<uptime>\d+) width=(?P<width>\d+) height=(?P<height>\d+)"
PHASES = ('server', 'view', 'world', 'entities', 'mix', 'blit', 'display')
SERVER_PHASES = ('sim', 'read', 'send')
SAMPLE = (r"xash_bench: sample map=(?P<map>\w+) frames=(?P<frames>\d+) "
          r"psram=(?P<psram>\d+) dma_min=(?P<dma_min>\d+)" +
          ''.join(rf" {phase}_us=(?P<{phase}_us>\d+)" for phase in PHASES) +
          '(?:' + ''.join(rf" {phase}_us=(?P<{phase}_us>\d+)" for phase in SERVER_PHASES) + ')?')
FRAME_CHUNK = r"^xash_bench frames (?P<start>\d+) (?P<times>\d+(?: \d+)*)$"
COMBAT = r"xash_bench: combat map=c1a3 weapon=(?P<weapon>\d+) clip=(?P<clip>-?\d+) health=(?P<health>-?\d+)"
SUMMARY_FIELDS = ('run', 'scene', 'map', 'width', 'height', 'frames', 'elapsed_ms', 'fps',
                  'p50_ms', 'p95_ms', 'p99_ms', 'max_ms', 'one_percent_low_fps', 'psram',
                  'dma_min', *(phase + '_us' for phase in PHASES + SERVER_PHASES))


def active_map(board, name, timeout=90):
    found = board.expect(ACTIVE_MAP, timeout=timeout, poll_status=False, require_game=True,
                         accept=lambda match: match['map'] == name)
    return found.groupdict()


def launch(board, isolated=True, boot_map='c0a0'):
    menu = board.expect(LIBRARY, timeout=20, allow_restart=True)
    target = int(menu['half_life_row'] or -1)
    if target < 0:
        raise RuntimeError('The Half-Life OTA slot is unavailable')
    offset = target - int(menu['library_row'])
    if offset:
        board.command(('S' if offset > 0 else 'W') * abs(offset))
        board.expect(LIBRARY, accept=lambda match: int(match['library_row']) == target)
    started = monotonic()
    board.command('6')
    board.expect(PROJECT, timeout=20, allow_restart=True, poll_status=False)
    board.expect(r'Audio test ready', timeout=20, poll_status=False)
    board.port.write(b'Q')  # Session mute before the first sound plays.
    if boot_map != 'c0a0':
        board.port.write(f'M{boot_map}\n'.encode('ascii'))
    elif isolated:
        board.port.write(b'D')
    else:
        board.port.write(b'G')
    result = started, active_map(board, boot_map)
    board.port.write(b'Q')  # Mute the speaker for this test session only.
    return result


def require_spawn(board, name, landmark=None):
    suffix = rf' \[{escape(landmark)}\]' if landmark else r'\b'
    board.expect(rf'Spawn Server: {escape(name)}{suffix}', timeout=150, poll_status=False,
                 require_game=True)


def change_map(board, name, command, events, run, label, landmark=None):
    started = monotonic()
    board.port.write(command)
    require_spawn(board, name, landmark)
    return record_load(board, name, events, run, label, started)


def record_load(board, name, events, run, label, started):
    view = active_map(board, name)
    events.writerow((run, label, name, round((monotonic() - started) * 1000), view['uptime']))
    return view


def measure(board, database, run, scene, view, count, motion=b''):
    summary, raw = database
    board.port.write(f'B{count}\n'.encode('ascii') + motion)
    result = board.expect(r'(?P<interrupt>xash_bench: sample interrupted)|' + SAMPLE, timeout=100,
                          poll_status=False, require_game=True).groupdict()
    if result.pop('interrupt') or result['map'] != view['map'] or int(result['frames']) != count:
        raise RuntimeError(f'Incomplete frame sample for {scene}')
    durations = []
    while len(durations) < count:
        chunk = board.expect(FRAME_CHUNK, timeout=4, poll_status=False, require_game=True)
        if int(chunk['start']) != len(durations):
            raise RuntimeError(f'UART frame sequence mismatch for {scene}')
        durations.extend(map(int, chunk['times'].split()))
    if len(durations) != count or min(durations) <= 0:
        raise RuntimeError(f'Invalid frame intervals for {scene}')
    ordered = sorted(durations)
    elapsed = sum(durations)
    slowest = ordered[-ceil(count / 100):]
    row = dict(result, run=run, scene=scene, width=view['width'], height=view['height'],
               elapsed_ms=elapsed / 1000, fps=round(1e6 * count / elapsed, 3),
               max_ms=ordered[-1] / 1000, one_percent_low_fps=round(1e6 * len(slowest) / sum(slowest), 3))
    for percentile in (50, 95, 99):
        row[f'p{percentile}_ms'] = ordered[ceil(count * percentile / 100) - 1] / 1000
    summary.writerow(row)
    raw.writerows((run, scene, view['map'], i, us) for i, us in enumerate(durations, start=1))
    print(f"{scene} {row['fps']:.2f} FPS, p95 {row['p95_ms']:.1f} ms", flush=True)


def get_combat(board, accept=None):
    board.port.write(b'j')
    return board.expect(COMBAT, timeout=6, poll_status=False, require_game=True, accept=accept)


def prepare_combat(board):
    board.port.write(b'g')
    sleep(.6)
    board.port.write(b'k')
    for _ in range(10):
        state = get_combat(board)
        if int(state['weapon']) == 2 and int(state['clip']) > 0:
            return state
    raise RuntimeError('The pistol never became active in the combat fixture')


def run_headless(board, output, database, events, number, count, screenshots, memory, lab=False):
    # Wait for the headless firmware before sending UART commands.
    board.port.reset_input_buffer()
    board.reset()
    startup = board.expect(r'lakeshark_half_life: (DB benchmark ready|Missing valve directory|Mounting microSD)',
                           timeout=25, poll_status=False, allow_restart=True)
    if startup[1] != 'DB benchmark ready':
        raise RuntimeError('Check the microSD mount and valve directory in serial.log')
    started = monotonic()
    board.port.write({'default': b'D', 'color': b'I', 'depth': b'Z'}[memory])
    if memory != 'default':
        allocation = board.expect(rf'xash_perf: {memory}=(internal|external) .*requested=(internal|default)',
                                  timeout=60, poll_status=False, require_game=True)
        if allocation.groups() != ('internal', 'internal'):
            raise RuntimeError(f'Internal {memory} buffer unavailable, see serial.log')
    view = record_load(board, 'c0a0', events, number, 'boot-' + memory, started)
    measure(board, database, number, 'tram-' + memory, view, count)
    if screenshots:
        capture(board, output / f'{number:02}-tram-{memory}.rgb565')
    if lab:
        view = change_map(board, 'c1a0b', b'Mc1a0b\n', events, number, 'load-lab')
        measure(board, database, number, 'lab-' + memory, view, count)
        if screenshots:
            capture(board, output / f'{number:02}-lab-{memory}.rgb565')


def run_opening(board, output, database, events, number, count, screenshots):
    started, view = launch(board)
    events.writerow((number, 'library-launch', 'c0a0', round((monotonic() - started) * 1000), view['uptime']))
    measure(board, database, number, 'tram-start', view, count)
    require_spawn(board, 'c0a0a', 'c0a0toa')
    view = record_load(board, 'c0a0a', events, number, 'natural-tram-transition', monotonic())
    measure(board, database, number, 'tram-second-map', view, count)

    view = change_map(board, 'c1a0b', b'Mc1a0b\n', events, number, 'load-lab')
    initial = installed_status(board, 'c1a0b')
    measure(board, database, number, 'lab-controls', view, count, b'P60 0 -80 0 1000 2\n')
    current = installed_status(board, 'c1a0b')
    moved = dist(tuple(map(float, initial['origin'].split(','))), tuple(map(float, current['origin'].split(','))))
    if moved < 10:
        raise RuntimeError(f'The lab movement fixture only moved {moved:.1f} units')
    events.writerow((number, f'lab-movement-{moved:.1f}-units', 'c1a0b', '', ''))
    if screenshots:
        capture(board, output / f'{number:02}-lab.rgb565')
    board.port.write(b'7')
    board.expect(r'Saving game to save/lakeshark-fps-check', timeout=15, poll_status=False, require_game=True)
    started = monotonic()
    board.port.write(b'8')
    board.expect(r'Loading game from save/lakeshark-fps-check', timeout=20, poll_status=False, require_game=True)
    view = record_load(board, 'c1a0b', events, number, 'lab-save-reload', started)
    measure(board, database, number, 'lab-reloaded', view, count)

    view = change_map(board, 'c1a3', b'Mc1a3\n', events, number, 'load-office-combat')
    before = prepare_combat(board)
    measure(board, database, number, 'office-combat', view, count, b'P100 0 -225 0 2500 8\n')
    after = get_combat(board)
    if after['weapon'] != before['weapon'] or int(after['clip']) >= int(before['clip']):
        raise RuntimeError('The combat fixture did not expend ammunition')
    events.writerow((number, f"pistol-ammo-{before['clip']}-to-{after['clip']}", 'c1a3', '', ''))
    if screenshots:
        capture(board, output / f'{number:02}-combat.rgb565')
    started = monotonic()
    exit_to_library(board, 'c1a3')
    events.writerow((number, 'opening-exit-to-library', '', round((monotonic() - started) * 1000), ''))


def run_late(board, database, events, number, count):
    started, view = launch(board, boot_map='c2a5e')
    events.writerow((number, 'surface-cold-launch', 'c2a5e', round((monotonic() - started) * 1000), view['uptime']))
    measure(board, database, number, 'surface-approach', view, count)
    view = change_map(board, 'c2a5f', b'Lc2a5f c2a5e/f\n', events, number, 'surface-landmark', 'c2a5e/f')
    measure(board, database, number, 'surface-after-transition', view, count)

    view = change_map(board, 'c4a1f', b'Mc4a1f\n', events, number, 'load-xen')
    measure(board, database, number, 'xen', view, count)
    started = monotonic()
    exit_to_library(board, 'c4a1f')
    events.writerow((number, 'late-exit-to-library', '', round((monotonic() - started) * 1000), ''))


def run_finale(board, database, events, number, count):
    started, view = launch(board, boot_map='c5a1')
    events.writerow((number, 'finale-cold-launch', 'c5a1', round((monotonic() - started) * 1000), view['uptime']))
    measure(board, database, number, 'finale', view, count)
    started = monotonic()
    exit_to_library(board, 'c5a1')
    events.writerow((number, 'exit-to-library', '', round((monotonic() - started) * 1000), ''))


def run_landmarks(board, database, events, number, count):
    routes = (
        ('c2a5d', (('c2a5e', 'c2a5e'),)),
        ('c4a1f', (('c4a3', 'c4a3'), ('c5a1', 'c4a3toc5a1'))),
    )
    for first_map, transitions in routes:
        started, view = launch(board, boot_map=first_map)
        events.writerow((number, 'landmark-route-start', first_map,
                         round((monotonic() - started) * 1000), view['uptime']))
        for name, landmark in transitions:
            command = f'L{name} {landmark}\n'.encode('ascii')
            view = change_map(board, name, command, events, number, 'landmark-transition', landmark)
            measure(board, database, number, f'landmark-{name}', view, count)
        exit_to_library(board, view['map'])


def bounded_frames(value):
    count = int(value)
    if not 30 <= count <= 300:
        raise ArgumentTypeError('choose 30 to 300 frame intervals')
    return count


def main():
    args = ArgumentParser(description=__doc__)
    args.add_argument('port')
    args.add_argument('output', type=Path)
    args.add_argument('--frames', type=bounded_frames, default=120)
    args.add_argument('--repeats', type=int, default=1)
    args.add_argument('--section', choices=('all', 'opening', 'late', 'finale', 'landmarks', 'headless'), default='all')
    args.add_argument('--lab', action='store_true', help='Also sample c1a0b after the headless tram run')
    args.add_argument('--memory', choices=('default', 'color', 'depth'), default='default',
                      help='Headless only. Request internal RAM for one render buffer.')
    args.add_argument('--capture', action='store_true')
    args.add_argument('--restore-lab', action='store_true', help='Reload the normal lab checkpoint afterward')
    options = args.parse_args()
    if options.repeats < 1:
        args.error('--repeats must be positive')
    if options.section == 'headless' and options.restore_lab:
        args.error('--restore-lab needs the library')
    if options.section != 'headless' and (options.memory != 'default' or options.lab):
        args.error('--memory and --lab need --section headless')
    output = options.output
    output.mkdir(parents=True, exist_ok=True)

    port = Serial(baudrate=115200, timeout=.15, write_timeout=1)
    port.dtr = port.rts = False
    port.port = options.port
    with (port, (output / 'serial.log').open('w', encoding='utf-8', buffering=1) as log,
          (output / 'summary.csv').open('w', encoding='utf-8', newline='', buffering=1) as summary_file,
          (output / 'frames.csv').open('w', encoding='utf-8', newline='', buffering=1) as raw_file,
          (output / 'events.csv').open('w', encoding='utf-8', newline='', buffering=1) as events_file):
        board = InstalledBoard(port, log)
        summary, raw, events = csv.DictWriter(summary_file, SUMMARY_FIELDS), csv.writer(raw_file), csv.writer(events_file)
        summary.writeheader()
        raw.writerow(('run', 'scene', 'map', 'frame', 'frame_us'))
        events.writerow(('run', 'event', 'map', 'host_ms', 'device_uptime_us'))
        if options.section == 'headless':
            for number in range(1, options.repeats + 1):
                run_headless(board, output, (summary, raw), events, number, options.frames,
                             options.capture, options.memory, options.lab)
            return
        recover_library(board, 20)
        try:
            for number in range(1, options.repeats + 1):
                if options.section in ('all', 'opening'):
                    run_opening(board, output, (summary, raw), events, number, options.frames, options.capture)
                if options.section in ('all', 'late'):
                    run_late(board, (summary, raw), events, number, options.frames)
                if options.section in ('all', 'finale'):
                    run_finale(board, (summary, raw), events, number, options.frames)
                if options.section == 'landmarks':
                    run_landmarks(board, (summary, raw), events, number, options.frames)
        except (Exception, KeyboardInterrupt):
            recover_library(board, 20)
            raise
        if options.restore_lab:
            launch(board, isolated=False)
            board.port.write(b'2')
            active_map(board, 'c1a0b')
            installed_status(board, 'c1a0b')


if __name__ == '__main__':
    main()
