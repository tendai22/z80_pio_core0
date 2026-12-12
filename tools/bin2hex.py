#!/usr/bin/env python3
"""Convert binary data to Intel HEX for the CP/M boot monitor."""
import argparse
from pathlib import Path

DISK_SIZE = 77 * 26 * 128


def record(address, kind, data=b''):
    body = bytes((len(data), address >> 8, address & 255, kind)) + data
    return ':' + (body + bytes((-sum(body) & 255,))).hex().upper()


def encode(data, offset=0, record_size=128):
    if not 1 <= record_size <= 255:
        raise ValueError('record size must be 1..255')
    if not data or not 0 <= offset < DISK_SIZE or len(data) > DISK_SIZE - offset:
        raise ValueError('empty input or data outside Drive A (0x00000..0x3E8FF)')
    pos, upper = 0, None
    while pos < len(data):
        address = offset + pos
        bank, low = divmod(address, 65536)
        if bank != upper:
            yield record(0, 4, bank.to_bytes(2, 'big'))
            upper = bank
        count = min(record_size, len(data) - pos, 65536 - low)
        yield record(low, 0, data[pos:pos + count])
        pos += count
    yield record(0, 1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--offset', type=lambda s: int(s, 0), default=0)
    parser.add_argument('--record-size', type=int, default=128)
    args = parser.parse_args()
    try:
        if args.input.resolve() == args.output.resolve() or (args.output.exists() and args.input.samefile(args.output)):
            raise ValueError('input and output must be different files')
        data = args.input.read_bytes()
        lines = list(encode(data, args.offset, args.record_size))
        args.output.write_bytes(('\r\n'.join(lines) + '\r\n').encode('ascii'))
    except (OSError, ValueError) as exc:
        parser.exit(1, f'ERROR: {exc}\n')
    print(f'Input bytes  : {len(data)}')
    print(f'Address range: {args.offset:08X}..{args.offset+len(data)-1:08X}')
    print(f'Data records : {sum(line[7:9] == "00" for line in lines)}')
    print(f'ELA records  : {sum(line[7:9] == "04" for line in lines)}')
    print(f'Output bytes : {args.output.stat().st_size}')
    print(f'Output       : {args.output}')


if __name__ == '__main__':
    main()
