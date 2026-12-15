#!/usr/bin/env python3
"""Fake ps5devloop payload client for tests. Never touches a console.

Stands in for tools/ps5loop.py: it records every argv it is given to
$PSDS_FAKE_PAYLOAD_LOG (one JSON list per line) and answers exactly the payload
text protocol's lines, including "ok file size=N ..." followed by the file
bytes for grab. Modes via $PSDS_FAKE_MODE: ok (default), fail (err answer, exit
1), truncated (short file), hang (sleeps forever).
"""
import json
import os
import struct
import sys
import time
import zlib


def one_pixel_png() -> bytes:
    def chunk(tag: bytes, data: bytes) -> bytes:
        return (struct.pack('>I', len(data)) + tag + data +
                struct.pack('>I', zlib.crc32(tag + data) & 0xffffffff))

    header = struct.pack('>IIBBBBB', 1, 1, 8, 2, 0, 0, 0)
    pixels = zlib.compress(b'\x00\x30\x60\x90')  # one filter-0 RGB pixel
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header) +
            chunk(b'IDAT', pixels) + chunk(b'IEND', b''))


def main(argv: list[str]) -> int:
    log = os.environ.get('PSDS_FAKE_PAYLOAD_LOG')
    if log:
        with open(log, 'a', encoding='utf-8') as handle:
            handle.write(json.dumps([sys.executable, sys.argv[0], *argv]) + '\n')
    mode = os.environ.get('PSDS_FAKE_MODE', 'ok')
    if mode == 'hang':
        time.sleep(3600)
        return 0
    if mode == 'fail':
        print('err fake payload refused')
        return 1

    if argv == ['ping']:
        print('ok ps5loop 1 pid=4242 fw=0x05050000 pad=open')
        return 0
    if len(argv) == 3 and argv[:2] == ['raw', 'launch']:
        print(f'ok launch {argv[2]} result=0x00000000')
        return 0
    if argv == ['raw', 'kill']:
        print('ok kill result=0x00000000')
        return 0
    if len(argv) == 3 and argv[:2] == ['raw', 'fixmode']:
        print(f'ok fixmode {argv[2]} result=0x00000000')
        return 0
    if len(argv) == 4 and argv[:2] == ['raw', 'grab']:
        folder = argv[3]
        png = one_pixel_png()
        size = len(png) if mode != 'truncated' else len(png) - 5
        print(f'ok file size={size} mtime=1700000000 path={folder}/frame.png')
        sys.stdout.flush()
        sys.stdout.buffer.write(png[:size])
        sys.stdout.buffer.flush()
        return 0
    print(f'err unexpected argv {argv!r}')
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
