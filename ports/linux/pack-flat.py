#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Pack a Symphony image and optional compiler layout as a bFLT v4 executable."""
import argparse
from pathlib import Path
import struct


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('text', type=Path, help='machine code with entry at offset zero')
    parser.add_argument('output', type=Path)
    parser.add_argument('--layout', type=Path, help='compiler-generated assembly with bFLT metadata')
    args = parser.parse_args()

    text = args.text.read_bytes()
    if not text or len(text) >= (1 << 28) - 64:
        parser.error('bFLT text must be nonempty and fit in 28-bit file offsets')
    entry = 64
    data_start = data_end = bss_end = len(text)
    relocations = []
    if args.layout:
        layout = None
        for line in args.layout.read_text().splitlines():
            if line.startswith('; bflt-layout '):
                if layout is not None:
                    parser.error('duplicate bFLT layout')
                layout = tuple(map(int, line.split()[2:]))
            elif line.startswith('; bflt-reloc '):
                relocations.append(int(line.split()[2]))
        if layout is None or len(layout) != 3:
            parser.error('missing bFLT layout')
        data_start, data_end, bss_end = layout
        if data_start % 32 or not 0 < data_start <= data_end <= bss_end < (1 << 28) - entry:
            parser.error('invalid bFLT section boundaries')
        if len(text) > data_end:
            parser.error('assembled image extends past the data segment')
        text = text.ljust(data_end, b'\0')
        relocations.sort()
        previous = data_start - 4
        for offset in relocations:
            if offset < previous + 4 or offset + 4 > data_end:
                parser.error('overlapping relocation or relocation outside initialized data')
            if not 0 < int.from_bytes(text[offset:offset + 4], 'big') <= bss_end:
                parser.error('relocation target outside the image')
            previous = offset
    stack = 8192
    header = struct.pack('>4s10I20x', b'bFLT', 4, entry, entry + data_start,
                         entry + data_end, entry + bss_end, stack,
                         entry + data_end, len(relocations), 1, 0)
    table = b''.join(struct.pack('>I', offset) for offset in relocations)
    args.output.write_bytes(header + text + table)


if __name__ == '__main__':
    main()
