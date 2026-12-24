#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Wrap a flat Symphony machine-code image into a 32-bit big-endian ELF executable."""
import argparse
import struct
from pathlib import Path

EM_SYMPHONY = 0x5359
ET_EXEC = 2
PT_LOAD = 1
PF_X, PF_W, PF_R = 1, 2, 4


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("input", type=Path, help="flat binary image")
    p.add_argument("-o", "--output", type=Path, required=True, help="output ELF32 file")
    p.add_argument("--vaddr", type=lambda s: int(s, 0), default=0x00010000)
    p.add_argument("--entry", type=lambda s: int(s, 0), default=None)
    p.add_argument("--layout", type=Path, help="assembly file containing ; elf-layout")
    args = p.parse_args()

    payload = args.input.read_bytes()
    vaddr = args.vaddr
    memsz = max(len(payload), 0x2000)
    if args.layout:
        for line in args.layout.read_text().splitlines():
            if line.startswith("; elf-layout "):
                parts = line.split()
                vaddr = int(parts[2])
                data_end = int(parts[4])
                memsz = max(len(payload), data_end - vaddr)
                break
    entry = args.entry if args.entry is not None else vaddr
    file_off = 0x1000  # page-aligned so p_offset % PAGE_SIZE == p_vaddr % PAGE_SIZE

    e_ident = b"\x7fELF" + bytes([1, 2, 1, 0]) + b"\x00" * 8  # ELF32, MSB, EV_CURRENT
    ehdr = struct.pack(
        ">16sHHIIIIIHHHHHH",
        e_ident,
        ET_EXEC,
        EM_SYMPHONY,
        1,          # e_version
        entry,      # e_entry
        52,         # e_phoff
        0,          # e_shoff
        0,          # e_flags
        52,         # e_ehsize
        32,         # e_phentsize
        1,          # e_phnum
        0,          # e_shentsize
        0,          # e_shnum
        0,          # e_shstrndx
    )
    phdr = struct.pack(
        ">IIIIIIII",
        PT_LOAD,
        file_off,
        vaddr,
        vaddr,
        len(payload),
        memsz,
        PF_R | PF_W | PF_X,
        0x1000,
    )
    out = ehdr + phdr
    out += b"\x00" * (file_off - len(out))
    out += payload
    args.output.write_bytes(out)


if __name__ == "__main__":
    main()
