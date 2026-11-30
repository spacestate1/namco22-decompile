#!/usr/bin/env python3
"""asca_jvs_seeds.py io.bin OUT.pcs -- the ASCA-3 board's JVS COMMAND HANDLERS as translation seeds (motoxgo/PLAN.md T4).
Its program dispatches a JVS command c (< 0x80) through the word table at 0x09E8 (0x0904: mov.w #h'09e8,r0 ; add.w r0,r5 ; mov.w @r5,r5 ;
beq ; jsr @r5 -- r5 = c * 2). The table is sparse (most commands are 0 = unsupported), so the H8 translator's table finder (6 consecutive
code addresses) does not see it, and attract coverage never ran the handlers a game in progress needs (0x30 decrease coins first: the
ASCA stopped at 0x0CAC the moment a credit was used). Writes every non-zero entry as an address line (no ROM bytes)."""
import sys
rom = open(sys.argv[1], 'rb').read()[:0x4000]
out = []
for c in range(0x80):
    a = 0x09E8 + 2 * c
    t = rom[a] << 8 | rom[a + 1]
    if t and not t & 1 and t < 0x4000: out.append(t)
open(sys.argv[2], 'w').write(''.join('%06X\n' % t for t in sorted(set(out))))
print('%d JVS command handlers' % len(set(out)), file=sys.stderr)
