#!/usr/bin/env python3
"""Generate a Symphony program and persistent image that resume a Linux checkpoint."""
import argparse
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from symphony_machine import RAM_SIZE, assemble

RESTORE = 0xf00000
RESTORE_LIMIT = 4096
REGISTERS = [f"r{i}" for i in range(1, 14)] + ["sp", "flags"]
HEADER = struct.Struct(">4s22I")


def read_checkpoint(data):
    if len(data) != HEADER.size + RAM_SIZE:
        raise ValueError("incorrect Symphony checkpoint size")
    magic, pc, zero, *words = HEADER.unpack_from(data)
    if magic != b"SYCP" or zero or not 16 <= pc < 0x10000 or pc % 4:
        raise ValueError("invalid Symphony checkpoint entry")
    return pc, words[:15], words[15:], data[HEADER.size:]


def memory_changes(initial, memory):
    start = end = 0
    for off in range(0, RAM_SIZE, 4):
        if initial[off:off + 4] == memory[off:off + 4]:
            continue
        if end and off - end > 8:
            yield start, memory[start:end]
            end = 0
        if not end:
            start = off
        end = off + 4
    if end:
        yield start, memory[start:end]


def pack(source, checkpoint):
    program = assemble(source)
    pc, registers, screen, memory = read_checkpoint(checkpoint)
    if pc not in program.source_map:
        raise ValueError("checkpoint PC is outside the program")
    if len(program.image) > RESTORE or any(memory[RESTORE:RESTORE + RESTORE_LIMIT]):
        raise ValueError("reserved recovery code area is already in use")
    if program.symbols.get("__sym_start") != 0 or program.symbols.get("__sym_far_taken", 0x10000) >= 0x10000:
        raise ValueError("expected wide-mode Symphony compiler output")
    if memory[:16] != program.image[:16]:
        raise ValueError("checkpoint does not match program entry code")
    for address, form in program.source_map.items():
        if memory[address:address + 4] != program.image[address:address + 4]:
            raise ValueError(f"checkpoint code differs at instruction {form[0]}")

    records = list(memory_changes(program.image.ljust(RAM_SIZE, b"\0"), memory))
    disk = bytearray(b"SYWR" + struct.pack(">II", 0, len(records)))
    for address, data in records:
        disk.extend(struct.pack(">II", address, len(data) // 4))
        disk.extend(data)
    signature = zlib.crc32(disk[8:])
    struct.pack_into(">I", disk, 4, signature)

    lines = []
    labels = {}

    def emit(instruction):
        lines.append(instruction)

    def label(name):
        labels[name] = RESTORE + len(lines) * 4

    def immediate(reg, value):
        emit(f"mov {reg}, {value >> 16}")
        emit(f"lsl {reg}, {reg}, 16")
        emit(f"or {reg}, {reg}, {value & 65535}")

    def branch(op, name):
        emit((name, 16))
        emit("lsl r11, r11, 16")
        emit((name, 0))
        emit(f"{op} __sym_far_taken")

    emit("pload r1, [0]")
    immediate("r2", 0x53595752)
    emit("cmp r1, r2")
    branch("jne", "error")
    emit("pload r1, [4]")
    immediate("r2", signature)
    emit("cmp r1, r2")
    branch("jne", "error")
    emit("pload r2, [8]")
    emit("mov r1, 12")
    emit("cmp r2, zr")
    branch("je", "resume")
    label("record")
    emit("pload r3, [r1]")
    emit("add r1, r1, 4")
    emit("pload r4, [r1]")
    emit("add r1, r1, 4")
    label("word")
    emit("pload r5, [r1]")
    emit("store_32 [r3], r5")
    emit("add r1, r1, 4")
    emit("add r3, r3, 4")
    emit("sub r4, r4, 1")
    emit("cmp r4, zr")
    branch("jne", "word")
    emit("sub r2, r2, 1")
    emit("cmp r2, zr")
    branch("jne", "record")
    label("resume")
    for setting, value in enumerate(screen):
        emit(f"mov r1, {setting}")
        immediate("r2", value)
        emit("screen r1, r2")
    for register, value in zip(REGISTERS, registers):
        immediate(register, value)
    emit(f"jmp {pc}")
    label("error")
    emit("mov r1, 2989")
    emit("out r1")
    branch("jmp", "error")

    if len(lines) * 4 > RESTORE_LIMIT:
        raise ValueError("recovery code is too large")
    for index, item in enumerate(lines):
        if isinstance(item, tuple):
            target, shift = item
            value = (labels[target] >> shift) & 65535
            lines[index] = f"mov r11, {value}" if shift else f"or r11, r11, {value}"

    start_line = source.splitlines().index("__sym_start:")
    preserved = program.source_map[12][0]
    if sum(addr < 16 for addr in program.source_map) != 4 or preserved <= start_line:
        raise ValueError("unexpected compiler entry layout")
    source_lines = source.splitlines()
    out = source_lines[:start_line + 1] + [
        f"    mov r11, {RESTORE >> 16}",
        "    lsl r11, r11, 16",
        f"    or r11, r11, {RESTORE & 65535}",
        "    jmp r11",
    ] + source_lines[preserved:] + [f"@{RESTORE}"] + ["    " + line for line in lines]
    return "\n".join(out) + "\n", disk


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("assembly", type=Path)
    parser.add_argument("checkpoint", type=Path)
    parser.add_argument("output_asm", type=Path)
    parser.add_argument("output_disk", type=Path)
    args = parser.parse_args()
    try:
        source, disk = pack(args.assembly.read_text(), args.checkpoint.read_bytes())
        assemble(source)
        args.output_asm.write_text(source)
        args.output_disk.write_bytes(disk)
    except (ValueError, OSError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
