#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Express Kbuild's incbin payload and size as Symphony-linkable LLVM IR."""
from pathlib import Path
import sys


def main():
    archive, reference = map(Path, sys.argv[1:])
    for line in reference.read_text().splitlines():
        if line.startswith(('target datalayout ', 'target triple ')):
            print(line)
    data = archive.read_bytes()
    encoded = ''.join(f'\\{byte:02X}' for byte in data)
    print(f'@__initramfs_start = global [{len(data)} x i8] c"{encoded}", '
          'section ".init.ramfs", align 4')
    print(f'@__initramfs_size = global i32 {len(data)}, section ".init.ramfs.info", align 4')


if __name__ == '__main__':
    main()
