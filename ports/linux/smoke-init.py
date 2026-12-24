#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Cold-boot a Symphony init-probe image and check its console round trip."""
import argparse
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))

from symphony_machine import RAM_SIZE, Machine, Program, ram_mib, read_isa


def console_lines(machine):
    width, height = 96, 40
    base = machine.screen.get(1)
    stride = {0: 1, 1: 4}.get(machine.screen.get(0))
    if base is None or stride is None:
        return []
    row_bytes = width * stride
    return [
        bytes(machine.memory[base + offset:base + offset + row_bytes:stride]).rstrip()
        for offset in range(0, row_bytes * height, row_bytes)
    ]

def console_has_colored_ls_link(machine, lines):
    if machine.screen.get(0) != 1:
        return False
    suffix = b'ls -> busybox'
    base = machine.screen[1]
    for row, line in enumerate(lines):
        if line.endswith(b' ' + suffix):
            start = base + 4 * (row * 96 + len(line) - len(suffix)) + 1
            foreground = machine.memory[start:start + 4 * len(suffix):4]
            return foreground[:2] == b'\x1f' * 2 and foreground[-7:] == b'\x1c' * 7
    return False

def console_has_cursor(machine, lines, line, column):
    if machine.screen.get(0) != 1:
        return False
    for row, visible in enumerate(lines):
        if visible == line:
            color = machine.screen[1] + 4 * (row * 96 + column) + 1
            return machine.memory[color:color + 2] == b'\x00\xff'
    return False


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image', type=Path)
    parser.add_argument('--persistent-image', type=Path,
                        help='persistent storage image for a bootloader')
    parser.add_argument('--max-steps', type=int, default=300_000_000)
    parser.add_argument('--ram-mib', type=ram_mib, default=RAM_SIZE,
                        help='installed RAM in MiB, matching CONFIG_SYMPHONY_RAM_MIB')
    parser.add_argument('--ready-line', default='Symphony /init OK',
                        help='exact console line to wait for before typing')
    parser.add_argument('--process', action='store_true', help='also require child exec and wait markers')
    parser.add_argument('--signals', action='store_true', help='also require the signal handling marker')
    parser.add_argument('--tls', action='store_true', help='also require the TLS handling marker')
    parser.add_argument('--shell', action='store_true',
                        help='wait for ash and test echo, uname and an external BusyBox command')
    parser.add_argument('--check-ls', action='store_true',
                        help='also list /bin and check its applet symlinks')
    parser.add_argument('--check-color', action='store_true',
                        help='also verify the ASCII32 foreground colors from ls')
    parser.add_argument('--check-editing', action='store_true',
                        help='check left/right editing and default ls colors on ASCII32')
    parser.add_argument('--check-tools', action='store_true',
                        help='exercise the file utilities and /proc instead of the basic commands')
    args = parser.parse_args()
    if args.max_steps <= 0:
        parser.error('--max-steps must be positive')
    check_ls = args.check_ls or args.check_color or args.check_editing
    if check_ls and not args.shell:
        parser.error('--check-ls and --check-color require --shell')
    if args.check_tools and (not args.shell or check_ls):
        parser.error('--check-tools requires --shell and runs a separate command sequence')

    _, _, isa = read_isa(ROOT / 'isa/spec.irq.isa')
    program = Program(args.image.read_bytes(), {}, {}, isa)
    persistent = bytearray(args.persistent_image.read_bytes()) if args.persistent_image else None
    machine = Machine(program, irq=True, time_ns=lambda step: step * 100,
                      ram_size=args.ram_mib, persistent=persistent)
    sent = False
    entered_at = None
    echo_steps = None
    editing_stage = 0
    shell_commands_sent = False
    last_lines = []
    error = None
    while machine.steps < args.max_steps:
        try:
            batch = 512 if args.shell and sent and echo_steps is None else 500_000
            machine.run(min(batch, args.max_steps - machine.steps))
        except ValueError as exc:
            error = str(exc)
        lines = console_lines(machine)
        if lines != last_lines:
            print(f'[{machine.steps:,} steps]', flush=True)
            for line in lines:
                if line:
                    print(line.decode('ascii', 'replace'), flush=True)
            last_lines = lines
        elif machine.steps % 20_000_000 == 0:
            print(f'[{machine.steps:,} steps, PC={machine.pc:#x}]', flush=True)
        if any(b'Kernel panic' in line for line in lines):
            error = error or 'kernel panic'
        if error:
            break
        ready = (b'#' if args.shell else args.ready_line.encode()) in lines
        if args.process:
            ready = ready and all(marker in lines for marker in (
                b'Symphony exec OK', b'Symphony process OK', b'Symphony preemption OK',
            ))
        if args.signals:
            ready = ready and b'Symphony signal OK' in lines
        if args.tls:
            ready = ready and b'Symphony TLS OK' in lines
        if not sent and ready:
            if args.check_editing:
                command = b'echo ac'
            else:
                command = b'echo a' if args.shell else b'xy\n'
            machine.keyboard.extend(0x100 | byte for byte in command)
            sent = True
            if args.shell:
                print(f'Ash prompt visible by {machine.steps:,} steps.', flush=True)
        if args.shell:
            if sent and args.check_editing:
                if editing_stage == 0 and console_has_cursor(machine, lines, b'# echo ac', 9):
                    machine.keyboard.append(0x104)
                    editing_stage = 1
                elif editing_stage == 1 and console_has_cursor(machine, lines, b'# echo ac', 8):
                    machine.keyboard.append(0x102)
                    editing_stage = 2
                elif editing_stage == 2 and console_has_cursor(machine, lines, b'# echo ac', 9):
                    machine.keyboard.extend((0x104, 0x100 | ord('b')))
                    editing_stage = 3
            input_line = b'# echo abc' if args.check_editing else b'# echo a'
            echo_output = b'abc' if args.check_editing else b'a'
            if sent and entered_at is None and input_line in lines:
                entered_at = machine.steps
                machine.keyboard.append(0x100 | ord('\n'))
            if entered_at is not None and echo_steps is None and echo_output in lines:
                echo_steps = machine.steps - entered_at
                print(f'echo {echo_output.decode()} visible within {echo_steps:,} steps of pressing Enter.',
                      flush=True)
            if echo_steps is not None and not shell_commands_sent and b'#' in lines:
                if args.check_tools:
                    command = (
                        b'mkdir /tmp/check && echo tools > /tmp/check/source'
                        b' && cp /tmp/check/source /tmp/check/copy'
                        b' && ln -s copy /tmp/check/link && ls -l /tmp/check && wc -c /tmp/check/link'
                        b' && ps && uptime && echo tools-ok\n'
                    )
                else:
                    command = b'/bin/busybox echo symphony-child-ok; uname -a'
                    if args.check_color:
                        command += b'; ls --color=always -l /bin'
                    elif check_ls:
                        command += b'; ls -l /bin'
                    command += b'\n'
                machine.keyboard.extend(0x100 | byte for byte in command)
                shell_commands_sent = True
            uname_output = any(line.startswith(b'Linux ') and
                               not line.startswith(b'Linux version ') for line in lines)
            child_output = any(line in (b'symphony-child-ok', b'# symphony-child-ok')
                               for line in lines)
            passed = echo_steps is not None and child_output and uname_output
            if args.check_tools:
                passed = (echo_steps is not None and b'tools-ok' in lines
                          and any(line.endswith(b' link -> copy') for line in lines)
                          and any(line.split() == [b'6', b'/tmp/check/link'] for line in lines)
                          and any(line.split()[:1] == [b'1'] for line in lines)
                          and any(b'load average:' in line for line in lines))
            if check_ls:
                passed = passed and all(any(line.endswith(b' ' + link) for line in lines)
                                        for link in (b'ls -> busybox', b'uname -> busybox'))
            if args.check_color or args.check_editing:
                passed = passed and console_has_colored_ls_link(machine, lines)
        else:
            passed = lines.count(b'xy') >= 2
        if sent and passed:
            check = 'Shell console and child process' if args.shell else 'Init console round trip'
            if check_ls:
                check += ' and directory listing'
            if args.check_color:
                check += ' with ASCII32 colors'
            if args.check_editing:
                check += ' with cursor editing and automatic colors'
            if args.check_tools:
                check = 'Shell, file utilities and /proc'
            print(f'{check} passed at {machine.steps:,} steps.')
            return 0

    state = f'steps={machine.steps:,}, PC={machine.pc:#x}, SP={machine.registers[14]:#x}'
    if args.shell:
        pending = 'waiting for shell command output' if sent else 'waiting for ash prompt'
    else:
        pending = 'waiting for keyboard round trip' if sent else 'waiting for /init'
    message = error or pending
    print(f'{message} ({state})', file=sys.stderr)
    return 1


if __name__ == '__main__':
    sys.exit(main())
