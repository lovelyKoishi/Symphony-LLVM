#!/usr/bin/env python3
"""Unit tests for Symphony MMU v1 (software-refilled TLB + privilege enforcement)."""
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from symphony_machine import (
    CAUSE_DTLB_LOAD_FAULT,
    CAUSE_DTLB_STORE_FAULT,
    CAUSE_ITLB_FAULT,
    CAUSE_PRIV_FAULT,
    Machine,
    STATUS_MMU_EN,
    STATUS_PUSER,
    STATUS_USER,
    TLB_PERM_R,
    TLB_PERM_U,
    TLB_PERM_W,
    TLB_PERM_X,
    assemble,
)

ISA = ROOT / 'isa/spec.mmu.isa'


def make_tag(vaddr: int, asid: int, valid: bool = True) -> int:
    vpn_hi = (vaddr >> 22) & 0x1FF
    return ((1 << 31) if valid else 0) | ((asid & 0xFF) << 9) | vpn_hi


def make_entry(paddr: int, perms: int) -> int:
    return perms | ((paddr >> 12) & 0xFFFFF)


def mov32(reg: str, val: int) -> str:
    hi = (val >> 16) & 0xFFFF
    lo = val & 0xFFFF
    return f'mov {reg}, {hi}\nlsl {reg}, {reg}, 16\nor {reg}, {reg}, {lo}'


def jmp_kseg(tmp: str, label: str) -> str:
    """Jump to a label in KSEG (0x80000000 | label) using 32-bit register jump."""
    return f'{mov32(tmp, 0x80000000)}\nor {tmp}, {tmp}, {label}\njmp {tmp}'


def map_boot_page(asid: int = 0) -> str:
    """Identity-map page 0 (VA 0 -> PA 0, supervisor R|X) so enabling MMU_EN can jump into KSEG."""
    return (
        f'mov r1, {asid}\nwrctl ASID, r1\n'
        f'mov r1, 0\nwrctl TLB_IDX, r1\n'
        f'{mov32("r1", make_tag(0, asid=asid))}\nwrctl TLB_TAG, r1\n'
        f'{mov32("r1", make_entry(0, TLB_PERM_R | TLB_PERM_X))}\nwrctl TLB_ENTRY, r1'
    )


class MmuTests(unittest.TestCase):
    def test_kseg_direct_map_and_tlb_refill_load_store_cow(self):
        va = 0x00010000
        pa = 0x00020000
        idx = (va >> 12) & 0x3FF
        tag_a1 = make_tag(va, asid=1)
        ent_ro = make_entry(pa, TLB_PERM_R | TLB_PERM_U)
        ent_rw = make_entry(pa, TLB_PERM_R | TLB_PERM_W | TLB_PERM_U)

        src = f'''
            ; Seed physical memory at PA 0x00020000 with 0x11223344
            {mov32('r1', pa)}
            {mov32('r2', 0x11223344)}
            store_32 [r1], r2

            ; Identity-map boot page 0 for ASID=1, set TVEC = 0x80000200, enable MMU_EN
            {map_boot_page(asid=1)}
            {mov32('r1', 0x80000200)}
            wrctl TVEC, r1
            mov r1, {STATUS_MMU_EN}
            wrctl STATUS, r1
            {jmp_kseg('r1', 'kseg_entry')}

        kseg_entry:
            ; Load from unmapped VA 0x00010000 -> DTLB_LOAD_FAULT (5), handler maps RO
            {mov32('r3', va)}
            mov r4, 0x7777
            load_32 r4, [r3]
            ; Store to RO VA 0x00010000 -> DTLB_STORE_FAULT (6), handler upgrades to RW
            {mov32('r5', 0xAABBCCDD)}
            store_32 [r3], r5
            load_32 r6, [r3]
        done:
            {jmp_kseg('r1', 'done')}

        @512
            ; Exception handler at KSEG 0x80000200
            rdctl r10, CAUSE
            rdctl r11, BADADDR
            mov r12, {CAUSE_DTLB_LOAD_FAULT}
            cmp r10, r12
            jne check_store
            ; Map VA -> PA as RO
            mov r12, {idx}
            wrctl TLB_IDX, r12
            {mov32('r12', tag_a1)}
            wrctl TLB_TAG, r12
            {mov32('r12', ent_ro)}
            wrctl TLB_ENTRY, r12
            iret

        check_store:
            mov r12, {CAUSE_DTLB_STORE_FAULT}
            cmp r10, r12
            jne bad
            ; Verify PA still has old value (faulting store was suppressed!)
            {mov32('r12', 0x80000000 | pa)}
            load_32 r9, [r12]
            ; Upgrade VA -> PA to RW
            mov r12, {idx}
            wrctl TLB_IDX, r12
            {mov32('r12', tag_a1)}
            wrctl TLB_TAG, r12
            {mov32('r12', ent_rw)}
            wrctl TLB_ENTRY, r12
            iret
        bad:
            {jmp_kseg('r12', 'bad')}
        '''
        # Note: jne check_store / jne bad jump to U16 addresses in page 0 (mapped R|X for ASID=1),
        # so let's keep the handler clean by putting TVEC at 0x00000200 (mapped R|X) OR using KSEG-only jumps.
        # Here page 0 is identity-mapped R|X for ASID=1, so both KSEG entry (0x80000200) and
        # U16 branch targets work seamlessly!
        prog = assemble(src, ISA)
        m = Machine(prog, mmu=True)
        res = m.run(5000, breakpoints=[0x80000000 | prog.symbols['done']])
        self.assertEqual(res.reason, 'breakpoint')
        self.assertEqual(m.registers[4], 0x11223344)  # initial load succeeded after refill
        self.assertEqual(m.registers[9], 0x11223344)  # store was suppressed on RO fault
        self.assertEqual(m.registers[6], 0xAABBCCDD)  # retried store succeeded after RW upgrade
        self.assertEqual(m.read(pa, 4), 0xAABBCCDD)

    def test_asid_isolation_same_va_different_pa(self):
        va = 0x00010000
        pa1 = 0x00020000
        pa2 = 0x00030000
        idx = (va >> 12) & 0x3FF

        src = f'''
            {mov32('r1', pa1)}
            mov r2, 111
            store_32 [r1], r2
            {mov32('r1', pa2)}
            mov r2, 222
            store_32 [r1], r2

            {map_boot_page(asid=1)}
            {mov32('r1', 0x80000200)}
            wrctl TVEC, r1
            mov r1, {STATUS_MMU_EN}
            wrctl STATUS, r1
            {jmp_kseg('r1', 'kstart')}

        kstart:
            ; Map VA for ASID=1 -> PA1
            mov r1, 1
            wrctl ASID, r1
            mov r1, {idx}
            wrctl TLB_IDX, r1
            {mov32('r1', make_tag(va, asid=1))}
            wrctl TLB_TAG, r1
            {mov32('r1', make_entry(pa1, TLB_PERM_R))}
            wrctl TLB_ENTRY, r1

            {mov32('r3', va)}
            load_32 r4, [r3]

            ; Switch to ASID=2 -> same VA must miss and handler maps PA2
            mov r1, 2
            wrctl ASID, r1
            load_32 r5, [r3]
        done:
            {jmp_kseg('r1', 'done')}

        @512
            ; Pure KSEG handler (no U16 branches, works under any ASID!)
            rdctl r10, CAUSE
            mov r11, {idx}
            wrctl TLB_IDX, r11
            {mov32('r11', make_tag(va, asid=2))}
            wrctl TLB_TAG, r11
            {mov32('r11', make_entry(pa2, TLB_PERM_R))}
            wrctl TLB_ENTRY, r11
            iret
        '''
        prog = assemble(src, ISA)
        m = Machine(prog, mmu=True)
        res = m.run(5000, breakpoints=[0x80000000 | prog.symbols['done']])
        self.assertEqual(res.reason, 'breakpoint')
        self.assertEqual(m.registers[10], CAUSE_DTLB_LOAD_FAULT)
        self.assertEqual(m.registers[4], 111)
        self.assertEqual(m.registers[5], 222)

    def test_user_mode_itlb_refill_priv_fault_and_syscall(self):
        user_va = 0x00004000
        user_idx = (user_va >> 12) & 0x3FF

        src = f'''
            {map_boot_page(asid=1)}
            {mov32('r1', 0x80000200)}
            wrctl TVEC, r1
            {mov32('r1', 0x80003000)}
            wrctl KSP, r1
            {mov32('r1', 0x00004FF0)}
            wrctl USP, r1
            mov r1, 1
            wrctl ASID, r1

            ; Enable MMU_EN | KSTACK | PUSER
            mov r1, {STATUS_MMU_EN | 2 | STATUS_PUSER}
            wrctl STATUS, r1
            {jmp_kseg('r1', 'launch_user')}

        launch_user:
            {mov32('r1', user_va)}
            wrctl EPC, r1
            iret

        @512
            ; Kernel exception handler (page 0 is mapped supervisor-only R|X for ASID=1)
            rdctl r10, CAUSE
            mov r11, {CAUSE_ITLB_FAULT}
            cmp r10, r11
            je on_itlb
            mov r11, {CAUSE_PRIV_FAULT}
            cmp r10, r11
            je on_priv
            mov r11, 3
            cmp r10, r11
            je on_syscall
        stuck:
            jmp stuck

        on_itlb:
            add r7, r7, 1
            mov r11, {user_idx}
            wrctl TLB_IDX, r11
            {mov32('r11', make_tag(user_va, asid=1))}
            wrctl TLB_TAG, r11
            {mov32('r11', make_entry(user_va, TLB_PERM_U | TLB_PERM_X | TLB_PERM_R))}
            wrctl TLB_ENTRY, r11
            iret

        on_priv:
            add r8, r8, 1
            rdctl r11, EPC
            add r11, r11, 4
            wrctl EPC, r11
            iret

        on_syscall:
            mov r9, r1
        done:
            jmp done

        @16384
            ; User program at PA/VA 0x00004000
            mov r1, 0
            wrctl ASID, r1          ; forbidden in USER mode -> PRIV_FAULT #1
            {mov32('r2', 0x80000000)}
            load_32 r3, [r2]        ; forbidden KSEG read in USER mode -> PRIV_FAULT #2
            mov r1, 42
            trap                    ; legal syscall -> CAUSE=3
        '''
        prog = assemble(src, ISA)
        m = Machine(prog, mmu=True)
        res = m.run(5000, breakpoints=[prog.symbols['done'], 0x80000000 | prog.symbols['done']])
        self.assertEqual(res.reason, 'breakpoint')
        self.assertEqual(m.registers[7], 1)   # 1 ITLB refill
        self.assertEqual(m.registers[8], 2)   # 2 PRIV_FAULTs (wrctl + KSEG load)
        self.assertEqual(m.registers[9], 42)  # syscall arg received
        self.assertFalse(bool(m.status & STATUS_USER))  # back in kernel mode


if __name__ == '__main__':
    unittest.main()
