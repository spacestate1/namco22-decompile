#!/usr/bin/env python3
"""f2mc_translate.py -- TRANSLATES an F2MC-16 program (the Motocross Go! AMC board's MB90611A, motoxgo/PLAN.md T4) to C at build time.

    f2mc_translate.py ROM BASE PCS --name FUNC --out FILE.c

ROM is the program image mapped at BASE (hex); PCS lists the instruction addresses to translate (f2mc_walk.py's static walk: every
instruction reachable from the vectors -- the AMC program has no computed jumps). Each instruction becomes a block of C with its operands as
constants, its semantics those of MAME's F2MC-16 core (tc2/include/f2mc_cpu.h holds the shared helpers) and its cycle cost the one MAME
charges. Control passes between blocks with goto; an interrupt or the end of the slice returns to the dispatch, which takes the interrupt
(MAME master's rule) and switches on PCB:PC. An address that was not translated TRAPS (FUNC_trap). Nothing at run time reads the program's
code: FUNC_check(rom, size) tells whether a ROM image holds the bytes this was translated from.

Only the instruction forms the program uses are implemented; any other stops the translation with its address (add it from MAME's source).
"""
import argparse, sys

def s8(v): return v - 256 if v & 0x80 else v

class Ctx:
    def __init__(self, rom, base): self.rom, self.base = rom, base
    def b(self, a): return self.rom[a - self.base]
    def w(self, a): return self.b(a) | self.b(a + 1) << 8

REG8 = 'f2_rR(c, {r})'
def ld_a8(v): return f'c->acc = c->acc << 16 | (uint8_t)({v}); f2_nz8(c, (uint8_t)c->acc);'
def ld_a16(v): return f'c->acc = c->acc << 16 | (uint16_t)({v}); f2_nz16(c, (uint16_t)c->acc);'

def ea_addr(op, pfx, post=0, disp=None, rw7=False):
    """C statements computing `ea` for an @RWx form (MAME getRWbank); post = post-increment amount"""
    r = op & (1 if rw7 else (7 if disp is not None else 3))
    if rw7: off = f'(uint16_t)(f2_rRW(c, {r}) + f2_rRW(c, 7))'
    elif disp is not None: off = f'(uint16_t)(f2_rRW(c, {r}) + {disp})'
    else: off = f'f2_rRW(c, {r})'
    s = f'const uint16_t o = {off}; '
    if post: s += f'f2_wRW(c, {r}, (uint16_t)(o + {post})); '
    s += f'const uint32_t ea = f2_rwbank(c, {r}, o, {pfx});'
    return s

def decode(cx, pc):
    """-> (length, C body, cycles, kind, target)  kind: 'seq' | 'jmp' (target) | 'cond' (C condition, taken target, cycles taken)
       | 'call' (target) | 'dyn' (pc set in the body) | 'self' (loops on itself unless the body moves on)"""
    a = pc; pfx = -1; pfxname = None
    op = cx.b(a)
    if op in (0x04, 0x05, 0x06):
        pfxname = {0x04: 'c->pcb', 0x05: 'c->dtb', 0x06: 'c->adb'}[op]; a += 1; op = cx.b(a)
    P = pfxname if pfxname else '-1'
    n = a - pc                     # prefix bytes
    def imm8(k=1): return cx.b(a + k)
    def imm16(k=1): return cx.w(a + k)
    def L(k): return n + k
    if pfxname and op not in (0x71, 0x72, 0x73, 0x74, 0x75, 0x76):
        raise SystemExit(f'{pc:06X}: a bank prefix on opcode {op:02X} (not an @RW form): not implemented')
    # ---- one-byte-opcode instructions
    if op == 0x0a: return L(2), f'c->ps = (uint16_t)((c->ps & 0xE0FF) | {imm8() & 0x1F} << 8);', 2, 'seq', None
    if op == 0x0b: return L(1), 'const uint16_t t = f2_sub16(c, 0, (uint16_t)c->acc); c->acc = (c->acc & 0xFFFF0000u) | t; f2_nz16(c, t);', 2, 'seq', None
    if op == 0x14: return L(1), ('c->ps &= (uint16_t)~(F2_N | F2_Z); if (c->acc & 0x80) { c->acc |= 0xFF00; c->ps |= F2_N; } '
                                 'else { c->acc &= 0xFFFF00FFu; if ((c->acc & 0xFF) == 0) c->ps |= F2_Z; }'), 1, 'seq', None
    if op == 0x16: return L(1), 'c->acc = (c->acc & 0xFFFF0000u) | (uint16_t)((c->acc & 0xFF) << 8 | (c->acc >> 8 & 0xFF));', 3, 'seq', None
    if op == 0x1a: return L(2), f'c->ps = (uint16_t)((c->ps & 0x1FFF) | {imm8() & 7} << 13);', 2, 'seq', None
    if op == 0x24: return L(2), f'c->ps &= (uint16_t){imm8() | 0xFF80:#06x};', 3, 'seq', None
    if op == 0x25: return L(2), f'c->ps |= (uint16_t){imm8() & 0x7F:#04x};', 3, 'seq', None
    if op == 0x30: return L(2), f'c->acc = (c->acc & 0xFFFF0000u) | f2_add8(c, (uint8_t)c->acc, {imm8():#04x});', 2, 'seq', None
    if op == 0x33: return L(2), f'(void)f2_sub8(c, (uint8_t)c->acc, {imm8():#04x});', 2, 'seq', None
    if op == 0x34: return L(2), f'c->acc &= {imm8() | 0xFFFFFF00:#010x}u; f2_nz8(c, (uint8_t)c->acc); c->ps &= (uint16_t)~F2_V;', 2, 'seq', None
    if op == 0x35: return L(2), f'c->acc |= {imm8():#04x}; f2_nz8(c, (uint8_t)c->acc); c->ps &= (uint16_t)~F2_V;', 2, 'seq', None
    if op == 0x37: return L(1), 'c->acc ^= 0xFF; f2_nz8(c, (uint8_t)c->acc); c->ps &= (uint16_t)~F2_V;', 2, 'seq', None
    if op == 0x38: return L(3), f'c->acc = (c->acc & 0xFFFF0000u) | f2_add16(c, (uint16_t)c->acc, {imm16():#06x});', 2, 'seq', None
    if op == 0x39: return L(3), f'c->acc = (c->acc & 0xFFFF0000u) | f2_sub16(c, (uint16_t)c->acc, {imm16():#06x});', 2, 'seq', None
    if op == 0x3b: return L(3), f'(void)f2_sub16(c, (uint16_t)c->acc, {imm16():#06x});', 2, 'seq', None
    if op == 0x3c: return L(3), f'c->acc &= {imm16() | 0xFFFF0000:#010x}u; f2_nz16(c, (uint16_t)c->acc); c->ps &= (uint16_t)~F2_V;', 2, 'seq', None
    if op == 0x42: return L(2), ld_a8(f'{imm8():#04x}'), 2, 'seq', None
    if op == 0x47: return L(1), 'if (c->ps & F2_S) c->ssp = (uint16_t)c->acc; else c->usp = (uint16_t)c->acc;', 1, 'seq', None
    if op == 0x4a: return L(3), ld_a16(f'{imm16():#06x}'), 2, 'seq', None
    if op == 0x4c: return L(1), 'f2_push16(c, (uint16_t)c->acc);', 4, 'seq', None
    if op == 0x4f:
        m = imm8(); regs = [i for i in range(8) if m & (1 << i)]
        return L(2), ' '.join(f'f2_push16(c, f2_rRW(c, {i}));' for i in regs) or ';', (3 * len(regs) + 29) if m else 8, 'seq', None
    if op == 0x50: return L(2), ld_a8(f'f2_r8(c, {imm8():#04x})'), 3, 'seq', None
    if op == 0x51: return L(2), f'f2_w8(c, {imm8():#04x}, (uint8_t)c->acc); f2_nz8(c, (uint8_t)c->acc);', 3, 'seq', None
    if op == 0x54: return L(3), f'f2_w8(c, {imm8():#04x}, {imm8(2):#04x});', 5, 'seq', None
    if op == 0x56: return L(4), f'f2_w16(c, {imm8():#04x}, {cx.w(a + 2):#06x});', 5, 'seq', None
    if op == 0x58: return L(2), ld_a16(f'f2_r16(c, {imm8():#04x})'), 3, 'seq', None
    if op == 0x59: return L(2), f'f2_w16(c, {imm8():#04x}, (uint16_t)c->acc); f2_nz16(c, (uint16_t)c->acc);', 3, 'seq', None
    if op == 0x5c: return L(1), 'c->acc = c->acc << 16 | f2_pull16(c);', 3, 'seq', None
    if op == 0x5f:
        m = imm8(); regs = [i for i in range(7, -1, -1) if m & (1 << i)]
        return L(2), ' '.join(f'f2_wRW(c, {i}, f2_pull16(c));' for i in regs) or ';', (3 * len(regs)) if m else 7, 'seq', None
    if op == 0x60: return L(2), '', 4, 'jmp', (pc + L(2) + s8(imm8())) & 0xFFFF | (pc & 0xFF0000)
    if op == 0x62: return L(3), '', 3, 'jmp', imm16() | (pc & 0xFF0000)
    if op == 0x64: return L(3), f'f2_push16(c, {(pc + L(3)) & 0xFFFF:#06x});', 6, 'call', imm16() | (pc & 0xFF0000)
    if op == 0x67: return L(1), 'c->pc = f2_pull16(c);', 4, 'dyn', None
    if op == 0x6b: return L(1), 'f2_reti(c);', 17, 'dyn', None
    if 0x80 <= op <= 0x87: return L(1), ld_a8(f'f2_rR(c, {op & 7})'), 2, 'seq', None
    if 0x88 <= op <= 0x8f: return L(1), ld_a16(f'f2_rRW(c, {op & 7})'), 2, 'seq', None
    if 0x90 <= op <= 0x97: return L(1), f'f2_wR(c, {op & 7}, (uint8_t)c->acc); f2_nz8(c, (uint8_t)c->acc);', 2, 'seq', None
    if 0x98 <= op <= 0x9f: return L(1), f'f2_wRW(c, {op & 7}, (uint16_t)c->acc); f2_nz16(c, (uint16_t)c->acc);', 2, 'seq', None
    if 0xa0 <= op <= 0xa7: return L(2), f'f2_wR(c, {op & 7}, {imm8():#04x}); f2_nz8(c, {imm8():#04x});', 2, 'seq', None
    if 0xa8 <= op <= 0xaf: return L(3), f'f2_wRW(c, {op & 7}, {imm16():#06x}); f2_nz16(c, {imm16():#06x});', 2, 'seq', None
    if 0xf0 <= op <= 0xf3:
        cond = {0xf0: '(c->ps & F2_Z)', 0xf1: '!(c->ps & F2_Z)', 0xf2: '(c->ps & F2_C)', 0xf3: '!(c->ps & F2_C)'}[op]
        return L(2), '', 3, ('cond', cond, 4), (pc + L(2) + s8(imm8())) & 0xFFFF | (pc & 0xFF0000)
    # ---- 0x6C: bit operations on an I/O address (bank 0)
    if op == 0x6c:
        o = imm8(); bit = o & 7; io = cx.b(a + 2); mask = 1 << bit
        k = o & 0xF8
        if k == 0x00: return L(3), f'c->acc &= 0xFFFF0000u; if (f2_r8(c, {io:#04x}) & {mask:#04x}) c->acc |= 0xFF; f2_nz8(c, (uint8_t)c->acc);', 4, 'seq', None
        if k == 0x20: return L(3), (f'uint8_t t = f2_r8(c, {io:#04x}); if (c->acc & 0xFF) t |= {mask:#04x}; else t &= (uint8_t)~{mask:#04x}; '
                                    f'f2_w8(c, {io:#04x}, t); f2_nz8(c, (uint8_t)c->acc);'), 6, 'seq', None
        if k == 0x40: return L(3), f'c->rmw = 1; f2_w8(c, {io:#04x}, (uint8_t)(f2_r8(c, {io:#04x}) & ~{mask:#04x})); c->rmw = 0;', 7, 'seq', None
        if k == 0x60: return L(3), f'c->rmw = 1; f2_w8(c, {io:#04x}, (uint8_t)(f2_r8(c, {io:#04x}) | {mask:#04x})); c->rmw = 0;', 7, 'seq', None
        if k in (0x80, 0xa0):      # BBC / BBS io:bp, rel: Z = the bit is clear; taken costs one more
            tgt = (pc + L(4) + s8(cx.b(a + 3))) & 0xFFFF | (pc & 0xFF0000)
            body = f'const int bitset = (f2_r8(c, {io:#04x}) & {mask:#04x}) != 0; c->ps &= (uint16_t)~F2_Z; if (!bitset) c->ps |= F2_Z;'
            return L(4), body, 6, ('cond', 'bitset' if k == 0xa0 else '!bitset', 7), tgt
        if k == 0xc0:              # WBTS io:bp -- waits (repeats) until the bit is set
            return L(3), f'const int done = (f2_r8(c, {io:#04x}) & {mask:#04x}) != 0;', 4, ('wait', 'done'), None
        raise SystemExit(f'{pc:06X}: 6C {o:02X} not implemented')
    if op == 0x6f:
        o = imm8()
        if o == 0x0c: return L(2), ('const uint8_t cnt = f2_rR(c, 0); if (cnt == 0) c->budget -= 6; else { uint16_t t = (uint16_t)c->acc; '
                                    'for (unsigned k = 0; k < cnt; k++) { c->ps &= (uint16_t)~F2_C; if (t & 0x8000) c->ps |= F2_C; t = (uint16_t)(t << 1); c->budget -= 5; } '
                                    'f2_nz16(c, t); c->acc = (c->acc & 0xFFFF0000u) | t; }'), 0, 'seq', None
        if o in (0x10, 0x11, 0x12): return L(2), f'c->{ {0x10: "dtb", 0x11: "adb", 0x12: "ssb"}[o] } = (uint8_t)c->acc;', 1, 'seq', None
        raise SystemExit(f'{pc:06X}: 6F {o:02X} not implemented')
    # ---- 0x71-0x76: ea forms
    if 0x71 <= op <= 0x76:
        o = imm8()
        g = (op, o)
        if op == 0x71:
            if 0xc8 <= o <= 0xcb: return L(3), ea_addr(o, P) + f' f2_w8(c, ea, {cx.b(a+2):#04x}); f2_nz8(c, {cx.b(a+2):#04x});', 6, 'seq', None
            if 0xcc <= o <= 0xcf: return L(3), ea_addr(o, P, post=1) + f' f2_w8(c, ea, {cx.b(a+2):#04x}); f2_nz8(c, {cx.b(a+2):#04x});', 8, 'seq', None
            if 0xd0 <= o <= 0xd7: return L(4), ea_addr(o, P, disp=s8(cx.b(a+2))) + f' f2_w8(c, ea, {cx.b(a+3):#04x}); f2_nz8(c, {cx.b(a+3):#04x});', 6, 'seq', None
            if o in (0xdc, 0xdd): return L(3), ea_addr(o, P, rw7=True) + f' f2_w8(c, ea, {cx.b(a+2):#04x}); f2_nz8(c, {cx.b(a+2):#04x});', 8, 'seq', None
        if op == 0x72:
            if 0x40 <= o <= 0x47: return L(2), f'f2_wR(c, {o & 7}, f2_inc8(c, f2_rR(c, {o & 7})));', 3, 'seq', None
            if 0x48 <= o <= 0x4b: return L(2), ea_addr(o, P) + ' c->rmw = 1; f2_w8(c, ea, f2_inc8(c, f2_r8(c, ea))); c->rmw = 0;', 7, 'seq', None
            if 0x50 <= o <= 0x57: return L(3), ea_addr(o, P, disp=s8(cx.b(a+2))) + ' c->rmw = 1; f2_w8(c, ea, f2_inc8(c, f2_r8(c, ea))); c->rmw = 0;', 7, 'seq', None
            if 0x60 <= o <= 0x67: return L(2), f'f2_wR(c, {o & 7}, f2_dec8(c, f2_rR(c, {o & 7})));', 3, 'seq', None
            if 0x68 <= o <= 0x6b: return L(2), ea_addr(o, P) + ' c->rmw = 1; f2_w8(c, ea, f2_dec8(c, f2_r8(c, ea))); c->rmw = 0;', 7, 'seq', None
            if 0x88 <= o <= 0x8b: return L(2), ea_addr(o, P) + ' ' + ld_a8('f2_r8(c, ea)'), 5, 'seq', None
            if 0x8c <= o <= 0x8f: return L(2), ea_addr(o, P, post=1) + ' ' + ld_a8('f2_r8(c, ea)'), 7, 'seq', None
            if 0x90 <= o <= 0x97: return L(3), ea_addr(o, P, disp=s8(cx.b(a+2))) + ' ' + ld_a8('f2_r8(c, ea)'), 5, 'seq', None
            if o in (0x9c, 0x9d): return L(2), ea_addr(o, P, rw7=True) + ' ' + ld_a8('f2_r8(c, ea)'), 7, 'seq', None
            st = ' f2_w8(c, ea, (uint8_t)c->acc); f2_nz8(c, (uint8_t)c->acc);'
            if 0xa8 <= o <= 0xab: return L(2), ea_addr(o, P) + st, 5, 'seq', None
            if 0xac <= o <= 0xaf: return L(2), ea_addr(o, P, post=1) + st, 7, 'seq', None
            if 0xb0 <= o <= 0xb7: return L(3), ea_addr(o, P, disp=s8(cx.b(a+2))) + st, 5, 'seq', None
            if o in (0xbc, 0xbd): return L(2), ea_addr(o, P, rw7=True) + st, 7, 'seq', None
        if op == 0x73:
            if 0x40 <= o <= 0x47: return L(2), f'f2_wRW(c, {o & 7}, f2_inc16(c, f2_rRW(c, {o & 7})));', 3, 'seq', None
            if 0x48 <= o <= 0x4b: return L(2), ea_addr(o, P) + ' c->rmw = 1; f2_w16(c, ea, f2_inc16(c, f2_r16(c, ea))); c->rmw = 0;', 5, 'seq', None
            if 0x60 <= o <= 0x67: return L(2), f'f2_wRW(c, {o & 7}, f2_dec16(c, f2_rRW(c, {o & 7})));', 3, 'seq', None
            if 0x68 <= o <= 0x6b: return L(2), ea_addr(o, P) + ' c->rmw = 1; f2_w16(c, ea, f2_dec16(c, f2_r16(c, ea))); c->rmw = 0;', 5, 'seq', None
            if 0x88 <= o <= 0x8b: return L(2), ea_addr(o, P) + ' ' + ld_a16('f2_r16(c, ea)'), 5, 'seq', None
            if 0x8c <= o <= 0x8f: return L(2), ea_addr(o, P, post=2) + ' ' + ld_a16('f2_r16(c, ea)'), 7, 'seq', None
            st = ' f2_w16(c, ea, (uint16_t)c->acc); f2_nz16(c, (uint16_t)c->acc);'
            if 0xa8 <= o <= 0xab: return L(2), ea_addr(o, P) + st, 5, 'seq', None
            if 0xac <= o <= 0xaf: return L(2), ea_addr(o, P, post=2) + st, 7, 'seq', None
            if o in (0xbc, 0xbd): return L(2), ea_addr(o, P, rw7=True) + st, 7, 'seq', None
            if 0xc8 <= o <= 0xcb: return L(4), ea_addr(o, P) + f' f2_w16(c, ea, {cx.w(a+2):#06x});', 6, 'seq', None
            if 0xcc <= o <= 0xcf: return L(4), ea_addr(o, P, post=2) + f' f2_w16(c, ea, {cx.w(a+2):#06x});', 8, 'seq', None
        if op == 0x74:
            if 0x60 <= o <= 0x67: return L(2), f'(void)f2_sub8(c, (uint8_t)c->acc, f2_rR(c, {o & 7}));', 2, 'seq', None
            if 0xa0 <= o <= 0xa7: return L(2), f'c->acc |= f2_rR(c, {o & 7}); f2_nz8(c, (uint8_t)c->acc); c->ps &= (uint16_t)~F2_V;', 3, 'seq', None
            if 0xa8 <= o <= 0xab: return L(2), ea_addr(o, P) + ' c->acc |= f2_r8(c, ea); f2_nz8(c, (uint8_t)c->acc); c->ps &= (uint16_t)~F2_V;', 6, 'seq', None
        if op == 0x75:
            if 0x00 <= o <= 0x07: return L(2), f'f2_wR(c, {o & 7}, f2_add8(c, f2_rR(c, {o & 7}), (uint8_t)c->acc));', 3, 'seq', None
            if 0x08 <= o <= 0x0b: return L(2), ea_addr(o, P) + ' c->rmw = 1; f2_w8(c, ea, f2_add8(c, f2_r8(c, ea), (uint8_t)c->acc)); c->rmw = 0;', 7, 'seq', None
        if op == 0x76:
            if 0x08 <= o <= 0x0b: return L(2), ea_addr(o, P) + ' const uint16_t t = f2_r16(c, ea); c->acc = (c->acc & 0xFFFF0000u) | f2_add16(c, (uint16_t)c->acc, t);', 5, 'seq', None
            if 0xa8 <= o <= 0xab: return L(2), ea_addr(o, P) + ' c->acc |= f2_r16(c, ea); f2_nz16(c, (uint16_t)c->acc); c->ps &= (uint16_t)~F2_V;', 6, 'seq', None
        raise SystemExit(f'{pc:06X}: {op:02X} {o:02X} not implemented')
    if op == 0x7a:
        o = imm8()
        if (o & 0x18) == 0: return L(2), f'const uint8_t t = f2_rR(c, {o & 7}); f2_wR(c, {(o >> 5) & 7}, t); f2_nz8(c, t);', 3, 'seq', None
        raise SystemExit(f'{pc:06X}: 7A {o:02X} not implemented')
    if op == 0x7b:
        o = imm8()
        if (o & 0x18) == 0: return L(2), f'const uint16_t t = f2_rRW(c, {o & 7}); f2_wRW(c, {(o >> 5) & 7}, t); f2_nz16(c, t);', 4, 'seq', None
        raise SystemExit(f'{pc:06X}: 7B {o:02X} not implemented')
    raise SystemExit(f'{pc:06X}: opcode {op:02X} not implemented')

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('rom'); ap.add_argument('base'); ap.add_argument('pcs')
    ap.add_argument('--name', default='amc_run'); ap.add_argument('--out', required=True)
    a = ap.parse_args()
    rom = open(a.rom, 'rb').read(); base = int(a.base, 16); cx = Ctx(rom, base)
    pcs = sorted({int(l.split()[0], 16) for l in open(a.pcs) if l.strip() and not l.startswith('#')})
    pset = set(pcs)
    N = a.name
    out = []; code_bytes = bytearray(); spans = []
    def lab(t): return f'L_{t:06X}'
    def go(t): return f'NEXT({lab(t)});' if t in pset else 'goto dispatch;'
    PFX = {0x04: 'c->pcb', 0x05: 'c->dtb', 0x06: 'c->adb'}
    prefixed = []
    for pc in pcs:
        ln, body, cyc, kind, tgt = decode(cx, pc)
        pf = PFX.get(cx.b(pc))
        if pf:
            # MAME executes a prefix as a step of its own, costing nothing, and checks the budget between it and the instruction: entered
            # with no budget left (an interrupt acknowledge -- an EI2OS transfer -- used the slice up), only the prefix runs and the slice
            # ends with it pending; the next slice resumes after it with interrupts held off (f2mc_cpu.prefix; the dispatch)
            body_pending = body.replace(pf, '(uint8_t)c->prefix')
            prefixed.append(pc)
        spans.append((pc, ln)); code_bytes += rom[pc - base:pc - base + ln]
        nxt = (pc + ln) & 0xFFFF; nxt24 = (pc & 0xFF0000) | nxt
        s = f'{lab(pc)}: {{ ' + (f'if (c->budget <= 0) {{ c->prefix = {pf}; c->pc = {(pc + 1) & 0xFFFF:#06x}; return; }} ' if pf else '') + f'{body} '
        if kind == 'seq': s += f'c->pc = {nxt:#06x}; c->budget -= {cyc}; {go(nxt24)} }}'
        elif kind == 'jmp': s += f'c->pc = {tgt & 0xFFFF:#06x}; c->budget -= {cyc}; {go(tgt)} }}'
        elif kind == 'call': s += f'c->pc = {tgt & 0xFFFF:#06x}; c->budget -= {cyc}; {go(tgt)} }}'
        elif kind == 'dyn': s += f'c->budget -= {cyc}; goto dispatch; }}'
        elif kind[0] == 'cond':
            _, cond, cyc_t = kind
            s += (f'if ({cond}) {{ c->pc = {tgt & 0xFFFF:#06x}; c->budget -= {cyc_t}; {go(tgt)} }} '
                  f'c->pc = {nxt:#06x}; c->budget -= {cyc}; {go(nxt24)} }}')
        elif kind[0] == 'wait':
            s += f'c->budget -= {cyc}; if ({kind[1]}) {{ c->pc = {nxt:#06x}; {go(nxt24)} }} {go(pc)} }}'
        out.append(s)
        if pf:
            s2 = s.replace(f'{lab(pc)}: {{ if (c->budget <= 0) {{ c->prefix = {pf}; c->pc = {(pc + 1) & 0xFFFF:#06x}; return; }} {body} ',
                           f'{lab(pc)}_P: {{ {body_pending} c->prefix = -1; ', 1)
            assert s2 != s
            out.append(s2)
    h = 0xcbf29ce484222325
    for x in code_bytes: h = ((h ^ x) * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
    with open(a.out, 'w') as f:
        f.write(f'/* GENERATED by tools/f2mc16/f2mc_translate.py from {a.pcs} -- {len(pcs)} instructions translated. Do not edit. */\n')
        f.write('#include <stdint.h>\n#include <stddef.h>\n#include "f2mc_cpu.h"\n')
        f.write(f'void {N}_trap(f2mc_cpu *c);\n')
        f.write('#define NEXT(l) do { if (c->budget <= 0 || ((c->ps & F2_I) && c->irq_level < (c->ps >> 13))) goto dispatch; goto l; } while (0)\n')
        # the code check: the ROM given at run time must hold, at every translated instruction, the bytes this was translated from
        f.write(f'static const struct {{ uint32_t a; uint8_t n; }} {N}_spans[] = {{\n')
        for i in range(0, len(spans), 8):
            f.write('    ' + ' '.join(f'{{{p:#08x}, {l}}},' for p, l in spans[i:i+8]) + '\n')
        f.write('};\n')
        f.write(f'/* the ROM image (mapped at {base:#08x}) must hold the bytes that were translated: FNV-1a 64 of them, in address order */\n')
        f.write(f'int {N}_check(const uint8_t *rom, uint32_t size)\n{{\n'
                f'    uint64_t h = 0xcbf29ce484222325ull;\n'
                f'    for (size_t i = 0; i < sizeof {N}_spans / sizeof {N}_spans[0]; i++) {{\n'
                f'        const uint32_t o = {N}_spans[i].a - {base:#x}u; if (o + {N}_spans[i].n > size) return 0;\n'
                f'        for (unsigned k = 0; k < {N}_spans[i].n; k++) h = (h ^ rom[o + k]) * 0x100000001b3ull; }}\n'
                f'    return h == {h:#018x}ull;\n}}\n')
        f.write(f'void {N}(f2mc_cpu *c)\n{{\ndispatch:\n    if (c->budget <= 0 || c->trapped) return;\n'
                '    if (c->prefix >= 0) {               /* a prefix ran alone at the end of the last slice: the instruction after it, no interrupt */\n'
                '        switch ((uint32_t)c->pcb << 16 | c->pc) {\n')
        for pc in prefixed: f.write(f'        case {(pc & 0xFF0000) | ((pc + 1) & 0xFFFF):#08x}: goto {lab(pc)}_P;\n')
        f.write(f'        default: {N}_trap(c); return;\n        }}\n    }}\n    f2_check_irq(c);\n'
                '    switch ((uint32_t)c->pcb << 16 | c->pc) {\n')
        for pc in pcs: f.write(f'    case {pc:#08x}: goto {lab(pc)};\n')
        f.write(f'    default: {N}_trap(c); return;\n    }}\n')
        for s in out: f.write(s + '\n')
        f.write('}\n')
    print(f'f2mc_translate: {len(pcs)} instructions -> {a.out} (code hash {h:016x})')

if __name__ == '__main__':
    main()
