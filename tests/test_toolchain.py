#!/usr/bin/env python3
"""Compile real C / typed LLVM IR, assemble, then execute machine words."""
import argparse
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from symphony_machine import assemble, Machine

parser = argparse.ArgumentParser()
parser.add_argument('--backend', type=Path, default=ROOT / 'build/llvm2symphony')
args, remaining = parser.parse_known_args()
sys.argv = [sys.argv[0]] + remaining
BACKEND = args.backend.resolve()
LAYOUT = 'target datalayout = "E-p:32:32-i64:64-n32-S64"\n'

def load_bflt(image, base):
    _, _, entry, _, data_end, _, _, reloc, _, _, _ = struct.unpack_from('>4s10I', image)
    gate = assemble('@112\njmp r11\n', ROOT / 'isa/spec.irq.isa')
    machine = Machine(gate, irq=True)
    machine.memory[base:base + data_end - entry] = image[entry:data_end]
    for (offset,) in struct.iter_unpack('>I', image[reloc:]):
        address = base + offset
        machine.write(address, base + machine.read(address, 4), 4)
    stack = 0x800000
    machine.write(stack, 1, 4)
    machine.write(stack + 4, stack + 16, 4)
    machine.memory[stack + 16:stack + 22] = b'/init\0'
    machine.registers[14] = stack
    machine.pc = base
    return machine

def start_bflt_tls(machine, test):
    block = 0x780000
    result = machine.run(1000, breakpoints=(0x100,))
    test.assertEqual((result.reason, machine.cause), ('breakpoint', 3))
    number, base, size, protection, flags, fd, offset = machine.registers[1:8]
    test.assertEqual((number, base, protection, flags, fd, offset),
                     (222, 0, 3, 0x22, 0xffffffff, 0))
    test.assertGreater(size, 0)
    test.assertLessEqual(size, 4096)
    machine.registers[1] = block
    machine.pc = machine._return_irq()
    result = machine.run(2000, breakpoints=(0x100,))
    test.assertEqual((result.reason, machine.cause), ('breakpoint', 3))
    test.assertEqual(machine.registers[1:3], [244, block])
    machine.registers[9] = block
    machine.registers[1] = 0
    machine.pc = machine._return_irq()

class ToolchainTests(unittest.TestCase):
    def test_linux_clone_uses_separate_child_stack(self):
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / 'clone.c'
            output = Path(tmp) / 'clone'
            source.write_text('''
#include "symphony_linux.h"
static char child_stack[1024] __attribute__((aligned(8)));
static int token = 42;
static int child(void *arg)
{
    volatile int value = *(int *)arg;
    unsigned long address = (unsigned long)&value;
    return address >= (unsigned long)child_stack &&
           address < (unsigned long)(child_stack + sizeof(child_stack)) ? value : 1;
}
int main(void)
{
    return symphony_linux_clone(child, child_stack + sizeof(child_stack),
                               0x4111, &token, 0, 0, 0) == 17 ? 42 : 2;
}
''')
            command = [
                sys.executable, str(ROOT / 'tools/symphony-cc'), str(source),
                '-O2', '--linux-bflt', '--data-base', '4096',
                '--backend', str(BACKEND), '-o', str(output),
            ]
            result = subprocess.run(command, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            image = output.read_bytes()
            for child in (False, True):
                with self.subTest(child=child):
                    machine = load_bflt(image, 0x20040)
                    result = machine.run(1000, breakpoints=(0x100,))
                    self.assertEqual((result.reason, machine.cause), ('breakpoint', 3))
                    self.assertEqual(machine.registers[1:3], [220, 0x4111])
                    child_stack = machine.registers[3]
                    self.assertNotEqual(child_stack, machine.registers[14])
                    if child:
                        machine.registers[14] = child_stack
                    machine.registers[1] = 0 if child else 17
                    machine.pc = machine._return_irq()
                    result = machine.run(1000, breakpoints=(0x100,))
                    self.assertEqual((result.reason, machine.cause), ('breakpoint', 3))
                    self.assertEqual(machine.registers[1:3], [93 if child else 94, 42])

    def test_linux_bflt_relocates_c_init_at_multiple_addresses(self):
        with tempfile.TemporaryDirectory() as tmp:
            output = Path(tmp) / 'init'
            command = [
                sys.executable, str(ROOT / 'tools/symphony-cc'),
                str(ROOT / 'ports/linux/init-probe.c'), '-O1', '--linux-bflt',
                '--data-base', '16384', '--backend', str(BACKEND), '-o', str(output),
            ]
            result = subprocess.run(command, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            image = output.read_bytes()
            magic, version, entry, data, bss, end, _, reloc, count, flags, _ = (
                struct.unpack_from('>4s10I', image)
            )
            self.assertEqual((magic, version, entry, flags), (b'bFLT', 4, 64, 1))
            self.assertEqual((bss % 4, data % 32, bss), (0, 0, reloc))
            self.assertGreaterEqual(count, 2)
            self.assertEqual(len(image), reloc + count * 4)
            self.assertGreater(end, bss)
            for base in (0x20040, 0x56040):
                with self.subTest(base=base):
                    machine = load_bflt(image, base)
                    start_bflt_tls(machine, self)
                    result = machine.run(1000, breakpoints=(0x100,))
                    self.assertEqual((result.reason, machine.cause), ('breakpoint', 3))
                    call, fd, address, size = machine.registers[1:5]
                    self.assertEqual((call, fd, size), (64, 1, 18))
                    self.assertEqual(machine.memory[address:address + size], b'Symphony /init OK\n')

    def test_linux_bflt_narrow_address_expression_uses_load_base(self):
        with tempfile.TemporaryDirectory() as tmp:
            ir = Path(tmp) / 'input.ll'
            asm = Path(tmp) / 'program.asm'
            binary = Path(tmp) / 'program.bin'
            output = Path(tmp) / 'program'
            ir.write_text(LAYOUT + '''
@table = global i8 5
define i32 @main() {
  %value = zext i8 sub (i8 1, i8 ptrtoint (ptr @table to i8)) to i32
  ret i32 %value
}
''')
            result = subprocess.run([
                str(BACKEND), str(ir), '--flat-user', '--flat-external-tls',
                '--data-base', '4096', '-o', str(asm),
            ], text=True, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            binary.write_bytes(assemble(asm.read_text(), ROOT / 'isa/spec.irq.isa').image)
            subprocess.run([
                sys.executable, str(ROOT / 'ports/linux/pack-flat.py'), str(binary),
                str(output), '--layout', str(asm),
            ], check=True)
            for base in (0x20040, 0x56080):
                with self.subTest(base=base):
                    machine = load_bflt(output.read_bytes(), base)
                    result = machine.run(1000, breakpoints=(0x100,))
                    self.assertEqual((result.reason, machine.cause), ('breakpoint', 3))
                    self.assertEqual(machine.registers[1:3], [94, (1 - base) & 255])

    def test_linux_zero_initialized_tls_links_across_units(self):
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / 'main.c'
            tls = Path(tmp) / 'tls.c'
            output = Path(tmp) / 'program'
            source.write_text('''
#include "symphony_linux.h"
extern _Thread_local volatile int counter;
int main(void)
{
    if (counter || symphony_linux_tls_template() || symphony_linux_tls_data_size())
        return 1;
    counter = 42;
    return counter;
}
''')
            tls.write_text('_Thread_local volatile int counter;')
            command = [
                sys.executable, str(ROOT / 'tools/symphony-cc'), str(source), str(tls),
                '-O2', '--linux-bflt', '--data-base', '4096',
                '--backend', str(BACKEND), '-o', str(output),
            ]
            result = subprocess.run(command, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            machine = load_bflt(output.read_bytes(), 0x20040)
            start_bflt_tls(machine, self)
            result = machine.run(1000, breakpoints=(0x100,))
            self.assertEqual((result.reason, machine.cause), ('breakpoint', 3))
            self.assertEqual(machine.registers[1:3], [94, 42])

    def test_linux_nonlocal_jump_restores_call_context(self):
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / 'jump.c'
            output = Path(tmp) / 'jump'
            source.write_text('''
#include "symphony_linux.h"
static symphony_linux_jmp_buf target;
static volatile int observed = 37;
static __attribute__((noinline, noreturn)) void nested(int depth)
{
    volatile int local = depth;
    if (local)
        nested(local - 1);
    symphony_linux_longjmp(target, 0);
}
int main(void)
{
    int before = observed;
    int result = symphony_linux_setjmp(target);
    if (!result) {
        observed = 0;
        nested(3);
    }
    return result + before + 4;
}
''')
            for optimization in ('0', '2'):
                with self.subTest(optimization=optimization):
                    command = [
                        sys.executable, str(ROOT / 'tools/symphony-cc'),
                        str(source), '-O' + optimization, '--linux-bflt', '--data-base', '4096',
                        '--backend', str(BACKEND), '-o', str(output),
                    ]
                    result = subprocess.run(command, capture_output=True, text=True)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    machine = load_bflt(output.read_bytes(), 0x20040)
                    result = machine.run(2000, breakpoints=(0x100,))
                    self.assertEqual((result.reason, machine.cause), ('breakpoint', 3))
                    self.assertEqual(machine.registers[1:3], [94, 42])

    def c(self, body, expected, *, outputs=(), opts=('0', '1'), inputs=(), keys=(), includes=()):
        for opt in opts:
            with self.subTest(opt=opt), tempfile.TemporaryDirectory() as tmp:
                source = Path(tmp) / 'test.c'; asm = Path(tmp) / 'test.asm'
                source.write_text('#include "symphony.h"\n' + body)
                command = [sys.executable, str(ROOT/'tools/symphony-cc'), str(source),
                           '-o', str(asm), '-O'+opt, '--backend', str(BACKEND)]
                for include in includes:
                    command.extend(['-I', str(include)])
                p = subprocess.run(command, capture_output=True, text=True)
                self.assertEqual(p.returncode, 0, p.stderr)
                machine = Machine(assemble(asm.read_text()), inputs=inputs, keyboard=keys)
                result = machine.run(2_000_000)
                self.assertEqual(result.reason, 'breakpoint')
                self.assertEqual(result.exit_code, expected & 0xffffffff)
                self.assertEqual(machine.outputs, list(outputs))
                self.assertEqual(machine.registers[14], 0x1000000, 'SP must restore after main')
                self.assertEqual(machine.registers[13], 0, 'frame pointer must restore')

    def ir(self, source, expected, *, backend_options=()):
        with tempfile.TemporaryDirectory() as tmp:
            ir = Path(tmp)/'test.ll'; asm=Path(tmp)/'test.asm'
            ir.write_text(LAYOUT+source)
            p=subprocess.run([str(BACKEND),str(ir),'-o',str(asm),*backend_options],capture_output=True,text=True)
            self.assertEqual(p.returncode,0,p.stderr)
            m=Machine(assemble(asm.read_text()));result=m.run(2_000_000)
            self.assertEqual(result.reason,'breakpoint')
            self.assertEqual(result.exit_code,expected&0xffffffff)
            return asm.read_text(), m.program

    def rejects(self, source, message):
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/'bad.ll';output=Path(tmp)/'bad.asm'
            path.write_text(source)
            p=subprocess.run([str(BACKEND),str(path),'-o',str(output)],capture_output=True,text=True)
            self.assertNotEqual(p.returncode,0)
            self.assertIn(message,p.stderr)
            self.assertFalse(output.exists(), 'failed compilation must not leave partial assembly')

    def test_native_boot_with_trap_and_timer(self):
        with tempfile.TemporaryDirectory() as tmp:
            compiled = Path(tmp) / 'native_boot_c.asm'
            subprocess.run([sys.executable, str(ROOT / 'tools/symphony-cc'),
                            str(ROOT / 'examples/native_boot.c'), '--backend', str(BACKEND),
                            '--code-base', '0x300', '--stack-top', '0x3000',
                            '--data-base', '0x2000', '--clear-bss', '-o', str(compiled)], check=True)
            startup = (ROOT / 'asm/native_boot.asm').read_text()
            compiled_source = compiled.read_text()
            program = assemble(startup + '\n' + compiled_source, ROOT / 'isa/spec.irq.isa')
            machine = Machine(program, irq=True, time_ns=lambda step: step * 20_000)
            machine.memory[0x1000:0x1f00] = b'X' * (96 * 40)
            bss_start = int(compiled_source.split('; __sym_bss_start = ')[1].splitlines()[0])
            bss_end = int(compiled_source.split('; __sym_bss_end = ')[1].splitlines()[0])
            self.assertLess(bss_start, bss_end)
            self.assertEqual(len(program.image), bss_start)
            machine.memory[bss_start:bss_end + 1] = b'X' * (bss_end - bss_start + 1)
            syscall = program.symbols['boot_syscall']
            self.assertEqual(machine.run(50000, breakpoints=[syscall]).reason, 'breakpoint')
            self.assertEqual(machine.memory[bss_start:bss_end], bytes(bss_end - bss_start))
            self.assertEqual(machine.memory[bss_end], ord('X'))
            self.assertEqual(machine.read(0x2000, 4), 0x53590000)
            before = machine.registers.copy()
            # Stop immediately after iret, before the wrapper's ret clobbers registers.
            self.assertEqual(machine.run(1000, breakpoints=[syscall + 4]).reason, 'breakpoint')
            self.assertEqual(machine.registers[1], 1)
            self.assertEqual(machine.registers[2:], before[2:])
            frame = [machine.read(addr, 4) for addr in range(0x3fc0, 0x4000, 4)]
            self.assertEqual(frame, [before[14], syscall + 4, before[15], *before[13:1:-1], 1])
            self.assertEqual(machine.memory[0x1000:0x1004], b'CK-\0')
            result = machine.run(3000)
            self.assertEqual((result.reason, result.exit_code), ('breakpoint', 0))
            self.assertEqual(machine.memory[0x1000:0x1004], b'CKT\0')
            self.assertEqual(machine.memory[0x1004:0x1f00], bytes(96 * 40 - 4))
            self.assertEqual(machine.registers[14], 0x3000)
            self.assertEqual(machine.inactive_sp, 0x4000)
            self.assertFalse(machine.timer_pending)
            self.assertFalse(machine.in_irq)

    def test_context_switch_resumes_two_compiled_kernel_stacks(self):
        self.c('''
#include <asm/entry.h>
extern unsigned long symphony_switch_context(unsigned long *, unsigned long, unsigned long);
static unsigned long stack_a, stack_b;
static unsigned long task_stack[64] __attribute__((aligned(8)));
static volatile unsigned long trace;

static void task_b(unsigned long previous)
{
    unsigned long kept = symphony_in();
    trace = previous;
    unsigned long resumed_by = symphony_switch_context(&stack_b, stack_a, 2);
    trace = trace * 100 + resumed_by + kept;
    symphony_switch_context(&stack_b, stack_a, 3);
    for (;;)
        ;
}

int main(void)
{
    stack_b = symphony_initial_ksp(task_stack + 64, (unsigned long)task_b);
    unsigned long kept = symphony_in();
    if (symphony_switch_context(&stack_a, stack_b, 1) != 2 || trace != 1)
        return 1;
    if (symphony_switch_context(&stack_a, stack_b, 11) != 3 || trace != 134)
        return 2;
    return kept == 17 ? 0 : 3;
}''', 0, inputs=(17, 23), includes=(ROOT / 'ports/linux/arch/symphony/include',))

    def test_variadic_abi_word_pairs_va_copy_and_spilled_named_args(self):
        self.c('''
#include <stdarg.h>

static __attribute__((noinline)) int common(int marker, ...)
{
    va_list list, copy;
    va_start(list, marker);
    int first = va_arg(list, int);
    va_copy(copy, list);
    long long wide = va_arg(list, long long);
    int last = va_arg(list, int);
    long long copied = va_arg(copy, long long);
    va_end(copy);
    va_end(list);
    return marker == 3 && first == -7 && wide == 4294967338LL &&
           last == 11 && copied == wide;
}

static __attribute__((noinline)) int spilled(int a, int b, int c, int d,
                                            int e, int f, int g, ...)
{
    va_list list;
    va_start(list, g);
    long long wide = va_arg(list, long long);
    int after = va_arg(list, int);
    va_end(list);
    return a+b+c+d+e+f+g == 28 && wide == -4294967338LL && after == 9;
}

static int (*volatile through_pointer)(int, ...) = common;

int main(void)
{
    return through_pointer(3, -7, 4294967338LL, 11) &&
           spilled(1, 2, 3, 4, 5, 6, 7, -4294967338LL, 9) ? 42 : 0;
}''', 42)

    def test_variadic_cursor_forwarded_by_value(self):
        self.c('''
#include <stdarg.h>

static __attribute__((noinline)) int consume(va_list cursor)
{
    int first = va_arg(cursor, int);
    unsigned long long second = va_arg(cursor, unsigned long long);
    const char *suffix = va_arg(cursor, const char *);
    return first == -9 && second == 0x800000000000002aULL && suffix[0] == 'K';
}

static __attribute__((noinline)) int forward(int first, ...)
{
    va_list cursor;
    va_start(cursor, first);
    int result = consume(cursor);
    va_end(cursor);
    return result ? first : 0;
}

int main(void)
{
    return forward(42, -9, 0x800000000000002aULL, "K");
}''', 42)

    def test_linux_timer_periodic_reload_tracks_fractional_ticks(self):
        checks = []
        for hz in (100, 250, 300):
            ticks, phase = divmod(1000 * 1_000_000_000, hz << 20)
            checks.append(f'check({hz}UL, {ticks}UL, {phase}UL)')
        self.c('''
#include <asm/timer.h>

static int check(unsigned long hz, unsigned long expected_ticks,
                 unsigned long expected_phase)
{
    unsigned long phase = 0, total = 0;
    for (unsigned int i = 0; i < 1000; ++i) {
        unsigned long ticks = symphony_periodic_ticks(&phase, hz);
        if (!ticks)
            return 0;
        total += ticks;
    }
    return total == expected_ticks && phase == expected_phase;
}

int main(void)
{
    return ''' + ' && '.join(checks) + ''' ? 42 : 0;
}
''', 42, includes=(ROOT / 'ports/linux/arch/symphony/include',))

    def test_linux_tty_keyboard_bytes_match_localized_events(self):
        self.c(r'''
#include <asm/keyboard.h>

int main(void)
{
    unsigned int shift = 0;
    const unsigned char expected[] = { 'a', 0, 0, 'A', '?', 0, '/', '\n', 127, '\t', 0 };
    for (unsigned int i = 0; i < sizeof(expected); ++i)
        if (symphony_tty_key(symphony_keyboard(), &shift) != expected[i])
            return i + 1;
    return shift ? 100 : 42;
}''', 42, keys=(0x161, 0x61, 0x110, 0x161, 0x12f, 0x10, 0x12f,
              0x10a, 0x10d, 0x109, 0x103),
               includes=(ROOT / 'ports/linux/arch/symphony/include',))

    def test_early_console_wrap_and_scroll_stay_in_framebuffer(self):
        self.c(r'''
#include <asm/text_console.h>

static unsigned char cells[SYMPHONY_TEXT_BYTES + 2];
static char full_line[SYMPHONY_TEXT_WIDTH];

int main(void)
{
    struct symphony_text_console text = { cells + 1, 0, 0 };
    cells[0] = 'L';
    cells[sizeof(cells) - 1] = 'R';
    for (unsigned int i = 0; i < sizeof(full_line); ++i)
        full_line[i] = 'A';
    symphony_text_write(&text, full_line, sizeof(full_line));
    symphony_text_write(&text, "\nBC\rD", 5);
    if (text.row != 1 || text.cells[SYMPHONY_TEXT_WIDTH - 1] != 'A')
        return 1;
    for (unsigned int i = 0; i < SYMPHONY_TEXT_HEIGHT - 2; ++i)
        symphony_text_write(&text, "\n", 1);
    symphony_text_write(&text, "\nZ", 2);
    unsigned int last_row = SYMPHONY_TEXT_BYTES - SYMPHONY_TEXT_WIDTH;
    symphony_text_write(&text, "W\b \b", 4);
    return text.row == SYMPHONY_TEXT_HEIGHT - 1 &&
           text.cells[0] == 'D' && text.cells[1] == 'C' &&
           text.cells[last_row] == 'Z' && text.cells[last_row + 1] == ' ' &&
           text.column == 1 &&
           cells[0] == 'L' && cells[sizeof(cells) - 1] == 'R' ? 42 : 0;
}
''', 42, includes=(ROOT / 'ports/linux/arch/symphony/include',))

    def test_ascii32_console_colors_survive_write_boundaries_and_scroll(self):
        self.c(r'''
#define CONFIG_SYMPHONY_CONSOLE_ASCII32 1
#include <asm/text_console.h>

static symphony_text_cell cells[SYMPHONY_TEXT_CELLS + 2];

int main(void)
{
    struct symphony_text_console text;
    cells[0] = 1;
    cells[SYMPHONY_TEXT_CELLS + 1] = 2;
    symphony_text_init(&text, cells + 1);
    if (SYMPHONY_TEXT_BYTES != 15360 || text.cells[0] != 0x2000ff00 ||
        text.cells[1] != 0x20ff0000)
        return 1;
    symphony_text_write(&text, "\n\033", 2);
    symphony_text_write(&text, "[1;3", 4);
    symphony_text_write(&text, "4mB\033[mW", 7);
    symphony_text_write(&text, "\033[31;47mR", 9);
    symphony_text_write(&text, "\033[7mI\033[0m", 9);
    for (unsigned int i = 0; i < SYMPHONY_TEXT_HEIGHT - 1; ++i)
        symphony_text_write(&text, "\n", 1);
    return text.cells[0] == 0x424b0000 && text.cells[1] == 0x57ff0000 &&
           text.cells[2] == 0x52a0b600 && text.cells[3] == 0x49b6a000 &&
           text.cells[SYMPHONY_TEXT_CELLS - 1] == 0x20ff0000 &&
           cells[0] == 1 && cells[SYMPHONY_TEXT_CELLS + 1] == 2 ? 42 : 3;
}
''', 42, includes=(ROOT / 'ports/linux/arch/symphony/include',))

    def test_ascii32_cursor_moves_and_restores_cell(self):
        self.c(r'''
#define CONFIG_SYMPHONY_CONSOLE_ASCII32 1
#include <asm/text_console.h>
static symphony_text_cell cells[SYMPHONY_TEXT_CELLS];
int main(void)
{
    struct symphony_text_console text;
    symphony_text_init(&text, cells);
    symphony_text_write(&text, "ab", 2);
    symphony_text_write(&text, "\033[", 2);
    symphony_text_write(&text, "D", 1);
    if (cells[1] != 0x6200ff00 || cells[2] != 0x20ff0000)
        return 1;
    symphony_text_write(&text, "\033[C", 3);
    return cells[1] == 0x62ff0000 && cells[2] == 0x2000ff00 ? 42 : 2;
}
''', 42, includes=(ROOT / 'ports/linux/arch/symphony/include',))

    def test_native_linux_user_return_restores_registers_and_stacks(self):
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / 'user.ll'
            output = Path(tmp) / 'kernel.asm'
            source.write_text(LAYOUT + '''
@frame = global { i32, ptr, i32, [13 x i32], i32, i32 } {
  i32 36864, ptr inttoptr (i32 2048 to ptr), i32 5,
  [13 x i32] [i32 13, i32 12, i32 11, i32 10, i32 9, i32 8, i32 7,
              i32 6, i32 5, i32 4, i32 3, i32 2, i32 1],
  i32 1, i32 0
}, align 8
declare void @symphony_return_to_user(ptr) noreturn
declare i32 @symphony_keyboard()
define void @dispatch(ptr %frame, i32 %cause) {
  %syscall = icmp eq i32 %cause, 3
  br i1 %syscall, label %answer, label %check_keyboard
answer:
  %r1 = getelementptr i32, ptr %frame, i32 15
  store i32 42, ptr %r1
  br label %done
check_keyboard:
  %keyboard = icmp eq i32 %cause, 2
  br i1 %keyboard, label %ack, label %done
ack:
  %key = call i32 @symphony_keyboard()
  br label %done
done:
  ret void
}
define void @main() {
  call void @symphony_return_to_user(ptr @frame)
  unreachable
}
''')
            subprocess.run([str(BACKEND), str(source), '-o', str(output),
                            '--code-base=0x1000', '--user-return-vector=0x80',
                            '--exception-handler=dispatch'], check=True)
            prefix = (ROOT / 'ports/linux/arch/symphony/kernel/boot.asm').read_text()
            user_code = '''
@2048
user:
    mov r1, 64
    trap
user_resumed:
    jmp user_resumed
'''
            program = assemble(prefix + user_code + output.read_text(), ROOT / 'isa/spec.irq.isa')
            user = program.symbols['user']
            resumed = program.symbols['user_resumed']
            handler = next(address for name, address in program.symbols.items()
                           if name.startswith('__sym_fn_dispatch_'))

            class LatchedInterruptMask(Machine):
                def _enter_irq(self, cause, next_pc):
                    vector = super()._enter_irq(cause, next_pc)
                    # The interrupt latch blocks nesting even with IE readable.
                    if cause in (1, 2):
                        self.status |= self.saved_ie
                    return vector

            for machine_type in (Machine, LatchedInterruptMask):
                with self.subTest(machine=machine_type.__name__):
                    machine = machine_type(program, irq=True)
                    self.assertEqual(machine.run(2000, breakpoints=[user]).reason, 'breakpoint')
                    self.assertEqual(machine.pc, user)
                    self.assertEqual(machine.registers[1:14], list(range(1, 14)))
                    self.assertEqual(machine.registers[14:], [0x9000, 5])
                    self.assertEqual(machine.inactive_sp, 0x10000 + 72)
                    self.assertEqual(machine.status, 3)
                    self.assertFalse(machine.in_irq)
                    self.assertEqual(machine.run(2000, breakpoints=[handler]).reason, 'breakpoint')
                    self.assertFalse(machine.in_irq)
                    self.assertEqual(machine.status, 1)
                    self.assertEqual(machine.registers[1:3], [0x10000, 3])
                    self.assertEqual(machine.registers[14], 0x10000 - 4)
                    # An IRQ during the C syscall handler must use its active kernel SP.
                    machine.keyboard.append(0x142)
                    machine.step()
                    self.assertEqual((machine.pc, machine.cause), (0x100, 2))
                    self.assertFalse(machine.use_ksp)
                    self.assertEqual(machine.run(2000, breakpoints=[handler]).reason, 'breakpoint')
                    self.assertTrue(machine.in_irq)
                    self.assertEqual(machine.status, 0)
                    self.assertEqual(machine.registers[2], 2)
                    self.assertEqual(machine.read(machine.registers[1] + 64, 4), 0)
                    self.assertEqual(machine.run(2000, breakpoints=[resumed]).reason, 'breakpoint')
                    self.assertFalse(machine.keyboard)
                    self.assertEqual(machine.registers[1:14], [42, *range(2, 14)])
                    self.assertEqual(machine.registers[14:], [0x9000, 5])
                    machine.keyboard.append(0x141)
                    machine.step()
                    self.assertEqual((machine.pc, machine.cause), (0x100, 2))
                    self.assertEqual(machine.registers[14], 0x10000 + 72)
                    self.assertEqual(machine.run(2000, breakpoints=[handler]).reason, 'breakpoint')
                    self.assertTrue(machine.in_irq)
                    self.assertEqual(machine.status, 2)
                    self.assertEqual(machine.registers[1:3], [0x10000, 2])
                    self.assertEqual(machine.run(2000, breakpoints=[resumed]).reason, 'breakpoint')
                    self.assertFalse(machine.in_irq)
                    self.assertEqual(machine.status, 3)
                    self.assertEqual(machine.registers[1:14], [42, *range(2, 14)])

    def test_recursive_nested_calls(self):
        self.c('''__attribute__((noinline)) int fact(int n) {return n<2?1:n*fact(n-1);}
int main(void){int r=fact(6)+fact(4);symphony_out(r);return r;}''',744,outputs=[744])

    def test_kernel_compiler_barrier(self):
        self.c('''static volatile int value;
int main(void) {
    value = 42;
    __asm__ __volatile__("" ::: "memory");
    return value;
}''', 42)

    def test_llvm_used_lists_keep_symbols_without_emitting_tables(self):
        assembly, program = self.ir('''
@kept_data = internal global i32 305419896
@llvm.used = appending global [1 x ptr] [ptr @kept_function], section "llvm.metadata"
@llvm.compiler.used = appending global [1 x ptr] [ptr @kept_data], section "llvm.metadata"

define internal void @kept_function() {
  ret void
}
define internal void @unused_function() {
  ret void
}
define i32 @main() {
  ret i32 0
}''', 0)
        self.assertTrue(any(name.startswith('__sym_fn_kept_function_') for name in program.symbols))
        self.assertFalse(any(name.startswith('__sym_fn_unused_function_') for name in program.symbols))
        self.assertEqual(program.image[0x10000:], bytes.fromhex('12 34 56 78'))
        self.assertNotIn('llvm.used', assembly)
        self.assertNotIn('llvm.compiler.used', assembly)

    def test_function_and_data_aliases(self):
        self.ir('''
@values = global [2 x i32] [i32 11, i32 20]
@second = alias i32, getelementptr ([2 x i32], ptr @values, i32 0, i32 1)
@callee = alias i32 (i32), ptr @bump
@table = global ptr @callee

define i32 @bump(i32 %n) {
  %result = add i32 %n, 1
  ret i32 %result
}
define i32 @main() {
  %n = load i32, ptr @second
  %a = call i32 @callee(i32 %n)
  %address = load volatile ptr, ptr @table
  %b = call i32 %address(i32 %a)
  ret i32 %b
}''', 22)

    def test_section_bounds_keep_records_contiguous_and_out_of_bss(self):
        source = '''
@__start_records = external constant [0 x i32], align 4
@__stop_records = external constant [0 x i32], align 4
@first = internal constant i32 11, section "records", align 4
@unrelated = global i32 99
@zero_record = internal constant i32 0, section "records", align 4
@last = internal constant i32 31, section "records", align 4

define i32 @main() {
  %first = load i32, ptr @__start_records
  %last_ptr = getelementptr i32, ptr @__stop_records, i32 -1
  %last = load i32, ptr %last_ptr
  %start = ptrtoint ptr @__start_records to i32
  %stop = ptrtoint ptr @__stop_records to i32
  %size = sub i32 %stop, %start
  %other = load volatile i32, ptr @unrelated
  %sum = add i32 %first, %last
  %result = add i32 %sum, %size
  ret i32 %result
}'''
        for section, options in [('records', ()),
                                 ('.init.setup', ('--section-bounds=.init.setup:__start_records:__stop_records',))]:
            with self.subTest(section=section):
                _, program = self.ir(source.replace('section "records"', f'section "{section}"'),
                                     54, backend_options=('--clear-bss', *options))
                self.assertEqual(program.image[0x10000:], bytes.fromhex(
                    '00 00 00 0b 00 00 00 00 00 00 00 1f 00 00 00 63'))

    def test_i64_initialized_storage_is_big_endian(self):
        _, program = self.ir('''
@records = global [2 x i64] [i64 81985529216486895, i64 -2]
define i32 @main() {
  %low_addr = getelementptr i8, ptr @records, i32 4
  %low = load volatile i32, ptr %low_addr
  ret i32 %low
}''', 0x89abcdef)
        self.assertEqual(program.image[0x10000:], bytes.fromhex(
            '01 23 45 67 89 ab cd ef ff ff ff ff ff ff ff fe'))

    def test_i64_load_store_add_sub_and_casts(self):
        _, program = self.ir('''
@counter = global i64 8589934591
@saved = global [3 x i64] zeroinitializer
define i32 @main() {
  %start = load volatile i64, ptr @counter
  %low = trunc i64 %start to i32
  %extended = zext i32 %low to i64
  %sum = add i64 %start, 2
  %difference = sub i64 %sum, 2
  %negative = sext i32 %low to i64
  store volatile i64 %sum, ptr @saved
  store volatile i64 %difference, ptr getelementptr ([3 x i64], ptr @saved, i32 0, i32 1)
  %wide = add i64 %negative, %extended
  store volatile i64 %wide, ptr getelementptr ([3 x i64], ptr @saved, i32 0, i32 2)
  %result = trunc i64 %sum to i32
  ret i32 %result
}''', 1)
        machine = Machine(program)
        self.assertEqual(machine.run(2000).exit_code, 1)
        self.assertEqual(machine.memory[0x10008:0x10020], bytes.fromhex(
            '00 00 00 02 00 00 00 01 00 00 00 01 ff ff ff ff '
            '00 00 00 00 ff ff ff fe'))

    def test_i64_shifts_across_word_boundary(self):
        pattern = 0xfedcba9876543210
        mask = (1 << 64) - 1
        signed = pattern - (1 << 64)
        cases = [(op, count, expected & mask)
                 for count in (0, 1, 31, 32, 33, 63)
                 for op, expected in (('shl', pattern << count),
                                      ('lshr', pattern >> count),
                                      ('ashr', signed >> count))]
        for dynamic in (False, True):
            with self.subTest(dynamic=dynamic):
                body = [f'@source = global i64 {pattern}',
                        f'@results = global [{len(cases)} x i64] zeroinitializer']
                if dynamic:
                    body.append('@counts = global [6 x i64] [i64 0, i64 1, i64 31, i64 32, i64 33, i64 63]')
                body.extend(['define i32 @main() {', '%value = load volatile i64, ptr @source'])
                for index, (op, count, _) in enumerate(cases):
                    amount = str(count)
                    if dynamic:
                        amount = f'%count{index}'
                        body.append(f'{amount} = load volatile i64, ptr getelementptr '
                                    f'([6 x i64], ptr @counts, i32 0, i32 {index // 3})')
                    body.append(f'%r{index} = {op} i64 %value, {amount}')
                    body.append(f'store volatile i64 %r{index}, ptr getelementptr '
                                f'([{len(cases)} x i64], ptr @results, i32 0, i32 {index})')
                body.extend(['ret i32 0', '}'])
                assembly, program = self.ir('\n'.join(body), 0)
                address = int(assembly.split('; results = ')[1].splitlines()[0])
                machine = Machine(program)
                self.assertEqual(machine.run(5000).reason, 'breakpoint')
                self.assertEqual(machine.memory[address:address + 8 * len(cases)],
                                 b''.join(value.to_bytes(8, 'big') for _, _, value in cases))

    def test_i64_multiply_matches_modulo_64_reference(self):
        assembly, program = self.ir('''
@operands = global [2 x i64] zeroinitializer
@product = global i64 0
define i32 @main() {
  %a = load volatile i64, ptr @operands
  %b = load volatile i64, ptr getelementptr ([2 x i64], ptr @operands, i32 0, i32 1)
  %result = mul i64 %a, %b
  store volatile i64 %result, ptr @product
  ret i32 0
}''', 0)
        address = int(assembly.split('; product = ')[1].splitlines()[0])
        for a, b in [(0, 0), (0xffffffff, 0xffffffff),
                     (0x123456789abcdef0, 0xfedcba9876543210),
                     (0xffffffffffffffff, 0xffffffffffffffff),
                     (1 << 63, 3), (1 << 32, 1 << 32)]:
            with self.subTest(a=a, b=b):
                machine = Machine(program)
                machine.memory[0x10000:0x10010] = a.to_bytes(8, 'big') + b.to_bytes(8, 'big')
                self.assertEqual(machine.run(2000).reason, 'breakpoint')
                self.assertEqual(machine.memory[address:address + 8],
                                 ((a * b) & ((1 << 64) - 1)).to_bytes(8, 'big'))

    def test_i64_divide_and_remainder(self):
        source = '''
@operands = global [2 x i64] [i64 10, i64 3]
@results = global [4 x i64] zeroinitializer
define i32 @main() {
  %a = load volatile i64, ptr @operands
  %b = load volatile i64, ptr getelementptr ([2 x i64], ptr @operands, i32 0, i32 1)
  %ud = udiv i64 %a, %b
  %ur = urem i64 %a, %b
  %sd = sdiv i64 %a, %b
  %sr = srem i64 %a, %b
  store volatile i64 %ud, ptr @results
  store volatile i64 %ur, ptr getelementptr ([4 x i64], ptr @results, i32 0, i32 1)
  store volatile i64 %sd, ptr getelementptr ([4 x i64], ptr @results, i32 0, i32 2)
  store volatile i64 %sr, ptr getelementptr ([4 x i64], ptr @results, i32 0, i32 3)
  ret i32 0
}'''
        mask = (1 << 64) - 1
        for base in (0x10000, 0x20000):
            assembly, program = self.ir(source, 0, backend_options=(f'--data-base={base}',))
            address = int(assembly.split('; results = ')[1].splitlines()[0])
            for a, b in [(10, 3), (0, 1), (-163, 11), (163, -11), (-163, -11),
                         (0xffffffffffffffff, 0x8000000000000001),
                         (0xfedcba9876543210, 0x123456789),
                         (-(1 << 63), 3), (1 << 32, 0xffffffff)]:
                with self.subTest(base=base, a=a, b=b):
                    ua, ub = a & mask, b & mask
                    sa, sb = ((value ^ (1 << 63)) - (1 << 63) for value in (ua, ub))
                    signed_q = abs(sa) // abs(sb)
                    if (sa < 0) != (sb < 0):
                        signed_q = -signed_q
                    expected = (ua // ub, ua % ub, signed_q, sa - signed_q * sb)
                    machine = Machine(program)
                    machine.memory[base:base + 16] = ua.to_bytes(8, 'big') + ub.to_bytes(8, 'big')
                    self.assertEqual(machine.run(12000).reason, 'breakpoint')
                    self.assertEqual(machine.registers[14], 0x1000000)
                    self.assertEqual(machine.memory[address:address + 32],
                                     b''.join((value & mask).to_bytes(8, 'big') for value in expected))

    def test_i64_phi_cycle_and_select_preserve_both_words(self):
        assembly, program = self.ir('''
@which = global i32 1
@result = global i64 0
define i32 @main() {
entry:
  br label %loop
loop:
  %a = phi i64 [ 4294967307, %entry ], [ %b, %loop ]
  %b = phi i64 [ 8589934614, %entry ], [ %a, %loop ]
  %i = phi i32 [ 0, %entry ], [ %next, %loop ]
  %next = add i32 %i, 1
  %more = icmp ult i32 %next, 4
  br i1 %more, label %loop, label %done
done:
  %choice = load volatile i32, ptr @which
  %take_a = icmp ne i32 %choice, 0
  %chosen = select i1 %take_a, i64 %a, i64 %b
  store volatile i64 %chosen, ptr @result
  %low = trunc i64 %chosen to i32
  ret i32 %low
}''', 22)
        address = int(assembly.split('; result = ')[1].splitlines()[0])
        for choice, high, low in [(1, 2, 22), (0, 1, 11)]:
            with self.subTest(choice=choice):
                machine = Machine(program)
                machine.memory[0x10000:0x10004] = choice.to_bytes(4, 'big')
                self.assertEqual(machine.run(2000).exit_code, low)
                self.assertEqual(machine.read(address, 4), high)
                self.assertEqual(machine.read(address + 4, 4), low)

    def test_i64_call_abi_register_and_stack_pairs(self):
        assembly, program = self.ir('''
@target = global ptr @mix
@results = global [2 x i64] zeroinitializer
define i64 @mix(i32 %a, i64 %x, i32 %b, i64 %y, i32 %c, i64 %z) {
  %a64 = zext i32 %a to i64
  %b64 = zext i32 %b to i64
  %c64 = zext i32 %c to i64
  %s1 = add i64 %x, %y
  %s2 = add i64 %s1, %z
  %s3 = add i64 %s2, %a64
  %s4 = add i64 %s3, %b64
  %sum = add i64 %s4, %c64
  ret i64 %sum
}
define i32 @main() {
  %fn = load volatile ptr, ptr @target
  %first = call i64 @mix(i32 4, i64 4294967296, i32 5, i64 8589934592, i32 6, i64 12884901888)
  %second = call i64 %fn(i32 7, i64 %first, i32 8, i64 17179869184, i32 9, i64 21474836480)
  store volatile i64 %first, ptr @results
  store volatile i64 %second, ptr getelementptr ([2 x i64], ptr @results, i32 0, i32 1)
  %exit = trunc i64 %second to i32
  ret i32 %exit
}''', 39)
        result_address = int(assembly.split('; results = ')[1].splitlines()[0])
        machine = Machine(program)
        self.assertEqual(machine.run(5000).exit_code, 39)
        self.assertEqual(machine.memory[result_address:result_address + 16],
                         bytes.fromhex('00 00 00 06 00 00 00 0f 00 00 00 0f 00 00 00 27'))

    def test_i64_comparisons_signed_and_unsigned(self):
        predicates = ('eq', 'ne', 'ult', 'ule', 'ugt', 'uge', 'slt', 'sle', 'sgt', 'sge')
        body = ['@pair = global [2 x i64] zeroinitializer', 'define i32 @main() {',
                '%a = load volatile i64, ptr @pair',
                '%b = load volatile i64, ptr getelementptr ([2 x i64], ptr @pair, i32 0, i32 1)']
        previous = '0'
        for bit, pred in enumerate(predicates):
            body.extend([f'%cmp{bit} = icmp {pred} i64 %a, %b',
                         f'%mask{bit} = select i1 %cmp{bit}, i32 {1 << bit}, i32 0',
                         f'%result{bit} = or i32 {previous}, %mask{bit}'])
            previous = f'%result{bit}'
        body.extend([f'ret i32 {previous}', '}'])
        _, program = self.ir('\n'.join(body), 681)
        mask = (1 << 64) - 1
        for a, b in [(0, 0), (0, 1), (mask, 0), (1 << 63, 1),
                     (0x180000000, 0x17fffffff), (0x17fffffff, 0x180000000)]:
            with self.subTest(a=a, b=b):
                machine = Machine(program)
                machine.memory[0x10000:0x10010] = a.to_bytes(8, 'big') + b.to_bytes(8, 'big')
                sa, sb = ((value ^ (1 << 63)) - (1 << 63) for value in (a, b))
                expected = sum(1 << bit for bit, holds in enumerate((
                    a == b, a != b, a < b, a <= b, a > b, a >= b,
                    sa < sb, sa <= sb, sa > sb, sa >= sb,
                )) if holds)
                self.assertEqual(machine.run(2000).exit_code, expected)

    def test_unsigned_checked_arithmetic_returns_result_and_overflow(self):
        self.ir('''
@word = global i32 -1
@wide = global i64 -1
declare { i32, i1 } @llvm.umul.with.overflow.i32(i32, i32)
declare { i64, i1 } @llvm.uadd.with.overflow.i64(i64, i64)
define i32 @main() {
  %a = load volatile i32, ptr @word
  %b = load volatile i64, ptr @wide
  %product = call { i32, i1 } @llvm.umul.with.overflow.i32(i32 %a, i32 2)
  %product_value = extractvalue { i32, i1 } %product, 0
  %product_overflow = extractvalue { i32, i1 } %product, 1
  %product_matches = icmp eq i32 %product_value, -2
  %small = call { i32, i1 } @llvm.umul.with.overflow.i32(i32 %a, i32 1)
  %small_overflow = extractvalue { i32, i1 } %small, 1
  %small_fits = xor i1 %small_overflow, true
  %sum = call { i64, i1 } @llvm.uadd.with.overflow.i64(i64 %b, i64 2)
  %sum_value = extractvalue { i64, i1 } %sum, 0
  %sum_overflow = extractvalue { i64, i1 } %sum, 1
  %sum_matches = icmp eq i64 %sum_value, 1
  %product_ok = and i1 %product_matches, %product_overflow
  %sum_ok = and i1 %sum_matches, %sum_overflow
  %overflow_ok = and i1 %product_ok, %sum_ok
  %ok = and i1 %overflow_ok, %small_fits
  %answer = select i1 %ok, i32 42, i32 0
  ret i32 %answer
}''', 42)

    def test_aggregate_arguments_are_copied_in_big_endian_stack_order(self):
        self.ir('''
%pair = type { i64, i32 }
@first = global i64 4294967338
define void @write_pair(ptr sret(%pair) %out, [2 x i64] %input, i32 %tail) {
  %a = extractvalue [2 x i64] %input, 0
  %b = extractvalue [2 x i64] %input, 1
  %sum = add i64 %a, %b
  store i64 %sum, ptr %out
  %second = getelementptr %pair, ptr %out, i32 0, i32 1
  store i32 %tail, ptr %second
  ret void
}
define i32 @main() {
  %out = alloca %pair, align 16
  %a = load volatile i64, ptr @first
  %part = insertvalue [2 x i64] poison, i64 %a, 0
  %input = insertvalue [2 x i64] %part, i64 4294967296, 1
  call void @write_pair(ptr sret(%pair) %out, [2 x i64] %input, i32 42)
  %address = ptrtoint ptr %out to i32
  %remainder = and i32 %address, 15
  %value = load i64, ptr %out
  switch i64 %value, label %bad [
    i64 42, label %bad
    i64 8589934634, label %correct
  ]
correct:
  %second = getelementptr %pair, ptr %out, i32 0, i32 1
  %tail = load i32, ptr %second
  %answer = sub i32 %tail, %remainder
  ret i32 %answer
bad:
  ret i32 0
}''', 42)

    def test_discarded_oversized_shift_does_not_fault(self):
        self.ir('''
@bits = global i32 40
define i32 @main() {
  %bits = load volatile i32, ptr @bits
  %shifted = shl i32 21, %bits
  %valid = icmp ult i32 %bits, 32
  %answer = select i1 %valid, i32 %shifted, i32 42
  ret i32 %answer
}''', 42)

    def test_i64_gep_indices_use_low_address_word(self):
        self.ir('''
@values = constant [2 x i32] [i32 40, i32 42]
@index = global i64 4294967297
define i32 @main() {
  %i = load volatile i64, ptr @index
  %p = getelementptr i32, ptr @values, i64 %i
  %ret = load i32, ptr %p
  ret i32 %ret
}''', 42)

    def test_text_bounds_relocate_normal_and_init_code(self):
        source = '''
@_stext = external global [0 x i8]
@_etext = external global [0 x i8]
@_sinittext = external global [0 x i8]
@_einittext = external global [0 x i8]
@sched_start = external global [0 x i8]
@sched_end = external global [0 x i8]
@idle_start = external global [0 x i8]
@idle_end = external global [0 x i8]
@span = global i32 sub (i32 ptrtoint (ptr @_einittext to i32), i32 ptrtoint (ptr @_sinittext to i32))
define i32 @init() section ".init.text" { ret i32 42 }
define void @schedule() section ".sched.text" { ret void }
define i32 @main() {
  %ordered = icmp eq ptr @_etext, @_sinittext
  %main_lo = icmp uge ptr @main, @_stext
  %main_hi = icmp ult ptr @main, @_etext
  %init_lo = icmp uge ptr @init, @_sinittext
  %init_hi = icmp ult ptr @init, @_einittext
  %size = load volatile i32, ptr @span
  %same = icmp eq i32 %size, sub (i32 ptrtoint (ptr @_einittext to i32), i32 ptrtoint (ptr @_sinittext to i32))
  %main_in = and i1 %main_lo, %main_hi
  %init_in = and i1 %init_lo, %init_hi
  %functions_in = and i1 %main_in, %init_in
  %order_and_size = and i1 %ordered, %same
  %sched_lo = icmp uge ptr @schedule, @sched_start
  %sched_hi = icmp ult ptr @schedule, @sched_end
  %sched_in = and i1 %sched_lo, %sched_hi
  %sched_position = icmp eq ptr @sched_end, @idle_start
  %idle_empty = icmp eq ptr @idle_start, @idle_end
  %idle_position = icmp eq ptr @idle_end, @_etext
  %groups_adjacent = and i1 %sched_position, %idle_position
  %idle_ok = and i1 %idle_empty, %groups_adjacent
  %groups_ok = and i1 %idle_ok, %sched_in
  %ordinary_ok = and i1 %order_and_size, %functions_in
  %ok = and i1 %ordinary_ok, %groups_ok
  %ret = call i32 @init()
  %answer = select i1 %ok, i32 %ret, i32 0
  ret i32 %answer
}'''
        for base in ('65536', '131072'):
            with self.subTest(data_base=base):
                self.ir(source, 42, backend_options=(
                    f'--data-base={base}', '--text-bounds=_stext:_etext',
                    '--init-text-bounds=_sinittext:_einittext',
                    '--text-section-bounds=.sched.text:sched_start:sched_end',
                    '--text-section-bounds=.cpuidle.text:idle_start:idle_end',
                ))

    def test_linker_data_alias_selects_big_endian_low_word(self):
        _, program = self.ir('''
@jiffies = external global i32
@jiffies_64 = global i64 4294967338
define i32 @main() {
  %old = load volatile i32, ptr @jiffies
  store volatile i32 43, ptr @jiffies
  ret i32 %old
}''', 42, backend_options=('--data-alias=jiffies:jiffies_64:4',))
        machine = Machine(program)
        self.assertEqual(machine.run(1000).exit_code, 42)
        self.assertEqual(machine.memory[0x10000:0x10008],
                         bytes.fromhex('00 00 00 01 00 00 00 2b'))

    def test_reclaimable_init_pages_exclude_resident_code_and_data(self):
        assembly, program = self.ir('''
@__init_begin = external global [0 x i8]
@__init_end = external global [0 x i8]
@resident = global i32 7
@note = constant i32 13, section ".note.Linux"
@payload = global i32 42, section ".init.data"
@call_entry = constant ptr @initialize, section ".initcall4.init"
define i32 @initialize() section ".init.text" {
  %value = load volatile i32, ptr @payload
  ret i32 %value
}
define i32 @main() {
  %start = ptrtoint ptr @__init_begin to i32
  %end = ptrtoint ptr @__init_end to i32
  %either = or i32 %start, %end
  %mask = and i32 %either, 4095
  %aligned = icmp eq i32 %mask, 0
  %main_before = icmp ult ptr @main, @__init_begin
  %init_inside = icmp uge ptr @initialize, @__init_begin
  %payload_inside = icmp ult ptr @payload, @__init_end
  %note_after = icmp uge ptr @note, @__init_end
  %data_after = icmp uge ptr @resident, @__init_end
  %code_ok = and i1 %main_before, %init_inside
  %resident_ok = and i1 %note_after, %data_after
  %init_ok = and i1 %aligned, %payload_inside
  %outside_ok = and i1 %resident_ok, %code_ok
  %ok = and i1 %outside_ok, %init_ok
  %fn = load volatile ptr, ptr @call_entry
  %result = call i32 %fn()
  %answer = select i1 %ok, i32 %result, i32 0
  ret i32 %answer
}''', 42, backend_options=(
            '--init-bounds=__init_begin:__init_end',
            '--section-bounds=.note.Linux:-:-',
            '--section-bounds=.initcall4.init:-:-',
        ))
        def address(name):
            return int(assembly.split(f'; {name} = ')[1].splitlines()[0])

        start, stop = address('__init_begin'), address('__init_end')
        self.assertLessEqual(start, address('call_entry'))
        self.assertLess(address('call_entry'), stop)
        machine = Machine(program)
        self.assertEqual(machine.run(2000).exit_code, 42)
        machine.memory[start:stop] = bytes(stop - start)
        self.assertEqual(machine.read(address('note'), 4), 13)
        self.assertEqual(machine.read(address('resident'), 4), 7)

    def test_read_only_writable_and_bss_bounds_match_image(self):
        assembly, program = self.ir('''
@ro_start = external global [0 x i8]
@ro_end = external global [0 x i8]
@rw_start = external global [0 x i8]
@rw_end = external global [0 x i8]
@bss_start = external global [0 x i8]
@bss_end = external global [0 x i8]
@ro = constant i32 42
@rw = global i32 7
@zero_in_data = global i32 0, section ".data.fixed"
@bss = global [8 x i8] zeroinitializer, align 8
define i32 @main() {
  %readonly = load volatile i32, ptr @ro
  %writable = load volatile i32, ptr @rw
  %kept = load volatile i32, ptr @zero_in_data
  %cleared = load volatile i32, ptr @bss
  %ro_lo = icmp eq ptr @ro, @ro_start
  %ro_hi = icmp eq ptr @ro_end, @rw_start
  %rw_lo = icmp eq ptr @rw, @rw_start
  %rw_hi = icmp eq ptr @rw_end, getelementptr (i32, ptr @zero_in_data, i32 1)
  %bss_lo = icmp eq ptr @bss, @bss_start
  %bss_hi = icmp eq ptr @bss_end, getelementptr (i8, ptr @bss, i32 8)
  %ro_ok = and i1 %ro_lo, %ro_hi
  %rw_ok = and i1 %rw_lo, %rw_hi
  %bss_ok = and i1 %bss_lo, %bss_hi
  %data_ok = and i1 %ro_ok, %rw_ok
  %ok = and i1 %data_ok, %bss_ok
  %sum1 = add i32 %readonly, %writable
  %sum2 = add i32 %kept, %cleared
  %answer = add i32 %sum1, %sum2
  %result = select i1 %ok, i32 %answer, i32 0
  ret i32 %result
}''', 49, backend_options=(
            '--clear-bss', '--rodata-bounds=ro_start:ro_end',
            '--data-bounds=rw_start:rw_end', '--bss-bounds=bss_start:bss_end',
        ))
        start = int(assembly.split('; bss_start = ')[1].splitlines()[0])
        stop = int(assembly.split('; bss_end = ')[1].splitlines()[0])
        machine = Machine(program)
        machine.memory[start:stop + 1] = b'X' * (stop - start + 1)
        self.assertEqual(machine.run(2000).exit_code, 49)
        self.assertEqual(machine.memory[start:stop + 1], bytes(8) + b'X')
        self.assertEqual(machine.memory[0x10000:0x1000c],
                         bytes.fromhex('00 00 00 2a 00 00 00 07 00 00 00 00'))

    def test_initial_stack_and_image_end_include_bss(self):
        _, program = self.ir('''
@boot_stack = global [512 x i8] zeroinitializer, align 64
@bss_tail = internal global i32 0
@_end = external global [0 x i8]

define i32 @main() {
  %tail = load volatile i32, ptr @bss_tail
  %cleared = icmp eq i32 %tail, 0
  %start = ptrtoint ptr @boot_stack to i32
  %end = ptrtoint ptr @_end to i32
  %size = sub i32 %end, %start
  %result = select i1 %cleared, i32 %size, i32 0
  ret i32 %result
}''', 516, backend_options=(
            '--clear-bss', '--initial-stack=boot_stack', '--image-end-symbol=_end',
        ))
        machine = Machine(program)
        base, end = 0x10000, 0x10204
        machine.memory[base:end + 1] = b'X' * (end - base + 1)
        result = machine.run(5000)
        self.assertEqual((result.reason, result.exit_code), ('breakpoint', 516))
        self.assertEqual(machine.registers[14], 0x10200)
        self.assertEqual(machine.memory[base], 0)
        self.assertEqual(machine.memory[end], ord('X'))

    def test_ordered_initcall_sections_with_empty_level(self):
        self.ir('''
@begin = external constant [0 x ptr], align 4
@empty = external constant [0 x ptr], align 4
@late = external constant [0 x ptr], align 4
@end = external constant [0 x ptr], align 4
@last_entry = internal constant ptr @third, section ".late.sync", align 4
@first_entry = internal constant ptr @first, section ".early", align 4
@second_entry = internal constant ptr @second, section ".late.normal", align 4

define i32 @first() { ret i32 1 }
define i32 @second() { ret i32 2 }
define i32 @third() { ret i32 3 }

define i32 @main() {
  %no_gap = icmp eq ptr @empty, @late
  %size_ok = icmp eq ptr getelementptr (ptr, ptr @begin, i32 3), @end
  %a_ptr = load ptr, ptr @begin
  %b_ptr = load ptr, ptr @late
  %last = getelementptr ptr, ptr @end, i32 -1
  %c_ptr = load ptr, ptr %last
  %a = call i32 %a_ptr()
  %b = call i32 %b_ptr()
  %c = call i32 %c_ptr()
  %hundreds = mul i32 %a, 100
  %tens = mul i32 %b, 10
  %partial = add i32 %hundreds, %tens
  %result = add i32 %partial, %c
  %bounds_ok = and i1 %no_gap, %size_ok
  %exit = select i1 %bounds_ok, i32 %result, i32 0
  ret i32 %exit
}''', 123, backend_options=(
            '--section-bounds=.early:begin:-',
            '--section-bounds=.missing:empty:late',
            '--section-bounds=.late.normal,.late.sync:late:end',
        ))

    def test_linux_irq_flags_lower_to_control_register_io(self):
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            source = directory / 'irqflags.c'
            output = directory / 'irqflags.asm'
            source.write_text('''#include <asm/irqflags.h>
int main(void)
{
    symphony_write_status(3);
    unsigned long saved = arch_local_irq_save();
    unsigned long masked = arch_local_save_flags();
    arch_local_irq_restore(saved);
    return saved == 3 && masked == 2 && arch_local_save_flags() == 3 ? 0 : 1;
}
''')
            subprocess.run([sys.executable, str(ROOT / 'tools/symphony-cc'),
                            str(source), '--backend', str(BACKEND), '--irq', '-O1',
                            '-I', str(ROOT / 'ports/linux/arch/symphony/include'),
                            '-o', str(output)], check=True)
            machine = Machine(assemble(output.read_text(), ROOT / 'isa/spec.irq.isa'), irq=True)
            result = machine.run(1000)
            self.assertEqual((result.reason, result.exit_code), ('breakpoint', 0))

    def test_unsigned_hardware_arithmetic(self):
        self.c('''int main(void){unsigned a=symphony_in(),b=symphony_in();
symphony_out(a*b);symphony_out(a/b);return a%b;}''',1,
               outputs=[0xfffffffe,0x7fffffff],inputs=[0xffffffff,2])

    def test_constant_arithmetic_boundaries(self):
        expressions = [('a*7u', lambda a: a*7), ('65535u*a', lambda a: a*65535),
                       ('a*65536u', lambda a: a*65536),
                       ('a*0x80000000u', lambda a: a*0x80000000),
                       ('a/65536u', lambda a: a//65536),
                       ('a%65536u', lambda a: a%65536),
                       ('a%0x80000000u', lambda a: a%0x80000000),
                       ('a/0x80000000u', lambda a: a//0x80000000),
                       ('a-65535u', lambda a: a-65535),
                       ('a^65535u', lambda a: a^65535)]
        values = [0, 1, 0x7fffffff, 0x80000000, 0xffffffff]
        body = 'int main(void){for(unsigned i=0;i<5;++i){unsigned a=symphony_in();'
        body += ''.join(f'symphony_out({expr});' for expr, _ in expressions)
        body += '}return 0;}'
        outputs = [f(a)&0xffffffff for a in values for _, f in expressions]
        self.c(body,0,outputs=outputs,inputs=values)

    def test_direct_branch_predicates_and_narrow_signs(self):
        predicates = {'eq':False, 'ne':True, 'ult':False, 'ule':False,
                      'ugt':True, 'uge':True, 'slt':True, 'sle':True,
                      'sgt':False, 'sge':False}
        for predicate, expected in predicates.items():
            with self.subTest(predicate=predicate):
                self.ir(f'''define i32 @choose(i8 %a, i8 %b) {{
 %c=icmp {predicate} i8 %a,%b
 br i1 %c,label %yes,label %no
yes:
 ret i32 1
no:
 ret i32 0
}}
define i32 @main() {{
 %v=call i32 @choose(i8 -1,i8 1)
 ret i32 %v
}}''',int(expected))

    def test_compare_keeps_boolean_when_not_adjacent_to_branch(self):
        self.ir('''define i32 @main() {
 %a=add i8 -2,1
 %condition=icmp slt i8 %a,0
 %b=add i32 40,2
 br i1 %condition,label %yes,label %no
yes:
 ret i32 %b
no:
 ret i32 99
}''',42)

    def test_signed_div_rem_all_signs(self):
        self.c('''int main(void){int a=(int)symphony_in(),b=(int)symphony_in();
symphony_out(a/b);symphony_out(a%b);symphony_out((-a)/b);
symphony_out(a/(-b));symphony_out((-a)%b);return a%b;}''',-1,
               outputs=[0xfffffffe,0xffffffff,2,2,1],inputs=[0xfffffff9,3])

    def test_int_min_divisor(self):
        self.c('''int main(void){int a=(int)symphony_in(),b=(int)symphony_in();
symphony_out(a/b);return a%b;}''',-2,outputs=[0xd5555556],inputs=[0x80000000,3])

    def test_arrays_structs_and_big_endian(self):
        self.c('''struct Pair {unsigned char c; unsigned n;};
static struct Pair pairs[2]={{7,0x12345678},{9,5}};
static unsigned values[4]={1,2,3,4};
static unsigned *ptr=&values[2];
int main(void){unsigned i=symphony_in();pairs[i].n+=*ptr;
unsigned char *p=(unsigned char*)&pairs[0].n;
symphony_out(p[0]);symphony_out(p[3]);return pairs[0].n+sizeof(pairs[0]);}''',0x12345683,outputs=[0x12,0x7b],inputs=[0])

    def test_locals_pointer_gep(self):
        self.c('''__attribute__((noinline)) int sum(int *p,int n){int s=0;for(int i=0;i<n;i++)s+=p[i];return s;}
int main(void){int a[4]={2,4,6,8};int *p=a+3;symphony_out(p[-2]);return sum(a,4);}''',20,outputs=[4])

    def test_more_than_six_args(self):
        self.c('''__attribute__((noinline)) int f(int a,int b,int c,int d,int e,int f,int g,int h,int i){return a+2*b+3*c+4*d+5*e+6*f+7*g+8*h+9*i;}
int main(void){int a=(int)symphony_in();return f(a,2,3,4,5,6,7,8,9)+f(9,8,7,6,5,4,3,2,a);}''',450,inputs=[1])

    def test_seven_args_nested_recursion(self):
        self.c('''__attribute__((noinline)) int f(int n,int b,int c,int d,int e,int x,int y){if(n==0)return b+c+d+e+x+y;return f(n-1,b+1,c,d,e,x,y)+y;}
int main(void){return f(3,1,2,3,4,5,6);}''',42)

    def test_signed_narrow_casts_and_shifts(self):
        self.c('''int main(void){signed char a=(signed char)symphony_in();short b=(short)symphony_in();
symphony_out(a);symphony_out(b);symphony_out(a>>2);symphony_out((unsigned char)a);
return a<0 && b<0 && (unsigned char)(a+10)==4;}''',1,
               outputs=[0xfffffffa,0xffff8001,0xfffffffe,250],inputs=[250,32769])

    def test_switch_and_boolean(self):
        self.c('''int main(void){int x=(int)symphony_in();int y;
switch(x){case -1:y=11;break;case 3:y=17;break;case 40:y=23;break;default:y=9;}
return (x!=0 && y>10)?y:99;}''',17,inputs=[3])

    def test_volatile_memory(self):
        self.c('''volatile unsigned char b[3];int main(void){b[0]=255;b[1]=7;b[2]=(unsigned char)(b[0]+b[1]);return b[2];}''',6)

    def test_indirect_call_and_global_function_pointer(self):
        self.c('''int add(int a,int b){return a+b;}int sub(int a,int b){return a-b;}
static int (*ops[2])(int,int)={add,sub};
int main(void){unsigned i=symphony_in();return ops[i](20,3);}''',17,inputs=[1])

    def test_function_pointer_integer_roundtrip(self):
        self.c('''int add(int a,int b){return a+b;}
int main(void){uintptr_t a=(uintptr_t)add;int (*fp)(int,int)=(int (*)(int,int))a;return fp(20,3);}''',23)

    def test_memory_intrinsics(self):
        self.c('''int main(void){unsigned char a[12];__builtin_memset(a,3,12);
a[0]=9;__builtin_memmove(a+1,a,8);unsigned char b[12];__builtin_memcpy(b,a,12);
return b[0]+b[1]+b[2]+b[11];}''',24,opts=('0',))
        self.ir('''
@length = global i64 2
@source = global [3 x i8] zeroinitializer
@dest = global [3 x i8] zeroinitializer
declare void @llvm.memset.p0.i64(ptr, i8, i64, i1 immarg)
declare void @llvm.memcpy.p0.p0.i64(ptr, ptr, i64, i1 immarg)
define i32 @main() {
  call void @llvm.memset.p0.i64(ptr @source, i8 42, i64 3, i1 false)
  %n = load volatile i64, ptr @length
  call void @llvm.memcpy.p0.p0.i64(ptr @dest, ptr @source, i64 %n, i1 false)
  %b = load i8, ptr getelementptr ([3 x i8], ptr @dest, i32 0, i32 1)
  %end = load i8, ptr getelementptr ([3 x i8], ptr @dest, i32 0, i32 2)
  %delta = sub i8 %b, %end
  %answer = zext i8 %delta to i32
  ret i32 %answer
}''', 42)

    def test_devices_and_keys(self):
        self.c('''int main(void){symphony_screen(0,SYMPHONY_ASCII8);symphony_out(symphony_keyboard());
symphony_out(symphony_keyboard());symphony_pstore(4,0x12345678);return symphony_pload(4);}''',0x12345678,
               outputs=[0x10a,0x10d],keys=[0x10a,0x10d])

    def test_phi_parallel_copy(self):
        self.ir('''define i32 @main() {
entry: br label %loop
loop:
 %a=phi i32 [1,%entry],[%b,%loop]
 %b=phi i32 [2,%entry],[%a,%loop]
 %n=phi i32 [0,%entry],[%next,%loop]
 %next=add i32 %n,1
 %more=icmp ult i32 %next,3
 br i1 %more,label %loop,label %exit
exit:
 %x=mul i32 %a,10
 %y=add i32 %x,%b
 ret i32 %y
}''',12)

    def test_ir_i8_wrap_compare_divide(self):
        self.ir('''define i32 @main(){
 %x=add i8 250,10
 %q=sdiv i8 -7,3
 %r=srem i8 -7,3
 %s=icmp slt i8 %q,0
 %a=zext i8 %x to i32
 %b=sext i8 %r to i32
 %v=add i32 %a,%b
 %out=select i1 %s,i32 %v,i32 99
 ret i32 %out
}''',3)

    def test_local_register_pressure_and_call_liveness(self):
        self.ir('''declare i32 @symphony_in()
define i32 @clobber(i32 %v) {
 %x=add i32 %v,1
 %y=add i32 %v,2
 %z=mul i32 %x,%y
 ret i32 %z
}
define i32 @main() {
 %a=call i32 @symphony_in()
 %b=add i32 %a,2
 %c=add i32 %a,3
 %d=add i32 %a,4
 %e=add i32 %a,5
 %f=add i32 %a,6
 %p=call i32 @clobber(i32 %a)
 %u1=add i32 %p,1
 %u2=add i32 %p,2
 %u3=add i32 %p,3
 %u4=add i32 %p,4
 %u5=add i32 %p,5
 %u6=add i32 %p,6
 %s1=add i32 %u1,%u2
 %s2=add i32 %u3,%u4
 %s3=add i32 %u5,%u6
 %s4=add i32 %s1,%s2
 %s5=add i32 %s4,%s3
 %q=add i32 %b,%c
 %r=add i32 %d,%e
 %s=add i32 %q,%r
 %t=add i32 %s,%f
 %out=add i32 %t,%s5
 ret i32 %out
}''',53)

    def test_global_phi_rotation_under_register_pressure(self):
        # Six simultaneous loop values plus an induction variable exceed the
        # five allocatable registers. Parallel copies must also preserve spills.
        self.ir('''define i32 @main() {
entry:
 br label %loop
loop:
 %a=phi i32 [1,%entry],[%b,%loop]
 %b=phi i32 [2,%entry],[%c,%loop]
 %c=phi i32 [3,%entry],[%d,%loop]
 %d=phi i32 [4,%entry],[%e,%loop]
 %e=phi i32 [5,%entry],[%f,%loop]
 %f=phi i32 [6,%entry],[%a,%loop]
 %n=phi i32 [0,%entry],[%next,%loop]
 %next=add i32 %n,1
 %more=icmp ult i32 %next,4
 br i1 %more,label %loop,label %done
done:
 %t1=mul i32 %b,10
 %t2=mul i32 %c,100
 %t3=mul i32 %d,1000
 %t4=mul i32 %e,10000
 %t5=mul i32 %f,100000
 %s1=add i32 %a,%t1
 %s2=add i32 %s1,%t2
 %s3=add i32 %s2,%t3
 %s4=add i32 %s3,%t4
 %result=add i32 %s4,%t5
 ret i32 %result
}''',321654)

    def test_frameless_leaf_preserves_parent_frame_pointer(self):
        text, _ = self.ir('''define i32 @leaf(i32 %x) {
 %a=mul i32 %x,7
 %b=add i32 %a,3
 ret i32 %b
}
define i32 @main() {
 %storage=alloca i32
 store volatile i32 19,ptr %storage
 %v=call i32 @leaf(i32 6)
 %saved=load volatile i32,ptr %storage
 %result=add i32 %v,%saved
 ret i32 %result
}''',64)
        leaf = text.split('; function leaf,')[1].split('; function ')[0]
        self.assertNotIn('push r13',leaf)
        self.assertNotIn('pop r13',leaf)

    def test_dynamic_alloca_preserves_frame_and_call_alignment(self):
        self.ir('''declare ptr @llvm.stacksave.p0()
declare void @llvm.stackrestore.p0(ptr)
define i32 @leaf(ptr %p, i32 %a, i32 %b, i32 %c,
                         i32 %d, i32 %e, i32 %f) {
 %v=load volatile i32,ptr %p
 %r=add i32 %v,%f
 ret i32 %r
}
define i32 @example(i32 %n) {
 %fixed=alloca i32
 store volatile i32 19,ptr %fixed
 %before=call ptr @llvm.stacksave.p0()
 %p=alloca i32,i32 %n,align 32
 %last=getelementptr i32,ptr %p,i32 2
 store volatile i32 23,ptr %last
 %v=call i32 @leaf(ptr %last,i32 1,i32 2,i32 3,i32 4,i32 5,i32 22)
 %saved=load volatile i32,ptr %fixed
 %address=ptrtoint ptr %p to i32
 %low=and i32 %address,31
 call void @llvm.stackrestore.p0(ptr %before)
 %again=alloca i32,i32 %n,align 32
 %moved=icmp ne ptr %again,%p
 %restore_error=zext i1 %moved to i32
 %sum=add i32 %v,%saved
 %aligned=add i32 %sum,%low
 %r=add i32 %aligned,%restore_error
 ret i32 %r
}
define i32 @main() {
 %v=call i32 @example(i32 3)
 ret i32 %v
}''',64)

    def test_binary64_call_storage_and_varargs(self):
        self.c('''#include <stdarg.h>
static volatile double input = -2.25;
static volatile double output;
static __attribute__((noinline)) double from_varargs(int tag, ...) {
    va_list args;
    va_start(args, tag);
    double value = va_arg(args, double);
    va_end(args);
    return value;
}
int main(void) {
    union { double number; unsigned long long bits; } result;
    output = from_varargs(1, __builtin_fabs(input));
    result.number = -output;
    return result.bits == 0xc002000000000000ULL ? 42 : 1;
}''',42)

    def test_unsigned_multiply_overflow_i64(self):
        self.ir('''declare { i64, i1 } @llvm.umul.with.overflow.i64(i64, i64)
define i32 @check(i64 %x, i64 %y, i64 %expected, i1 %overflow) {
 %pair=call { i64, i1 } @llvm.umul.with.overflow.i64(i64 %x,i64 %y)
 %value=extractvalue { i64, i1 } %pair,0
 %flag=extractvalue { i64, i1 } %pair,1
 %value_matches=icmp eq i64 %value,%expected
 %flag_matches=icmp eq i1 %flag,%overflow
 %ok=and i1 %value_matches,%flag_matches
 %result=zext i1 %ok to i32
 ret i32 %result
}
define i32 @main() {
 %zero=call i32 @check(i64 -1,i64 0,i64 0,i1 false)
 %fits=call i32 @check(i64 4294967296,i64 4294967295,i64 -4294967296,i1 false)
 %wrap=call i32 @check(i64 4294967296,i64 4294967297,i64 4294967296,i1 true)
 %pair=add i32 %zero,%fits
 %result=add i32 %pair,%wrap
 ret i32 %result
}''',3)

    def test_loop_phi_survives_conditional_indirect_calls(self):
        self.c('''static __attribute__((noinline)) unsigned mix(unsigned a,unsigned b){return a*7+b;}
unsigned (*volatile callback)(unsigned,unsigned)=mix;
int main(void){unsigned sum=3,keep=17;
for(unsigned i=0;i<12;++i){
 if(i&1)sum=callback(sum,i)+keep;else sum+=i*13;
 keep+=i+1;
}return sum^keep;}''',1345077,opts=('1',))

    def test_executor_profile_excludes_instruction_fetch(self):
        program=assemble('''mov sp,4096
call f
stop:
jmp stop
f:
cmp zr,1
je fallthrough
fallthrough:
push r13
mov r13,sp
store_8 [1024],r1
load_8 r1,[1024]
pop r13
ret
''')
        m=Machine(program,profile=True,stack_top=4096)
        self.assertEqual(m.run(100,stop_labels=('stop',)).reason,'breakpoint')
        self.assertEqual(m.stats,dict(loads=3,stores=3,load_bytes=9,store_bytes=9,
                                    branches=3,taken_branches=2,max_stack_bytes=8))

    def test_call_site_preserves_hot_value_and_eight_argument_indirect_result(self):
        self.c('''static __attribute__((noinline)) unsigned clobber(unsigned a,unsigned b,
unsigned c,unsigned d,unsigned e,unsigned f,unsigned g,unsigned h){
return (a+b)*(c+d)^((e+f)*(g+h));}
unsigned (*volatile callback)(unsigned,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned)=clobber;
int main(void){unsigned keep=symphony_in()*17+5;
unsigned r=callback(1,2,3,4,5,6,7,8);
for(unsigned i=0;i<8;++i)symphony_out(keep+i);
return r^keep;}''',176^2096,inputs=[123],outputs=range(2096,2104),opts=('1','2'))

    def test_threeway_intrinsics_and_unused_wide_casts(self):
        self.ir('''declare i2 @llvm.scmp.i2.i8(i8, i8)
declare i2 @llvm.ucmp.i2.i32(i32, i32)
define i32 @main() {
 %dead1=zext i8 1 to i64
 %dead2=add i64 %dead1,4
 %a=call i2 @llvm.scmp.i2.i8(i8 -1,i8 1)
 %b=sext i2 %a to i32
 %c=call i2 @llvm.ucmp.i2.i32(i32 -1,i32 1)
 %d=sext i2 %c to i32
 %e=call i2 @llvm.scmp.i2.i8(i8 7,i8 7)
 %f=sext i2 %e to i32
 %x=add i32 %b,3
 %y=mul i32 %d,10
 %z=add i32 %x,%y
 %result=add i32 %z,%f
 ret i32 %result
}''',12)

    def test_time_snapshot(self):
        program=assemble('''time_1 r1\ntime_0 r2\ntime_1 r3\nstop:\njmp stop\n''')
        m=Machine(program,time_ns=lambda step:0x1122334455667788+step)
        m.run(20,stop_labels=('stop',))
        self.assertEqual(m.registers[1:4],[0,0x55667789,0x11223344])

    def test_unsigned_saturating_subtract(self):
        self.ir('''declare i32 @llvm.usub.sat.i32(i32,i32)
declare i8 @llvm.usub.sat.i8(i8,i8)
define i32 @main(){
 %a=call i32 @llvm.usub.sat.i32(i32 95,i32 96)
 %b=call i32 @llvm.usub.sat.i32(i32 96,i32 96)
 %c=call i32 @llvm.usub.sat.i32(i32 -1,i32 1)
 %d=call i8 @llvm.usub.sat.i8(i8 1,i8 -1)
 %e=call i8 @llvm.usub.sat.i8(i8 -1,i8 1)
 %de=zext i8 %d to i32
 %ee=zext i8 %e to i32
 %s1=add i32 %a,%b
 %s2=add i32 %c,%de
 %s3=add i32 %s1,%s2
 %result=add i32 %s3,%ee
 ret i32 %result
}''',252)

    def test_reference_machine_addressing_with_larger_ram(self):
        mib = 1 << 20
        source = '@16777216\nU8 29'
        with self.assertRaisesRegex(ValueError, 'image exceeds configured RAM'):
            assemble(source)
        program = assemble(source, ram_size=32 * mib)
        for size in (24 * mib, 32 * mib):
            with self.subTest(size=size):
                machine = Machine(program, ram_size=size)
                self.assertEqual(machine.read(16 * mib, 1), 29)
                self.assertEqual(machine.read(0, 1), 0)
                machine.write(size - 1, 0xabcd, 2)
                self.assertEqual(machine.read(size - 1, 2), 0xabcd)
                self.assertEqual(machine.read(0, 1), 0xcd)
                self.assertEqual(machine.stack_top, size)

    def test_alias_pc_stack_and_encoding(self):
        program=assemble('''mov sp,4096\ncall f\nstop:\njmp stop\nf:\nret\n''')
        self.assertEqual(program.symbols['stop'],24)
        self.assertEqual(program.symbols['f'],28)
        self.assertEqual(len(program.image),40)
        m=Machine(program);m.run(50,stop_labels=('stop',))
        self.assertEqual(m.pc,24);self.assertEqual(m.registers[14:],[4096,24])
        self.assertEqual(m.read(4092,4),24)
        self.assertEqual(assemble('mul r3,r1,r2').image,bytes.fromhex('2c310200'))

    def test_generated_display_examples(self):
        for name in ('hello', 'typewriter'):
            with self.subTest(example=name), tempfile.TemporaryDirectory() as tmp:
                asm=Path(tmp)/'example.asm'
                p=subprocess.run([sys.executable,str(ROOT/'tools/symphony-cc'),
                                  str(ROOT/'examples'/f'{name}.c'),'-o',str(asm),
                                  '-O1','--backend',str(BACKEND)],capture_output=True,text=True)
                self.assertEqual(p.returncode,0,p.stderr)
                m=Machine(assemble(asm.read_text()),keyboard=[0x161,0x061,0x162])
                result=m.run(10000)
                base=m.screen[1]
                self.assertEqual(m.screen[0],0)
                self.assertEqual(m.screen[2],0xffffff)
                if name=='hello':
                    self.assertEqual(result.reason,'breakpoint')
                    self.assertEqual(m.memory[base:base+10],b'Hello from')
                else:
                    self.assertEqual(result.reason,'step-limit')
                    self.assertEqual(m.memory[base:base+3],b'ab\0')

    def test_typewriter_newline_backspace_wrap_scroll(self):
        with tempfile.TemporaryDirectory() as tmp:
            asm=Path(tmp)/'typewriter.asm'
            p=subprocess.run([sys.executable,str(ROOT/'tools/symphony-cc'),
                              str(ROOT/'examples/typewriter.c'),'-o',str(asm),
                              '-O1','--backend',str(BACKEND)],capture_output=True,text=True)
            self.assertEqual(p.returncode,0,p.stderr)
            program=assemble(asm.read_text())
            def run(events):
                m=Machine(program,keyboard=events)
                base=None
                # Stop at the next poll AFTER all supplied events have finished,
                # including any final scroll. Do not stop on queue exhaustion alone.
                for _ in range(2_000_000):
                    if not m.keyboard and m.read(m.pc,4)>>24==4:
                        break
                    m.step()
                    if 1 in m.screen and base is None:
                        base=m.screen[1]
                        m.memory[base-1]=0xa5
                        m.memory[base+3840]=0x5a
                else:
                    self.fail('typewriter did not finish handling keyboard events')
                self.assertEqual(m.memory[base-1],0xa5)
                self.assertEqual(m.memory[base+3840],0x5a)
                return bytes(m.memory[base:base+3840])
            down=lambda text:[0x100|ord(ch) for ch in text]
            with self.subTest(case='empty backspace'):
                self.assertEqual(run([0x10d]),bytes(3840))
            with self.subTest(case='delete and ignore releases'):
                frame=run([0x161,0x061,0x162,0x10d,0x00d,0x163])
                self.assertEqual(frame[:4],b'ac\0\0')
            with self.subTest(case='enter is 10'):
                frame=run(down('a')+[0x10a]+down('b'))
                self.assertEqual(frame[:2],b'a\0')
                self.assertEqual(frame[96:98],b'b\0')
            with self.subTest(case='enter release ignored'):
                self.assertEqual(run(down('a')+[0x00a]+down('b'))[:3],b'ab\0')
            with self.subTest(case='automatic wrap after 96 characters'):
                frame=run(down('x'*96+'y'))
                self.assertEqual(frame[:97],b'x'*96+b'y')
            with self.subTest(case='backspace across automatic wrap'):
                frame=run(down('x'*96)+[0x10d]+down('y'))
                self.assertEqual(frame[:97],b'x'*95+b'y\0')
            with self.subTest(case='newline scroll'):
                events=[]
                for row in range(40):events+=down(chr(65+row%26))+[0x10a]
                frame=run(events+down('Z'))
                for row in range(39):
                    self.assertEqual(frame[row*96],65+(row+1)%26)
                    self.assertEqual(frame[row*96+1:(row+1)*96],bytes(95))
                self.assertEqual(frame[39*96:],b'Z'+bytes(95))
            with self.subTest(case='full-screen automatic wrap scroll'):
                frame=run(down('x'*3840))
                self.assertEqual(frame,b'x'*3744+bytes(96))

    def test_implicit_zero_tail_and_internal_gap(self):
        text, program = self.ir('''@head = global [4096 x i8] zeroinitializer
@marker = global [2 x i8] [i8 7, i8 9]
@tail = global [4096 x i8] zeroinitializer
define i32 @main() {
 %a = load i8, ptr @head
 %b = load i8, ptr getelementptr ([2 x i8], ptr @marker, i32 0, i32 1)
 %c = load i8, ptr getelementptr ([4096 x i8], ptr @tail, i32 0, i32 4095)
 %x = add i8 %a, %b
 %y = add i8 %x, %c
 %v = zext i8 %y to i32
 ret i32 %v
}''', 9)
        self.assertLess(len(text.splitlines()), 150)
        self.assertEqual(len(program.image), 65536+4096+2)
        self.assertEqual(program.image[65536:65536+4096], bytes(4096))
        self.assertEqual(program.image[-2:], bytes([7, 9]))
        self.assertNotIn('__sym_init_bss', text)

    def test_all_zero_globals_need_no_image_data(self):
        text, program = self.ir('''@buffer = global [8192 x i8] zeroinitializer
define i32 @main() {
 %a = load i8, ptr getelementptr ([8192 x i8], ptr @buffer, i32 0, i32 8191)
 %v = zext i8 %a to i32
 ret i32 %v
}''', 0)
        self.assertLess(len(program.image), 65536)
        self.assertNotIn('U8 ', text)
        self.assertNotIn('\n@', text)
        self.assertNotIn('__sym_init_bss', text)

    def test_diagnostics(self):
        self.rejects('target datalayout="e-p:64:64"\ndefine i32 @main(){ret i32 0}', 'big-endian')
        self.rejects(LAYOUT+'define i64 @main(){ret i64 0}', '32 bits')
        self.rejects(LAYOUT+'declare i32 @missing()\ndefine i32 @main(){%v=call i32 @missing()\nret i32 %v}', 'unresolved function')
        self.rejects(LAYOUT+'define i32 @main(){%p=alloca i32,i64 undef\n%x=load volatile i32,ptr %p\nret i32 0}', '32-bit stack limits')
        with self.assertRaisesRegex(ValueError,'outside U16'):assemble('mov r1,65536')
        with self.assertRaisesRegex(ValueError,'division'):Machine(assemble('div r1,zr,zr')).step()

    def test_input_events_isa(self):
        # Verify new I/O opcodes: 3=screen, 4=read_event, 5=set_events, 6=time_0, 7=time_1, 8=counter.
        prog = assemble('\n'.join([
            'screen r1, 2',
            'read_event r2',
            'set_events 0x2015',
            'time_0 r3',
            'time_1 r4',
            'counter r5',
        ]))
        words = [int.from_bytes(prog.image[i:i+4], 'big') for i in range(0, len(prog.image), 4)]
        self.assertEqual([w >> 24 for w in words], [0x13, 0x04, 0x15, 0x06, 0x07, 0x08])
        src = '''#include "symphony.h"
int main(void) {
    uint32_t e0 = symphony_read_event();
    symphony_set_events(SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_KEY_DOWN)
                      | SYMPHONY_EVENT_MASK(SYMPHONY_EVENT_MOUSE_LEFT_DOWN)
                      | SYMPHONY_EVENT_HIDE_CURSOR);
    uint32_t e1 = symphony_read_event();
    uint32_t e2 = symphony_read_event();
    symphony_out(e0);
    symphony_out(e1);
    symphony_out(e2);
    return (SYMPHONY_EVENT_TYPE(e0) == SYMPHONY_EVENT_KEY_DOWN &&
            SYMPHONY_EVENT_VALUE(e0) == 0x77 &&
            SYMPHONY_EVENT_TYPE(e1) == SYMPHONY_EVENT_MOUSE_LEFT_DOWN &&
            SYMPHONY_EVENT_MOUSE_X(e1) == 123 &&
            SYMPHONY_EVENT_MOUSE_Y(e1) == 45 &&
            SYMPHONY_EVENT_TYPE(e2) == SYMPHONY_EVENT_NONE) ? 0 : 1;
}'''
        with tempfile.TemporaryDirectory() as tmp:
            c = Path(tmp) / 'ev.c'
            asm = Path(tmp) / 'ev.asm'
            c.write_text(src)
            p = subprocess.run([sys.executable, str(ROOT / 'tools/symphony-cc'),
                                str(c), '-o', str(asm), '-O1', '--backend', str(BACKEND)],
                               capture_output=True, text=True)
            self.assertEqual(p.returncode, 0, p.stderr)
            ev_mouse_ignored = (12 << 24) | 0x111
            ev_key_w = (0 << 24) | 0x77
            ev_mouse_click = (4 << 24) | (45 << 10) | 123
            m = Machine(assemble(asm.read_text()),
                        input_events=[ev_mouse_ignored, ev_key_w, ev_mouse_click])
            r = m.run(100_000)
            self.assertEqual(r.reason, 'breakpoint')
            self.assertEqual(r.exit_code, 0)
            self.assertEqual(m.outputs, [ev_key_w, ev_mouse_click, 255 << 24])
            self.assertEqual(m.event_mask, (1 << 0) | (1 << 4) | (1 << 13))

if __name__=='__main__':unittest.main()
