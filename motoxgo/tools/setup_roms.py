#!/usr/bin/env python3
"""setup_roms.py [ZIP-or-FOLDER ...] -- unpack MAME's motoxgo.zip (Motocross Go!, World, MG3 Ver. A) into extracted/, every chip
checked by name, size and MAME's CRC32 (namcos23.cpp ROM_START(motoxgo); asca-3a.ic14 is the JVS board namco_asca3a's H8/3334).
Duplicate board positions (mg1cg*.5x, mg1ccr*.7k/7m) are not needed.  --check: exit 0 if extracted/ is complete"""
import os, sys, zipfile, zlib
CHIPS = {"mg3vera.ic2": (0x200000, 0x1bf06f00), "mg3vera.ic1": (0x200000, 0xf5e6e25b), "mg3vera.ic3": (0x80000, 0x9e3d46a8),
         "mg1prog0a.3a": (0x20000, 0xb2b5be8f), "asca-3a.ic14": (0x40000, 0x8e9266e5),
         "mg1mtah.2j": (0x800000, 0x845f4768), "mg1mtal.2h": (0x800000, 0xfdad0f0a),
         "mg1cgll.4m": (0x800000, 0x175dfe34), "mg1cglm.4k": (0x800000, 0xb3e648e7), "mg1cgum.4j": (0x800000, 0x46a77d73),
         "mg1ccrl.7f": (0x400000, 0x5372e300), "mg1ccrh.7e": (0x200000, 0x2e77597d),
         "mg1pt0h.7a": (0x400000, 0xc9ba1b47), "mg1pt0l.7c": (0x400000, 0x3b9e95d3), "mg1pt1h.5a": (0x400000, 0x8d4f7097),
         "mg1pt1l.5c": (0x400000, 0x0dd2f358), "mg1wavel.2c": (0x800000, 0xf78b1b4d), "mg1waveh.2a": (0x800000, 0x8cb73877)}
DEST = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "extracted")
def complete():
    return all(os.path.isfile(os.path.join(DEST, n)) and os.path.getsize(os.path.join(DEST, n)) == s for n, (s, _) in CHIPS.items())
args = sys.argv[1:]
if args == ["--check"]: sys.exit(0 if complete() else 1)
if not args: args = [p for p in (".", "roms", os.path.expanduser("~/Downloads")) if os.path.exists(p)]
os.makedirs(DEST, exist_ok=True)
for a in args:
    paths = [os.path.join(a, f) for f in sorted(os.listdir(a)) if f.lower() == "motoxgo.zip"] if os.path.isdir(a) else [a]
    for p in paths:
        try:
            with zipfile.ZipFile(p) as z:
                for i in z.infolist():
                    n = i.filename.lower()
                    if n not in CHIPS: continue          # top level only: subfolders are the other versions
                    d = z.read(i); size, crc = CHIPS[n]
                    if len(d) != size or zlib.crc32(d) & 0xFFFFFFFF != crc: print(f"  {n}: wrong size or CRC -- skipped"); continue
                    open(os.path.join(DEST, n), "wb").write(d)
        except (zipfile.BadZipFile, OSError) as e: print(f"{p}: {e}")
if complete(): print(f"ROMs ready in {DEST} ({len(CHIPS)} chips)"); sys.exit(0)
print("Still missing: " + ", ".join(n for n in CHIPS if not os.path.isfile(os.path.join(DEST, n))))
print("Give the path to MAME's motoxgo.zip:  python3 tools/setup_roms.py /path/to/motoxgo.zip"); sys.exit(1)
