#!/usr/bin/env python3
"""Put Starblade's ROM files where the game looks for them and build its two 68000 program images.

    python3 tools/setup_roms.py /path/to/starblad.zip /path/to/namcoc67.zip /path/to/namcoc68.zip
    python3 tools/setup_roms.py /path/to/folder-with-the-zips  (a folder holding the three zips)
    python3 tools/setup_roms.py --check                         exit 0 if extracted/ is already complete (build.sh)

Set: MAME `starblad` (Starblade ST2, World), namco/namcos21_c67.cpp -- Namco System 21, the board Cyber Sled runs on (../cybsled).
The starbladj/ files in the zip are the ST1 (Japan) master program and are not used.

Every chip is checked by name, size AND CRC32 (MAME -listxml starblad / namcoc67 / namcoc68) before anything is written.
Builds (MAME ROM_LOAD16_BYTE: the 'u' chip is the EVEN byte of each word, the 'l' chip the ODD byte):
  starblade_master.bin  1 MB    master 68000 program (st2_mpu/l)
  starblade_slave.bin   512 KB  slave 68000 program  (st1-sp-u/l)
  starblade_data.bin    256 KB  the shared data ROM  (st1-data-u/l; MAME maps a 1 MB window)
Starblade has no extra data ROM (MAME: the "edata" region is erased to 0xFF). The other chips are written as they are.
"""
import os, sys, zlib, zipfile

# (region, name, offset in its region, size, crc32) -- from MAME -listxml starblad
CHIPS = [
    ("maincpu", "st2_mpu.mpru", 0x0, 0x80000, 0x35bc9e4a),
    ("maincpu", "st2_mpl.mprl", 0x1, 0x80000, 0x193e641b),
    ("slave", "st1-sp-u.bin", 0x0, 0x40000, 0x9f9a55db),
    ("slave", "st1-sp-l.bin", 0x1, 0x40000, 0xacbe39c7),
    ("audiocpu", "st1-snd0.bin", 0x0, 0x20000, 0xc0e934a3),
    ("c355spr", "st1-obj0.bin", 0x0, 0x80000, 0x5d42c71e),
    ("c355spr", "st1-obj1.bin", 0x1, 0x80000, 0xc98011ad),
    ("c355spr", "st1-obj2.bin", 0x2, 0x80000, 0x6cf5b608),
    ("c355spr", "st1-obj3.bin", 0x3, 0x80000, 0xcdc195bb),
    ("data", "st1-data-u.bin", 0x0, 0x20000, 0x2433e911),
    ("data", "st1-data-l.bin", 0x1, 0x20000, 0x4a2cc252),
    ("namcos21dsp_c67:point24", "st1-pt0-h.bin", 0x1, 0x80000, 0x84eb355f),
    ("namcos21dsp_c67:point24", "st1-pt0-u.bin", 0x2, 0x80000, 0x1956cd0a),
    ("namcos21dsp_c67:point24", "st1-pt0-l.bin", 0x3, 0x80000, 0xff577049),
    ("namcos21dsp_c67:point24", "st1-pt1-h.bin", 0x200001, 0x80000, 0x96b1bd7d),
    ("namcos21dsp_c67:point24", "st1-pt1-u.bin", 0x200002, 0x80000, 0xecf21047),
    ("namcos21dsp_c67:point24", "st1-pt1-l.bin", 0x200003, 0x80000, 0x01cb0407),
    ("c140", "st1-voi0.bin", 0x0, 0x80000, 0x5b3d43a9),
    ("c140", "st1-voi1.bin", 0x100000, 0x80000, 0x413e6181),
    ("c140", "st1-voi2.bin", 0x200000, 0x80000, 0x067d0720),
    ("c140", "st1-voi3.bin", 0x300000, 0x80000, 0x8b5aa45f),
    ("nvram", "starblad.nv", 0x0, 0x2000, 0x1532b04c),
]
BIOS = {  # zip -> (name, size, crc32)
    "namcoc67.zip": ("c67.bin", 0x2000, 0x6bd8988e),   # the C67 (TMS320C25) DSP's internal ROM
    "namcoc68.zip": ("c68.bin", 0x8000, 0xca64550a),   # the C68 (M37450) I/O MCU's internal ROM
}
PAIRS = {"starblade_master.bin": ("st2_mpu.mpru", "st2_mpl.mprl"), "starblade_slave.bin": ("st1-sp-u.bin", "st1-sp-l.bin"),
         "starblade_data.bin": ("st1-data-u.bin", "st1-data-l.bin")}

# MAME's default settings / calibration file: newer MAME sets have it, older ones do not. The chip on the board is an EEPROM, not a ROM;
# without the file the game starts from a blank one and writes its own defaults (PLAN.md "The default NVRAM").
OPTIONAL = {"starblad.nv": 0x2000}

# for tools/rom_checksums.py (the shared checksum lister): every chip by name and size, and a zip's top-level files
REQUIRED = {c[1]: c[3] for c in CHIPS if c[1] not in OPTIONAL}
REQUIRED.update({n: sz for n, sz, _ in BIOS.values()})


def from_zip(path):
    out = {}
    with zipfile.ZipFile(path) as zf:
        for n in zf.namelist():
            if "/" not in n: out[n] = zf.read(n)
    return out


def find_zips(args):
    zips = []
    for a in args:
        if os.path.isdir(a):
            zips += [os.path.join(a, z) for z in ("starblad.zip", "namcoc67.zip", "namcoc68.zip")]
        else:
            zips.append(a)
    return {os.path.basename(z): z for z in zips if os.path.exists(z)}

def read_all(zips):
    files = {}
    for z in zips.values():
        with zipfile.ZipFile(z) as zf:
            for n in zf.namelist():
                if "/" not in n: files.setdefault(n, zf.read(n))
    return files

def main():
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    args = sys.argv[1:]
    if args == ["--check"]:
        out = os.path.join(here, "extracted")
        ok = all(os.path.isfile(os.path.join(out, n)) and os.path.getsize(os.path.join(out, n)) == sz for n, sz in REQUIRED.items())
        sys.exit(0 if ok else 1)
    if not args and os.path.isdir("/storage02/roms/mame"):
        args = ["/storage02/roms/mame"]                  # the authors' ROM folder
    if not args:
        print(__doc__.strip()); sys.exit(2)
    zips = find_zips(args)
    files = read_all(zips)
    want = [(c[1], c[3], c[4]) for c in CHIPS] + list(BIOS.values())
    bad = []
    for name, size, crc in want:
        b = files.get(name)
        if b is None and name in OPTIONAL: print(f"{name}: not in this set (optional) -- the EEPROM starts blank")
        elif b is None: bad.append(f"{name}: missing")
        elif len(b) != size: bad.append(f"{name}: size {len(b):#x}, want {size:#x}")
        elif zlib.crc32(b) & 0xffffffff != crc: bad.append(f"{name}: crc {zlib.crc32(b) & 0xffffffff:08x}, want {crc:08x}")
    if bad:
        print("ROM set incomplete or wrong:\n  " + "\n  ".join(bad)); sys.exit(1)
    out = os.path.join(here, "extracted"); os.makedirs(out, exist_ok=True)
    want = [w for w in want if w[0] in files]
    for name, _, _ in want:
        open(os.path.join(out, name), "wb").write(files[name])
    for dst, (u, l) in PAIRS.items():
        a, b = files[u], files[l]
        img = bytearray(2 * len(a)); img[0::2] = a; img[1::2] = b
        open(os.path.join(here, dst), "wb").write(img)
        ssp = int.from_bytes(img[0:4], "big"); pc = int.from_bytes(img[4:8], "big")
        print(f"{dst}: {len(img):#x} bytes  (vectors: SSP {ssp:08X}  PC {pc:08X})")
    print(f"{len(want)} chips CRC-checked -> {out}")

if __name__ == "__main__":
    main()
