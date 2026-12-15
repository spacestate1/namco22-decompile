"""snd_indirect.py -- code pointers kept in RAM by the M377xx sound programs, found statically (shared by tools/gen/snd_translate.py
and raverace/tools/gen/snd_translate.py; GitHub #62).

The C74 BIOS keeps per-voice and global hooks in RAM and calls them indirectly:
    LDM #$D8F2,$5A,X  (0x00D695)  ...  JMP ($005A,X)  (0x00D8EF)
    LDM #$BD6B,$01D6  (data ROM)  ...  PEA ret ; JMP ($01D6)
The static walk stops at an indirect jump, so a hook no scenario happened to run was left untranslated and TRAPPED -- the sound
stopped for good (Rave Racer, EXH*NOTE lap 3: "no translation for this address at 00D8F2 (M/X=0)").

A constant stored into a slot that a translated indirect jump reads is a target of that jump, at the M/X the jump runs with (a jump
keeps the flags). `PEA ret` directly before the jump is its return point: walked at the jump's M/X and at every M/X a known target
returns with. Stores are matched to jumps by slot and by indexing, so a data constant in an unrelated slot seeds nothing. A pointer
computed at run time is not found here and still needs coverage. This only ADDS (address, M/X) cases: every translated instruction is
the ROM's own bytes, decoded exactly.

WHOLE TABLES COPIED FROM ROM TO RAM AT BOOT (2026-12-15, Air Combat 22's mission 2: "no translation for this address at 00E34A"). The
Super 22 driver copies two tables of code pointers into RAM and calls through the copies:
    LDX #$0130 ; LDA $00ED93,X ; BEQ +6 ; STA $00,X ; INX ; INX ; BRA     the hooks at 0x0100 and the 47 MUSIC-DATA commands at 0x0130
    LDX #$00D8 ; LDA $C3D8,X ; STA $BEE2,X ; DEX ; DEX ; BPL              the hooks and the mailbox commands at 0xBEE2
The commands are dispatched with `AND #$00FF ; ASL ; ADC #$0130 ; PHX ; TAX ; LDA $00,X ; PLX ; PHA ; RTS` and `JMP ($BEE2,X)`. A command no
scenario's music contained was left untranslated and stopped the sound for good. ram_image() reads those copies statically; a jump
through a copied slot, an indexed jump into the copy and a push-and-RTS over it seed every pointer the copy can hold there.
"""

import os

_COPY_UP = bytes.fromhex('f006 9500 e8e8 80f4'.replace(' ', ''))        # after LDA long,X: BEQ +6 ; STA dp0,X ; INX ; INX ; BRA -12
_COPY_DOWN = bytes.fromhex('caca 10f6'.replace(' ', ''))                # after LDA a,X ; STA a,X: DEX ; DEX ; BPL -10


def ram_image(ins, source):
    """{RAM address: word} for the pointer tables the translated code copies from ROM at boot (the two loops above)"""
    img = {}
    for pc in ins:
        b, ram = source(pc, 17)
        if b is None or ram or len(b) < 13 or b[0] != 0xA2: continue             # LDX #imm (16-bit index)
        bank, x = pc & 0xFF0000, b[1] | b[2] << 8
        if len(b) >= 15 and b[3] == 0xBF and bytes(b[7:15]) == _COPY_UP:
            src = int.from_bytes(b[4:7], 'little')
            for k in range(256):
                wb, wram = source(src + x + 2 * k, 2)
                if wb is None or wram or not any(wb): break
                img[x + 2 * k] = bank | int.from_bytes(wb, 'little')
        elif b[3] == 0xBD and b[6] == 0x9D and bytes(b[9:13]) == _COPY_DOWN and x < 0x400:
            src, dst = bank | b[4] | b[5] << 8, b[7] | b[8] << 8
            for k in range(0, x + 1, 2):
                wb, wram = source(src + k, 2)
                if wb is None or wram: continue
                img[dst + k] = bank | int.from_bytes(wb, 'little')
    return img


def _run(img, base, limit=128):
    """the pointers of the copied table from RAM address base on"""
    out = []
    for k in range(limit):
        if base + 2 * k not in img: break
        out.append(img[base + 2 * k])
    return out


def _rts_table(pc, mx, b, n, source, decode):
    """ADC #table ; ... ; LDA $00,X ; PLX ; PHA ; RTS -> the M/X of the RTS, else None"""
    p, m, load, push = pc + n, mx, False, False
    for _ in range(8):
        bb, _r = source(p, 6)
        if bb is None: return None
        mn, ea, k, _p = decode(bb, m)
        if mn == 'LDA' and ea == 'DX': load = True
        elif mn == 'PHA' and load: push = True
        elif mn == 'RTS': return m if push else None
        elif mn not in ('PHX', 'PLX', 'TAX', 'ASL', 'CLC'): return None
        p += k
    return None


def _word_store(pc, mx, source, decode):
    """(slot, indexed, value) if the instruction at pc stores a 16-bit constant in memory, else None"""
    b, _ = source(pc, 7)
    if b is None or mx & 2: return None                     # M set: a one-byte store cannot hold a pointer
    mn, ea, n, _pre = decode(b, mx)
    if mn == 'LDM':
        if ea == 'LDM4': return b[1], False, int.from_bytes(b[2:4], 'little')
        if ea == 'LDM4X': return b[1], True, int.from_bytes(b[2:4], 'little')
        if ea == 'LDM5': return int.from_bytes(b[1:3], 'little'), False, int.from_bytes(b[3:5], 'little')
        if ea == 'LDM5X': return int.from_bytes(b[1:3], 'little'), True, int.from_bytes(b[3:5], 'little')
        return None
    if mn == 'LDA' and ea == 'IMM' and b[0] not in (0x42, 0x89):        # LDA #imm ; STA slot
        v = int.from_bytes(b[1:3], 'little')
        nb, _ = source((pc & 0xFF0000) | ((pc + n) & 0xFFFF), 6)
        if nb is None: return None
        mn2, ea2, _n2, _p2 = decode(nb, mx)
        if mn2 != 'STA': return None
        if ea2 == 'D': return nb[1], False, v
        if ea2 == 'DX': return nb[1], True, v
        if ea2 == 'A': return int.from_bytes(nb[1:3], 'little'), False, v
        if ea2 == 'AX': return int.from_bytes(nb[1:3], 'little'), True, v
    return None


def indirect_seeds(ins, source, decode, exits=None, log=None):
    """(address, M/X) pairs the RAM code pointers stored and jumped through by the instructions in `ins` ({pc: {mx: len}}) reach.
    exits(target, mx, 'RTS') -> set of M/X at the target's returns (snd_exits.py), for the return points of `PEA ret ; JMP (slot)`."""
    stores, sites, pea = {}, [], {}
    for pc in list(ins):
        for mx in list(ins[pc]):
            b, _ = source(pc, 6)
            if b is None: continue
            mn, ea, n, _pre = decode(b, mx)
            s = _word_store(pc, mx, source, decode)
            if s: stores.setdefault(s[:2], set()).add(s[2])
            if mn == 'PEA': pea[((pc & 0xFF0000) | ((pc + n) & 0xFFFF), mx)] = (pc & 0xFF0000) | int.from_bytes(b[1:3], 'little')
            if mn in ('JMP', 'JSR') and ea in ('AI', 'AXI'):
                sites.append((pc, mx, int.from_bytes(b[1:3], 'little'), ea == 'AXI', mn))
    out = set()
    img = {} if os.environ.get('SND_NO_RAMTAB') else ram_image(ins, source)      # SND_NO_RAMTAB=1: without the copied tables, for A/B
    if img:
        for pc in list(ins):
            for mx in list(ins[pc]):
                b, _ = source(pc, 6)
                if b is None: continue
                mn, ea, n, _pre = decode(b, mx)
                if mn != 'ADC' or ea != 'IMM' or mx & 2 or b[0] in (0x42, 0x89): continue
                table = int.from_bytes(b[1:3], 'little')
                if table not in img: continue
                m = _rts_table(pc, mx, b, n, source, decode)
                if m is None: continue
                for t in _run(img, table):
                    if source(t, 6)[0] is not None: out.add((t, m))
                if log: log(f'copied table {table:04X} (from {pc:06X} mx={mx}): {len(_run(img, table))} entries at M/X {m}')
    for pc, mx, slot, indexed, mn in sites:
        targets = set(stores.get((slot, indexed), ()))
        if slot in img: targets |= {t & 0xFFFF for t in (_run(img, slot) if indexed else [img[slot]])}
        targets = sorted(targets)
        for v in targets:
            t = (pc & 0xFF0000) | v
            if source(t, 6)[0] is None: continue
            out.add((t, mx))
            if log: log(f'{mn} {"($%04X,X)" % slot if indexed else "($%04X)" % slot} at {pc:06X} mx={mx} -> {t:06X}')
        ret = pea.get((pc, mx))
        if ret is None or mn != 'JMP': continue
        out.add((ret, mx))
        if exits:
            for v in targets:
                t = (pc & 0xFF0000) | v
                if source(t, 6)[0] is None: continue
                out.update((ret, m) for m in exits(t, mx, 'RTS'))
    return out
