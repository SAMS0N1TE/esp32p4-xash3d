"""Compare headless RGB565 output using a fixed single-player simulation step."""

from argparse import ArgumentParser
from hashlib import sha256
from pathlib import Path

from serial import Serial

from benchmark_half_life import SAMPLE, active_map, require_spawn
from verify_half_life import InstalledBoard, capture


def checkpoints(board, output):
    board.reset()
    board.expect(r'lakeshark_half_life: DB benchmark ready', timeout=25,
                 poll_status=False, allow_restart=True)
    board.command('D')
    active_map(board, 'c0a0')
    # Reload at a fixed step so UART delays cannot advance game time.
    board.command('Xhost_framerate 0.04\nMc0a0\n')
    board.expect(r'console: host_framerate 0\.04', timeout=5, poll_status=False)
    require_spawn(board, 'c0a0')
    active_map(board, 'c0a0')
    hashes = []
    for index, scene in enumerate(('c0a0', 'c0a0', 'c0a0', 'c1a0b')):
        if scene == 'c1a0b':
            board.command('Mc1a0b\n')
            active_map(board, scene)
        board.command('B45\n')
        sample = board.expect(SAMPLE, timeout=15, poll_status=False)
        if sample['map'] != scene or int(sample['frames']) != 45:
            raise RuntimeError('Unexpected checkpoint')
        # Request the next frame while UART is still sending interval data.
        path = output / f'{index}-{scene}.rgb565'
        capture(board, path)
        hashes.append(f'{sha256(path.read_bytes()).hexdigest()}  {path.name}\n')
    return ''.join(hashes)


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument('port')
    parser.add_argument('output', type=Path)
    parser.add_argument('--reference', type=Path, help='SHA256SUMS from the reference run')
    args = parser.parse_args()
    expected = args.reference.read_text() if args.reference else None
    args.output.mkdir(parents=True, exist_ok=True)
    port = Serial(baudrate=115200, timeout=.3, write_timeout=1)
    port.dtr = port.rts = False
    port.port = args.port
    with port, (args.output / 'serial.log').open('w', encoding='utf-8') as log:
        actual = checkpoints(InstalledBoard(port, log), args.output)
    (args.output / 'SHA256SUMS').write_text(actual)
    if expected is not None and actual != expected:
        raise SystemExit('Frame mismatch. Compare the two SHA256SUMS files.')
    print('All four hashes match.' if expected else 'Saved four frame hashes.')


if __name__ == '__main__':
    main()
