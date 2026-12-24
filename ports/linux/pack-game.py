#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Pack a Symphony Linux image for booting from Turing Complete Persistent Memory."""
import argparse
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from symphony_machine import assemble

PREFIX_SIZE = 128
PAGE_SIZE = 4096


def boot_source(size, scratch):
    # The low loop preserves itself while copying the kernel. The relocated,
    # straight-line tail then installs the reset vector without branching back
    # into the code it is overwriting.
    return f"""    wrctl STATUS, zr
    out zr
    mov r1, {scratch >> 16}
    lsl r1, r1, 16
    or r1, r1, {scratch & 0xffff}
    mov r4, r1
    mov r2, copy_prefix
    mov r5, prefix_end
copy_tail:
    load_32 r3, [r2]
    store_32 [r1], r3
    add r1, r1, 4
    add r2, r2, 4
    cmp r2, r5
    jb copy_tail

    mov r1, {PREFIX_SIZE}
    mov r2, {size >> 16}
    lsl r2, r2, 16
    or r2, r2, {size & 0xffff}
copy_kernel:
    pload r3, [r1]
    store_32 [r1], r3
    add r1, r1, 4
    cmp r1, r2
    jb copy_kernel
    jmp r4

@{PREFIX_SIZE}
copy_prefix:
""" + "".join(
        f"    pload r3, [{offset}]\n    store_32 [{offset}], r3\n"
        for offset in range(0, PREFIX_SIZE, 4)
    ) + """    jmp 0
prefix_end:
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kernel", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--ram-mib", type=int, required=True)
    parser.add_argument("--isa", type=Path, default=ROOT / "isa/spec.irq.isa")
    args = parser.parse_args()
    if not 2 <= args.ram_mib <= 4095:
        parser.error("RAM must match the kernel configuration (2–4095 MiB)")
    kernel = args.kernel.read_bytes()
    scratch = (args.ram_mib << 20) - 2 * PAGE_SIZE
    if not PAGE_SIZE <= len(kernel) <= scratch or len(kernel) % 4:
        parser.error("kernel must be word aligned and fit below the last two RAM pages")
    source = boot_source(len(kernel), scratch)
    loader = assemble(source, args.isa)
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / "symphony-linux-loader.asm").write_text(source)
    (args.output / "symphony-linux-loader.bin").write_bytes(loader.image)
    (args.output / "symphony-linux-persistent.bin").write_bytes(kernel)


if __name__ == "__main__":
    main()
