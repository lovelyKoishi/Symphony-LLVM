#!/usr/bin/env python3
"""Current Symphony ISA assembler and machine-word reference executor.

Supports current ISA definitions, labels, const, @, U<n> and ASCII strings.
Does not claim full game ISA-language/include compatibility or gate-level timing.
"""
from __future__ import annotations
import argparse
import ast
import json
from collections import deque
from dataclasses import dataclass
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
MASK = 0xffffffff
RAM_SIZE = 1 << 24
IRQ_VECTOR = 0x100
IRQ_ENABLE = 1
IRQ_KERNEL_STACK = 2
STATUS_MMU_EN = 1 << 2
STATUS_USER = 1 << 3
STATUS_PIE = 1 << 4
STATUS_PUSER = 1 << 5
STATUS_MMU_MASK = IRQ_ENABLE | IRQ_KERNEL_STACK | STATUS_MMU_EN | STATUS_USER | STATUS_PIE | STATUS_PUSER
CTL_CAUSE, CTL_EPC, CTL_STATUS, CTL_TVEC, CTL_KSP, CTL_USP = range(6)
CTL_BADADDR, CTL_ASID, CTL_TLB_IDX, CTL_TLB_TAG, CTL_TLB_ENTRY = range(6, 11)
CAUSE_ITLB_FAULT, CAUSE_DTLB_LOAD_FAULT, CAUSE_DTLB_STORE_FAULT, CAUSE_PRIV_FAULT = 4, 5, 6, 7
TLB_SIZE = 1024
TLB_PERM_R, TLB_PERM_W, TLB_PERM_X, TLB_PERM_U = 1 << 20, 1 << 21, 1 << 22, 1 << 23
TIMER_SHIFT = 20

@dataclass
class Program:
    image: bytes
    symbols: dict[str, int]
    source_map: dict[int, tuple[int, str]]
    canonical: tuple[tuple[int, int], ...]
    events_isa: bool | None = None

@dataclass
class Result:
    reason: str
    steps: int
    exit_code: int

@dataclass
class Form:
    regex: re.Pattern
    fields: list[tuple[str, tuple[str, ...]]]
    bits: str


def clean_lines(source):
    """Recognize comments outside quoted strings; preserve original line numbers."""
    block = False
    for number, line in enumerate(source.splitlines(), 1):
        out = []; quote = False; escape = False; i = 0
        while i < len(line):
            if block:
                if line.startswith('*/', i): block = False; i += 2
                else: i += 1
                continue
            c = line[i]
            if quote:
                out.append(c)
                if escape: escape = False
                elif c == '\\': escape = True
                elif c == '"': quote = False
                i += 1; continue
            if line.startswith('/*', i): block = True; out.append(' '); i += 2; continue
            if c == ';' or line.startswith('//', i): break
            out.append(c)
            if c == '"': quote = True
            i += 1
        text = ''.join(out).strip()
        if text: yield number, text
    if block: raise ValueError('unterminated block comment')


def read_isa(path):
    lines = Path(path).read_text().splitlines()
    section = ''; field_name = ''; named_fields = {}; forms = []; canonical = []
    for i, line in enumerate(lines):
        line = line.strip()
        if line.startswith('['): section = line; continue
        if not line or line.startswith('#'): continue
        if section == '[fields]':
            if re.fullmatch(r'\w+', line):
                field_name = line
                named_fields.setdefault(field_name, {})
            elif field_name and re.fullmatch(r'\w+\s+[01]+', line):
                key, bits = line.split()
                named_fields[field_name][key] = int(bits, 2)
        if section != '[instructions]' or i + 1 >= len(lines): continue
        bits = ''.join(lines[i+1].split())
        if not re.fullmatch(r'[01a-z]+', bits) or len(bits) < 32: continue
        if len(bits) % 8: raise ValueError('ISA instruction is not byte-aligned')
        pattern = []; fields = []; end = 0
        for m in re.finditer(r'%([a-z]+)(?::U\d+)?\(([^)]+)\)', line):
            pattern.append(re.escape(line[end:m.start()]))
            pattern.append(r'([A-Za-z_][\w.]*|[-+]?(?:0[xX][\da-fA-F_]+|0[bB][01_]+|[\d_]+))')
            fields.append((m[1][0], tuple(part.strip() for part in m[2].split('|')))); end = m.end()
        pattern.append(re.escape(line[end:]))
        regex = re.compile(''.join(pattern).replace(r'\ ', r'\s*'))
        forms.append(Form(regex, fields, bits))
        # Multimachine aliases need no additional CPU decode rules.
        if len(bits) == 32:
            mask = int(''.join('1' if c in '01' else '0' for c in bits), 2)
            value = int(''.join(c if c in '01' else '0' for c in bits), 2)
            canonical.append((mask, value))
    if not forms or named_fields.get('register', {}).get('flags') != 15:
        raise ValueError('unsupported ISA definition')
    return named_fields, forms, tuple(set(canonical))


def number(text):
    text = text.replace('_', '')
    return int(text, 0) if text.lstrip('+-').lower().startswith(('0x', '0b')) else int(text, 10)


def ram_mib(value):
    size = int(value)
    if not 1 <= size <= 4095:
        raise argparse.ArgumentTypeError('RAM must be between 1 and 4095 MiB')
    return size << 20


def assemble(source: str, isa_path=ROOT / 'isa/spec.isa', *, ram_size=RAM_SIZE) -> Program:
    named_fields, forms, canonical = read_isa(isa_path)
    reserved_names = {name for members in named_fields.values() for name in members}
    aliases = {}; symbols = {}; instructions = []; pieces = []; source_map = {}; pc = 0
    def resolve_alias(value):
        seen = set()
        while value in aliases:
            if value in seen: raise ValueError('cyclic const: ' + value)
            seen.add(value); value = aliases[value]
        return value
    for line_number, line in clean_lines(source):
        try:
            if line.startswith('const '):
                m = re.fullmatch(r'const\s+(\w+)\s*=\s*(\S+)', line)
                if not m: raise ValueError('unsupported const syntax')
                if m[1] in aliases or m[1] in symbols or m[1] in reserved_names: raise ValueError('duplicate/reserved symbol: '+m[1])
                aliases[m[1]] = m[2]; resolve_alias(m[1]); continue
            if line.endswith(':'):
                name = line[:-1]
                if not re.fullmatch(r'[A-Za-z_][\w.]*', name): raise ValueError('invalid label')
                if name in symbols or name in aliases or name in reserved_names: raise ValueError('duplicate/reserved label: ' + name)
                symbols[name] = pc; continue
            if line.startswith('@'):
                address = number(line[1:].strip())
                if address < pc: raise ValueError('backward @ is unsupported')
                if address > ram_size: raise ValueError('image exceeds configured RAM')
                pc = address; continue
            data = re.fullmatch(r'U(\d+)\s+(\S+)', line)
            if data:
                w = int(data[1]); value = number(resolve_alias(data[2]))
                if not w or w % 8 or w > ram_size*8: raise ValueError('invalid raw-data width')
                if value < 0 or value.bit_length() > w: raise ValueError('raw-data value out of range')
                blob = value.to_bytes(w//8, 'big'); pieces.append((pc, blob)); pc += len(blob)
            elif line.startswith('"'):
                text = ast.literal_eval(line)
                if not isinstance(text, str): raise ValueError('invalid string')
                blob = text.encode('ascii'); pieces.append((pc, blob)); pc += len(blob)
            else:
                selected = None
                for form in forms:
                    m = form.regex.fullmatch(line)
                    if not m: continue
                    values = {}; valid = True
                    for (char, kinds), value in zip(form.fields, m.groups()):
                        value = resolve_alias(value)
                        named_value = next((named_fields[kind][value] for kind in kinds
                                            if value in named_fields.get(kind, {})), None)
                        if named_value is not None:
                            v = named_value
                        elif value in reserved_names:
                            valid = False
                            break
                        else:
                            try: v = number(value)
                            except ValueError:
                                if 'label' not in kinds: valid = False; break
                                v = value
                            else:
                                if 'immediate' not in kinds: valid = False; break
                        values[char] = v
                    if valid: selected = (form, values); break
                if selected is None: raise ValueError('no matching current-ISA form: ' + line)
                form, values = selected
                instructions.append((pc, form, values, line_number, line))
                size = len(form.bits)//8
                for delta in range(0, size, 4): source_map[pc+delta] = (line_number, line)
                pc += size
            if pc > ram_size: raise ValueError('image exceeds configured RAM')
        except (ValueError, SyntaxError) as exc:
            raise ValueError(f'assembly line {line_number}: {exc}') from exc
    image = bytearray(pc)
    for address, blob in pieces: image[address:address+len(blob)] = blob
    for address, form, values, lineno, line in instructions:
        fields = {}
        for char, value in values.items():
            if isinstance(value, str):
                if value not in symbols: raise ValueError(f'assembly line {lineno}: undefined label: {value}')
                value = symbols[value]
            w = form.bits.count(char)
            if value < 0 or value >= (1 << w): raise ValueError(f'assembly line {lineno}: {value} outside U{w}')
            fields[char] = iter(f'{value:0{w}b}')
        bits = ''.join(c if c in '01' else next(fields[c]) for c in form.bits)
        blob = int(bits, 2).to_bytes(len(bits)//8, 'big')
        image[address:address+len(blob)] = blob
    events_isa = any(form.regex.fullmatch('read_event r1') for form in forms)
    return Program(bytes(image), symbols, source_map, canonical, events_isa)


def s32(value):
    return value if value < 0x80000000 else value - (1 << 32)

class Machine:
    def __init__(self, program: Program, *, keyboard=(), inputs=(), input_events=(), time_ns=0,
                 persistent=None, profile=False, stack_top=None, irq=False, mmu=False,
                 ram_size=RAM_SIZE):
        if not 0 < ram_size < 1 << 32 or len(program.image) > ram_size:
            raise ValueError('invalid RAM size or image exceeds configured RAM')
        self.program = program
        self.memory = bytearray(ram_size)
        self.ram_mask = None if ram_size & (ram_size - 1) else ram_size - 1
        self.memory[:len(program.image)] = program.image
        self.registers = [0]*16
        self._verified_words = set()
        self.pc = 0; self.steps = 0
        self.keyboard = deque(keyboard); self.inputs = deque(inputs)
        self.input_events = deque(input_events)
        self.event_mask = 1  # default: listen to key_down (bit 0) only
        self.time_ns = time_ns; self.saved_time = 0
        self.screen = {}; self.outputs = []; self.events = []
        self.mmu = mmu
        self.irq = irq or mmu
        self.events_isa = (not self.irq or self.mmu) if program.events_isa is None else program.events_isa
        self.status = self.saved_ie = self.epc = self.cause = 0
        self.tvec = IRQ_VECTOR
        self.badaddr = self.asid = self.tlb_idx = self.tlb_tag = 0
        self.tlb_tags = [0] * TLB_SIZE
        self.tlb_entries = [0] * TLB_SIZE
        self.in_irq = self.use_ksp = False
        self.inactive_sp = 0
        self.timer_remaining = self.timer_bucket = 0
        self.timer_pending = False
        self.stats = dict(loads=0, stores=0, load_bytes=0, store_bytes=0,
                          branches=0, taken_branches=0, max_stack_bytes=0) if profile else None
        self.stack_top = ram_size if stack_top is None else stack_top
        self.stack_started = False
        # Explicit test device capacity, NOT a claim about hardware SSD size.
        self.persistent = persistent if persistent is not None else bytearray(1 << 20)

    def _time(self):
        return (self.time_ns(self.steps) if callable(self.time_ns) else self.time_ns) & ((1 << 64)-1)

    def _update_timer(self):
        if self.timer_remaining:
            bucket = self._time() >> TIMER_SHIFT
            elapsed = max(0, bucket - self.timer_bucket)
            self.timer_bucket = bucket
            self.timer_remaining = max(0, self.timer_remaining - elapsed)
            self.timer_pending = self.timer_remaining == 0

    def _swap_sp(self):
        self.registers[14], self.inactive_sp = self.inactive_sp, self.registers[14]

    def _enter_irq(self, cause, next_pc, *, badaddr=None):
        self.cause, self.epc = cause, next_pc & MASK
        if badaddr is not None:
            self.badaddr = badaddr & MASK
        self.saved_ie = self.status & IRQ_ENABLE
        if self.mmu:
            pie = STATUS_PIE if (self.status & IRQ_ENABLE) else 0
            puser = STATUS_PUSER if (self.status & STATUS_USER) else 0
            self.status = (self.status & ~(IRQ_ENABLE | STATUS_USER | STATUS_PIE | STATUS_PUSER)) | pie | puser
        else:
            self.status &= ~IRQ_ENABLE
        self.in_irq = True
        need_ksp = bool(self.status & IRQ_KERNEL_STACK)
        if need_ksp and not self.use_ksp:
            self.use_ksp = True
            self._swap_sp()
        return self.tvec

    def _return_irq(self):
        if not self.in_irq and not self.mmu:
            raise ValueError('iret outside an exception')
        if self.use_ksp:
            if not self.mmu or (self.status & STATUS_PUSER):
                self._swap_sp()
                self.use_ksp = False
        self.in_irq = False
        if self.mmu:
            ie = IRQ_ENABLE if (self.status & STATUS_PIE) else 0
            user = STATUS_USER if (self.status & STATUS_PUSER) else 0
            self.status = (self.status & ~(IRQ_ENABLE | STATUS_USER | STATUS_PIE | STATUS_PUSER)) | ie | user
            self.saved_ie = ie
        else:
            self.status = (self.status & ~IRQ_ENABLE) | self.saved_ie
        return self.epc

    def _read_control(self, index):
        sp = self.registers[14]
        ksp, usp = (sp, self.inactive_sp) if self.use_ksp else (self.inactive_sp, sp)
        if self.mmu:
            values = (self.cause, self.epc, self.status, self.tvec, ksp, usp,
                      self.badaddr, self.asid, self.tlb_idx, self.tlb_tag, 0)
        else:
            values = (self.cause, self.epc, self.status, IRQ_VECTOR, ksp, usp)
        return values[index] if index < len(values) else 0

    def _write_control(self, index, value):
        value &= MASK
        if index == CTL_EPC:
            self.epc = value
        elif index == CTL_STATUS:
            self.status = value & (STATUS_MMU_MASK if self.mmu else (IRQ_ENABLE | IRQ_KERNEL_STACK))
        elif index == CTL_TVEC and self.mmu:
            self.tvec = value
        elif index in (CTL_KSP, CTL_USP):
            if (index == CTL_KSP) == self.use_ksp:
                self.registers[14] = value
            else:
                self.inactive_sp = value
        elif self.mmu:
            if index == CTL_ASID:
                self.asid = value & 0xff
            elif index == CTL_TLB_IDX:
                self.tlb_idx = value & (TLB_SIZE - 1)
            elif index == CTL_TLB_TAG:
                self.tlb_tag = value
            elif index == CTL_TLB_ENTRY:
                self.tlb_tags[self.tlb_idx] = self.tlb_tag
                self.tlb_entries[self.tlb_idx] = value

    def _translate(self, vaddr, access):
        vaddr &= MASK
        if not (self.mmu and (self.status & STATUS_MMU_EN)):
            return vaddr, None
        is_user = bool(self.status & STATUS_USER)
        if vaddr & 0x80000000:
            if is_user:
                return None, (CAUSE_PRIV_FAULT, vaddr)
            if vaddr >= 0xFFFF0000:
                return vaddr, None
            return vaddr & 0x7FFFFFFF, None
        if access == 'exec' and (vaddr & 0xFFFFFFE0) == 0x00000060:
            return vaddr, None
        idx = (vaddr >> 12) & (TLB_SIZE - 1)
        tag = self.tlb_tags[idx]
        entry = self.tlb_entries[idx]
        valid = bool(tag & 0x80000000)
        is_global = bool(tag & 0x40000000)
        tag_asid = (tag >> 9) & 0xff
        tag_vpn_hi = tag & 0x1ff
        vpn_hi = (vaddr >> 22) & 0x1ff
        need_perm = (TLB_PERM_X if access == 'exec' else
                     TLB_PERM_R if access == 'load' else TLB_PERM_W)
        if is_user:
            need_perm |= TLB_PERM_U
        if valid and (is_global or tag_asid == self.asid) and tag_vpn_hi == vpn_hi and (entry & need_perm) == need_perm:
            return (((entry & 0xFFFFF) << 12) | (vaddr & 0xFFF)) & MASK, None
        cause = (CAUSE_ITLB_FAULT if access == 'exec' else
                 CAUSE_DTLB_LOAD_FAULT if access == 'load' else CAUSE_DTLB_STORE_FAULT)
        return None, (cause, vaddr)

    def read(self, address, size, persistent=False):
        if persistent:
            if address < 0 or address+size > len(self.persistent): raise ValueError('persistent address outside configured device')
            return int.from_bytes(self.persistent[address:address+size], 'big')
        result = 0
        mask = self.ram_mask
        if mask is not None:
            for i in range(size):
                result = (result << 8) | self.memory[(address+i) & mask]
        else:
            for i in range(size):
                result = (result << 8) | self.memory[(address+i) % len(self.memory)]
        return result

    def write(self, address, value, size, persistent=False):
        if persistent and (address < 0 or address+size > len(self.persistent)): raise ValueError('persistent address outside configured device')
        memory = self.persistent if persistent else self.memory
        mask = self.ram_mask
        for i in range(size):
            index = address+i
            if not persistent:
                index = index & mask if mask is not None else index % len(memory)
            memory[index] = (value >> (8*(size-1-i))) & 255

    def step(self):
        old_pc = self.pc
        if self.irq:
            self._update_timer()
        pc_phys, fault = self._translate(old_pc, 'exec')
        if fault is not None:
            self.pc = self._enter_irq(fault[0], old_pc, badaddr=fault[1])
            self.steps += 1
            return
        w = self.read(pc_phys, 4)
        if w not in self._verified_words:
            if not any(w & mask == value for mask, value in self.program.canonical):
                raise ValueError(f'unsupported encoding 0x{w:08x}')
            # Cache fetched words, so runtime code changes still reach validation.
            if len(self._verified_words) == 65536:
                self._verified_words.clear()
            self._verified_words.add(w)
        mode = (w >> 29) & 3; op = (w >> 24) & 15; d = (w >> 20) & 15
        r = self.registers; a = r[(w >> 16) & 15]
        b = w & 65535 if w & (1 << 28) else r[(w >> 8) & 15]
        if self.mmu and (self.status & STATUS_MMU_EN) and (self.status & STATUS_USER):
            if (mode == 0 and op in (1, 2, 3, 4, 5, 9, 10, 11)) or (mode == 3 and op in (3, 7)):
                self.pc = self._enter_irq(CAUSE_PRIV_FAULT, old_pc, badaddr=old_pc)
                self.steps += 1
                return
        next_pc = (old_pc + 4) & MASK
        result = None
        defer_irq = False
        if mode == 0:
            if self.events_isa:
                if op == 0: pass
                elif op == 1: result = self.inputs.popleft() if self.inputs else 0
                elif op == 2:
                    self.outputs.append(b); self.events.append((self.steps, old_pc, 'out', b))
                    if self.irq:
                        self.timer_remaining = b
                        self.timer_pending = False
                        self.timer_bucket = self._time() >> TIMER_SHIFT
                elif op == 3:
                    if not (0 <= a <= 4): raise ValueError('unverified screen setting index')
                    if a == 0 and b > 3: raise ValueError('unverified screen mode')
                    self.screen[a] = b; self.events.append((self.steps, old_pc, 'screen', a, b))
                elif op == 4:
                    result = 255 << 24
                    if self.input_events:
                        while self.input_events:
                            ev = self.input_events.popleft() & MASK
                            ev_type = ev >> 24
                            if ev_type <= 12 and ((self.event_mask >> ev_type) & 1):
                                result = ev
                                break
                    elif self.keyboard:
                        raw = self.keyboard.popleft()
                        ev_type = 0 if raw & 0x100 else 1
                        result = (ev_type << 24) | (raw & 0xff)
                elif op == 5:
                    self.event_mask = b & 0x3fff
                    self.events.append((self.steps, old_pc, 'set_events', b))
                elif op == 6:
                    self.saved_time = self._time()
                    result = self.saved_time & MASK
                elif op == 7: result = self.saved_time >> 32
                elif op == 8: result = old_pc
                elif not self.mmu:
                    raise ValueError('unsupported I/O opcode')
                elif op == 9:
                    defer_irq = True
                    next_pc = self._return_irq()
                elif op == 10:
                    result = self._read_control(w & 255)
                elif op == 11:
                    control = w & 255
                    self._write_control(control, a)
                    defer_irq = control == CTL_STATUS
                elif op == 12:
                    if self.in_irq:
                        raise ValueError('nested trap is unsupported')
                    next_pc = self._enter_irq(3, next_pc)
                else:
                    raise ValueError('unsupported I/O opcode')
            elif op == 0: pass
            elif op == 1: result = self.inputs.popleft() if self.inputs else 0
            elif op == 2:
                self.outputs.append(b); self.events.append((self.steps, old_pc, 'out', b))
                if self.irq:
                    self.timer_remaining = b
                    self.timer_pending = False
                    self.timer_bucket = self._time() >> TIMER_SHIFT
            elif op == 3: result = self.keyboard.popleft() if self.keyboard else 0
            elif op == 4:
                if not (0 <= a <= 4): raise ValueError('unverified screen setting index')
                if a == 0 and b > 3: raise ValueError('unverified screen mode')
                self.screen[a] = b; self.events.append((self.steps, old_pc, 'screen', a, b))
            elif op == 5:
                self.saved_time = self._time()
                result = self.saved_time & MASK
            elif op == 6: result = self.saved_time >> 32
            elif op == 7: result = old_pc
            elif not self.irq:
                raise ValueError('interrupt instruction requires IRQ mode')
            elif op == 8:
                defer_irq = True
                next_pc = self._return_irq()
            elif op == 9:
                result = self._read_control(w & 255)
            elif op == 10:
                control = w & 255
                self._write_control(control, a)
                defer_irq = control == CTL_STATUS
            elif op == 11:
                if self.in_irq:
                    raise ValueError('nested trap is unsupported')
                next_pc = self._enter_irq(3, next_pc)
            else:
                raise ValueError('unsupported I/O opcode')
        elif mode == 1:
            if op == 0: result = ~(a & b)
            elif op == 1: result = a | b
            elif op == 2: result = a & b
            elif op == 3: result = ~(a | b)
            elif op == 4: result = a + b
            elif op == 5: result = a - b
            elif op == 6: result = a ^ b
            elif op in (7, 8, 9):
                if b >= 32: raise ValueError('unverified shift count >=32')
                result = a << b if op == 7 else a >> b if op == 8 else s32(a) >> b
            elif op == 10: result = int(a == b) | (int(a < b) << 1) | (int(s32(a) < s32(b)) << 2)
            elif op == 12: result = a * b
            elif op in (13, 14):
                if b == 0: raise ValueError('unverified division/remainder by zero')
                result = a // b if op == 13 else a % b
            else: raise ValueError('unsupported ALU opcode')
        elif mode == 2:
            taken = bool(op & (a & 7)) != bool(op & 8)
            if taken: next_pc = b
            if self.stats is not None:
                self.stats['branches'] += 1
                self.stats['taken_branches'] += int(taken)
        elif mode == 3:
            size = (1, 2, 4, 4)[op & 3]
            is_persistent = op in (3, 7)
            if not is_persistent:
                paddr, fault = self._translate(b, 'load' if op < 4 else 'store')
                if fault is not None:
                    self.pc = self._enter_irq(fault[0], old_pc, badaddr=fault[1])
                    self.steps += 1
                    return
            else:
                paddr = b
            if self.stats is not None:
                self.stats['loads' if op < 4 else 'stores'] += 1
                self.stats['load_bytes' if op < 4 else 'store_bytes'] += size
            if op < 4: result = self.read(paddr, size, is_persistent)
            else: self.write(paddr, a, size, is_persistent)
        if result is not None and d: r[d] = result & MASK
        if self.irq and not defer_irq and not self.in_irq and self.status & IRQ_ENABLE:
            if self.timer_pending:
                next_pc = self._enter_irq(1, next_pc)
            elif self.keyboard or (self.mmu and self.input_events):
                next_pc = self._enter_irq(2, next_pc)
        r[0] = 0; self.pc = next_pc; self.steps += 1
        if self.stats is not None:
            if r[14] == self.stack_top:
                self.stack_started = True
            if self.stack_started:
                self.stats['max_stack_bytes'] = max(self.stats['max_stack_bytes'],
                                                    self.stack_top-r[14])

    def run(self, max_steps=1_000_000, *, stop_labels=('__sym_halt',), breakpoints=()):
        stops = set(breakpoints) | {self.program.symbols[n] for n in stop_labels if n in self.program.symbols}
        trap = self.program.symbols.get('__sym_trap')
        for _ in range(max_steps):
            if self.pc == trap: raise ValueError('guest reached LLVM unreachable trap')
            if self.pc in stops: return Result('breakpoint', self.steps, self.registers[1])
            try: self.step()
            except ValueError as exc:
                location = self.program.source_map.get(self.pc)
                raise ValueError(f'PC=0x{self.pc:08x}, step={self.steps}, source={location}: {exc}') from exc
        return Result('step-limit', self.steps, self.registers[1])


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    p.add_argument('--isa', type=Path)
    p.add_argument('--irq', action='store_true', help='enable the IRQ board and route OUT to the timer')
    p.add_argument('--mmu', action='store_true', help='enable Symphony MMU v1 (implies --irq and spec.mmu.isa)')
    p.add_argument('--step-ns', type=int, default=0, help='deterministic nanoseconds per simulated instruction')
    p.add_argument('--binary', type=Path, help='write big-endian assembled image')
    p.add_argument('--run', action='store_true')
    p.add_argument('--profile', action='store_true', help='report data accesses, branches and maximum stack depth')
    p.add_argument('--ram-mib', type=ram_mib, default=RAM_SIZE,
                   help='installed RAM in MiB (default 16)')
    p.add_argument('--stack-top', type=lambda s: int(s,0),
                   help='initial stack top used for profiling (default top of RAM)')
    p.add_argument('--max-steps', type=int, default=1_000_000)
    p.add_argument('--input', default='', help='comma-separated integer input values')
    p.add_argument('--keys', default='', help='comma-separated raw keyboard events')
    p.add_argument('--input-events', default='', help='comma-separated 32-bit packed input events (type<<24 | value)')
    p.add_argument('--persistent-image', type=Path, help='initial persistent memory contents')
    args = p.parse_args()
    if args.profile and not args.run: p.error('--profile requires --run')
    if args.step_ns < 0: p.error('--step-ns must be nonnegative')
    isa = args.isa or ROOT / ('isa/spec.mmu.isa' if args.mmu else 'isa/spec.irq.isa' if args.irq else 'isa/spec.isa')
    program = assemble(args.source.read_text(), isa, ram_size=args.ram_mib)
    if args.binary: args.binary.write_bytes(program.image)
    if args.run:
        values = lambda s: [number(v.strip()) for v in s.split(',') if v.strip()]
        persistent = bytearray(args.persistent_image.read_bytes()) if args.persistent_image else None
        machine = Machine(program, inputs=values(args.input), keyboard=values(args.keys),
                          input_events=values(args.input_events), persistent=persistent,
                          profile=args.profile, stack_top=args.stack_top, irq=args.irq, mmu=args.mmu,
                          ram_size=args.ram_mib,
                          time_ns=lambda step: step * args.step_ns)
        result = machine.run(args.max_steps)
        print(f'{result.reason}: steps={result.steps}, r1={result.exit_code}, pc=0x{machine.pc:x}')
        print('out:', ' '.join(str(v) for v in machine.outputs))
        if args.profile: print('profile:',json.dumps(machine.stats,sort_keys=True))
        if result.reason == 'step-limit': return 2
    else: print(f'assembled {len(program.image)} bytes, {len(program.symbols)} labels')
    return 0

if __name__ == '__main__':
    try: sys.exit(main())
    except (ValueError, OSError) as exc:
        print(f'symphony-machine: {exc}', file=sys.stderr); sys.exit(1)
