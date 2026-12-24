#!/usr/bin/env python3
"""Package a 32-bit Linux bzImage for the Symphony persistent disk."""
import argparse
import struct
from pathlib import Path

RAM = 12 << 20
PARAMS = 0x90000
COMMAND = PARAMS + 4096
MIB = 1 << 20
MAGIC = b"SLNX"


def elf_segments(elf):
    if len(elf) < 52 or elf[:7] != b"\x7fELF\x01\x01\x01":
        raise ValueError("expected an ELF32 little-endian vmlinux")
    kind, machine, _, entry, table = struct.unpack_from("<HHIII", elf, 16)
    stride, count = struct.unpack_from("<HH", elf, 42)
    if kind != 2 or machine != 3 or stride != 32 or table + stride * count > len(elf):
        raise ValueError("invalid i386 ELF program headers")
    segments = []
    for index in range(count):
        kind, offset, _, address, size, memory, flags, _ = struct.unpack_from(
            "<8I", elf, table + stride * index
        )
        if kind != 1:
            continue
        if address < MIB or size > memory or offset + size > len(elf):
            raise ValueError("invalid vmlinux load segment")
        segments.append((address, memory, elf[offset:offset + size], flags))
    segments.sort()
    end = MIB
    for address, memory, _, _ in segments:
        if address < end:
            raise ValueError("overlapping vmlinux load segments")
        end = address + memory
    if not any(flags & 1 and address <= entry < address + len(data)
               for address, _, data, flags in segments):
        raise ValueError("vmlinux needs a physical entry point in an executable load segment")
    return entry, end, [(address, data) for address, _, data, _ in segments if data]


def pack(kernel, initrd, command, vmlinux=None):
    if len(kernel) < 0x270 or kernel[0x202:0x206] != b"HdrS":
        raise ValueError("expected an x86 Linux bzImage")

    def field(offset, size):
        return int.from_bytes(kernel[offset:offset + size], "little")

    protocol = field(0x206, 2)
    if field(0x1fe, 2) != 0xaa55 or protocol < 0x204 or not kernel[0x211] & 1:
        raise ValueError("expected a high-loaded bzImage with boot protocol 2.04 or later")
    end = 0x202 + kernel[0x201]
    if kernel[0x200] != 0xeb or not 0x22c <= end <= 0x290:
        raise ValueError("invalid Linux setup header")
    if protocol >= 0x20c and field(0x236, 2) & 1:
        raise ValueError("select a 32-bit kernel")

    start = ((kernel[0x1f1] or 4) + 1) * 512
    size = field(0x1f4, 4) * 16
    if not size or start + size > len(kernel):
        raise ValueError("truncated protected-mode kernel")
    payload = kernel[start:start + size]

    entry = MIB
    workspace = max(size, field(0x260, 4) if protocol >= 0x20a else 0)
    if protocol >= 0x205 and kernel[0x234]:
        alignment = field(0x230, 4)
        if not alignment or alignment & (alignment - 1):
            raise ValueError("invalid kernel alignment")
        entry = (MIB + alignment - 1) & -alignment
        if protocol >= 0x20a:
            preferred = field(0x258, 8)
            if preferred >= MIB and not preferred % alignment and preferred + workspace <= RAM:
                entry = preferred

    kernel_end = entry + workspace
    kernel_regions = [(entry, payload)]
    if vmlinux is not None:
        entry, kernel_end, kernel_regions = elf_segments(vmlinux)

    initrd_limit = min(RAM, field(0x22c, 4) + 1)
    if initrd and len(initrd) > initrd_limit:
        raise ValueError("initramfs exceeds guest RAM")
    initrd_addr = (initrd_limit - len(initrd)) & -4096 if initrd else RAM
    if kernel_end > initrd_addr:
        raise ValueError("kernel initialization and initramfs exceed guest RAM")

    if b"\0" in command:
        raise ValueError("command line must not contain NUL")
    limit = field(0x238, 4) if protocol >= 0x206 else 255
    if len(command) > min(4095, limit):
        raise ValueError("kernel command line is too long")

    params = bytearray(4096)
    params[0x1f1:end] = kernel[0x1f1:end]
    params[0x210] = 0xff  # Unassigned boot-loader ID.
    params[0x211] &= ~0xc0  # No real-mode heap or segment preservation.
    struct.pack_into("<III", params, 0x214, entry, initrd_addr if initrd else 0, len(initrd))
    struct.pack_into("<I", params, 0x228, COMMAND)
    params[0x1e8] = 3
    for index, region in enumerate(((0, 0x9f000, 1), (0x9f000, 0x61000, 2),
                                   (MIB, RAM - MIB, 1))):
        struct.pack_into("<QQI", params, 0x2d0 + 20 * index, *region)
    regions = [(PARAMS, params), (COMMAND, command + b"\0"), *kernel_regions]
    if initrd:
        regions.append((initrd_addr, initrd))
    if len(regions) > 16:
        raise ValueError("too many disk image regions")
    image = bytearray(struct.pack(">4sII", MAGIC, entry, len(regions)))
    for address, data in regions:
        image.extend(struct.pack(">II", address, len(data)))
        image.extend(data)
        image.extend(bytes(-len(data) % 4))
    return image


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kernel", type=Path)
    parser.add_argument("--vmlinux", type=Path, help="uncompressed ELF from the same kernel build")
    parser.add_argument("--initrd", type=Path)
    parser.add_argument("--cmdline", default=(
        "console=ttyS0,115200 nokaslr notsc noapic clocksource=jiffies "
        "panic=-1 rdinit=/init initramfs_async=0"
    ))
    parser.add_argument("-o", "--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        image = pack(args.kernel.read_bytes(), args.initrd.read_bytes() if args.initrd else b"",
                     args.cmdline.encode("ascii"), args.vmlinux.read_bytes() if args.vmlinux else None)
        args.output.write_bytes(image)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
