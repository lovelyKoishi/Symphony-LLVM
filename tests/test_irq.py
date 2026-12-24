#!/usr/bin/env python3
"""Run the hardware probes on the Symphony reference machine."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from symphony_machine import Machine, Program, assemble, read_isa

ISA = ROOT / 'isa/spec.irq.isa'


class InterruptTests(unittest.TestCase):
    def test_game_loader_restores_reset_vector_and_kernel_from_disk(self):
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            kernel = directory / 'kernel.bin'
            payload = assemble('jmp 4096\n@4096\nmov r1, 42\n', ISA).image
            kernel.write_bytes(payload)
            subprocess.run([
                sys.executable, str(ROOT / 'ports/linux/pack-game.py'),
                str(kernel), tmp, '--ram-mib', '2',
            ], check=True)
            loader = (directory / 'symphony-linux-loader.bin').read_bytes()
            disk = (directory / 'symphony-linux-persistent.bin').read_bytes()
            machine = Machine(Program(loader, {}, {}, read_isa(ISA)[2]), irq=True,
                              ram_size=2 << 20, persistent=bytearray(disk))
            result = machine.run(6000, breakpoints=(4096,))
            self.assertEqual(result.reason, 'breakpoint')
            self.assertEqual(machine.memory[:len(payload)], payload)
            machine.step()
            self.assertEqual(machine.registers[1], 42)

    def probe(self, name, step_ns=1_048_576):
        source = (ROOT / 'asm' / (name + '.asm')).read_text()
        return Machine(assemble(source, ISA), irq=True,
                       time_ns=lambda step: step * step_ns)

    def assert_stops(self, machine, label):
        result = machine.run(20000, breakpoints=[machine.program.symbols[label]])
        self.assertEqual(result.reason, 'breakpoint')

    def test_sync_trap_and_stack_banks(self):
        for name, expected, stop in [('trap_probe', b'01', 'idle'),
                                     ('kernel_stack_probe', b'P', 'stop'),
                                     ('kernel_stack_irq_probe', b'P', 'stop'),
                                     ('user_stack_switch_probe', b'B', 'stop')]:
            with self.subTest(name=name):
                machine = self.probe(name)
                self.assert_stops(machine, stop)
                self.assertEqual(machine.memory[4096:4096+len(expected)], expected)
                self.assertFalse(machine.in_irq)
                self.assertFalse(machine.use_ksp)

    def test_timer_wins_and_acknowledge_disarms_it(self):
        machine = self.probe('irq_priority_probe', step_ns=10_000_000)
        machine.keyboard.extend([0x161, 0x61])
        machine.run(2000)
        self.assertEqual(machine.memory[4096:4099], b'TK\0')
        self.assertEqual(machine.outputs, [100, 0])
        self.assertFalse(machine.timer_pending)
        self.assertFalse(machine.keyboard)
        self.assertFalse(machine.in_irq)

    def test_repeated_switches_keep_task_counters_and_stacks(self):
        machine = self.probe('irq_context_switch')
        machine.run(6500)
        self.assertEqual(machine.memory[4096:4098], b'A4')
        self.assertEqual(machine.memory[4192:4194], b'B3')
        self.assertEqual(machine.read(0x2ffc, 4), 0xa11a)
        self.assertEqual(machine.read(0x3ffc, 4), 0xb22b)

    def test_trap_wins_and_irq_waits_until_after_return(self):
        source = '''
            mov r1, 1
            wrctl STATUS, r1
            trap
        returned:
            jmp returned
        @256
            iret
        '''
        program = assemble(source, ISA)
        machine = Machine(program, irq=True, keyboard=[0x161])
        for _ in range(3):
            machine.step()
        self.assertEqual((machine.cause, machine.epc, machine.pc), (3, 12, 256))
        self.assertEqual(list(machine.keyboard), [0x161])
        machine.step()
        self.assertEqual((machine.pc, machine.status), (12, 1))
        machine.step()
        self.assertEqual((machine.cause, machine.epc, machine.pc), (2, 12, 256))

    def test_sp_write_commits_to_old_bank_at_irq_boundary(self):
        source = '''
            mov r1, 16384
            wrctl KSP, r1
            mov r1, 3
            wrctl STATUS, r1
            mov sp, 12288
        idle:
            jmp idle
        @256
            rdctl r2, USP
            iret
        '''
        machine = Machine(assemble(source, ISA), irq=True, keyboard=[0x161])
        for _ in range(5):
            machine.step()
        self.assertEqual(machine.pc, 256)
        self.assertEqual(machine.registers[14], 16384)
        machine.step()
        self.assertEqual(machine.registers[2], 12288)
        machine.step()
        self.assertEqual(machine.registers[14], 12288)


if __name__ == '__main__':
    unittest.main()
