#!/usr/bin/env python3
"""Put the Air Combat 22 ROM files where the game looks for them (extracted/), and
build airco22_main.bin, the 4 MB 68EC020 program (MAME ROM_LOAD32_BYTE:
acs1verb.4 -> byte 0, .3 -> 1, .2 -> 2, .1 -> 3 of each long).

    python3 tools/setup_roms.py /path/to/airco22b.zip
    python3 tools/setup_roms.py /path/to/folder-with-the-rom-files

Accepts MAME's set airco22b.zip (Japan, ACS1 Ver.B) or a folder holding the same chips or the zip.
Every chip is found by its CRC32 (the name is only a fallback for the file written): the local zip
carries the sprite ROMs under their duplicate board positions (acs1scg0.12l / acs1scg1.10l).
Exits 0 when extracted/ is complete.
"""
import os
import sys
import zipfile
import zlib

# canonical name -> (size, crc32), from MAME's ROM_START( airco22b ); duplicate board copies carry the same data and are not needed.
REQUIRED = {
    "acs1verb.1":    (0x100000, 0x062c4f61),
    "acs1verb.2":    (0x100000, 0x8ae69711),
    "acs1verb.3":    (0x100000, 0x71738e67),
    "acs1verb.4":    (0x100000, 0x3b193add),
    "acs1data.8k":   (0x80000, 0x33824bc9),
    "acs1scg0.12f":  (0x200000, 0xe5235404),
    "acs1scg1.10f":  (0x200000, 0x828e91e7),
    "acs1cg0.8d":    (0x200000, 0x1f31343e),
    "acs1cg1.10d":   (0x200000, 0xccd5481d),
    "acs1cg2.12d":   (0x200000, 0x14e5d0d2),
    "acs1cg3.13d":   (0x200000, 0x1a7bcc16),
    "acs1cg4.14d":   (0x200000, 0x1920b7fb),
    "acs1cg5.16d":   (0x200000, 0x3dd109b7),
    "acs1cg6.18d":   (0x200000, 0xec71c8a3),
    "acs1cg7.19d":   (0x200000, 0x82271757),
    "acs1ccrl.3d":   (0x200000, 0x07088ba1),
    "acs1ccrh.1d":   (0x80000, 0x62936af6),
    "acs1ptl0.18k":  (0x80000, 0xbd5896c7),
    "acs1ptl1.16k":  (0x80000, 0xe583b975),
    "acs1ptl2.15k":  (0x80000, 0x802d737a),
    "acs1ptl3.14k":  (0x80000, 0xfe556ecb),
    "acs1ptm0.18j":  (0x80000, 0x949b6c58),
    "acs1ptm1.16j":  (0x80000, 0x8b2b99d9),
    "acs1ptm2.15j":  (0x80000, 0xf1515080),
    "acs1ptm3.14j":  (0x80000, 0xe364f4aa),
    "acs1ptu0.18f":  (0x80000, 0x746b3084),
    "acs1ptu1.16f":  (0x80000, 0xb44f1d3b),
    "acs1ptu2.15f":  (0x80000, 0xfdd2d778),
    "acs1ptu3.14f":  (0x80000, 0x38b425d4),
    "acs1wav0.1":    (0x400000, 0x52fb9762),
    "acs1wav1.2":    (0x400000, 0xb568dca2),
    "c71.bin":       (0x2000, 0x47c623ab),
}
BY_CRC = {crc: name for name, (size, crc) in REQUIRED.items()}

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = os.path.dirname(HERE)
DEST = os.path.join(TOP, "extracted")


def have_complete(folder):
    for name, (size, _) in REQUIRED.items():
        p = os.path.join(folder, name)
        if not os.path.isfile(p) or os.path.getsize(p) != size:
            return False
    return True


def take(found, data):
    name = BY_CRC.get(zlib.crc32(data) & 0xffffffff)
    if name and len(data) == REQUIRED[name][0]:
        found[name] = data


def from_zip(path):
    """the zip's top level only"""
    found = {}
    with zipfile.ZipFile(path) as z:
        for info in z.infolist():
            if info.is_dir() or "/" in info.filename.strip("/"):
                continue
            if info.CRC in BY_CRC:
                take(found, z.read(info))
    return found


def from_folder(path):
    found = {}
    for entry in sorted(os.listdir(path)):
        p = os.path.join(path, entry)
        if os.path.isfile(p) and os.path.getsize(p) in {s for s, _ in REQUIRED.values()}:
            with open(p, "rb") as f:
                take(found, f.read())
    if not all(n in found for n in REQUIRED):
        for entry in sorted(os.listdir(path)):
            if entry.lower() in ("airco22b.zip",):
                for k, v in from_zip(os.path.join(path, entry)).items():
                    found.setdefault(k, v)
    return found


def main():
    args = sys.argv[1:]
    if not args:
        print(__doc__.strip())
        return 2
    if args[0] == "--check":
        return 0 if have_complete(DEST) else 1
    found = {}
    for a in args:
        src = os.path.expanduser(a)
        if not os.path.exists(src):
            print(f"Can't find '{src}'. Check the path.")
            return 1
        try:
            found.update(from_folder(src) if os.path.isdir(src) else from_zip(src))
        except zipfile.BadZipFile:
            print(f"'{src}' is not a zip file (or it is damaged).")
            return 1
    missing = [n for n in REQUIRED if n not in found]
    if missing:
        print("This ROM set can't be used:")
        for n in missing:
            print(f"  missing (or a bad dump): {n}  ({REQUIRED[n][0]} bytes, CRC {REQUIRED[n][1]:08x})")
        print("You need MAME's Air Combat 22 (Japan, ACS1 Ver.B) set 'airco22b'.")
        return 1
    os.makedirs(DEST, exist_ok=True)
    for name, data in found.items():
        with open(os.path.join(DEST, name), "wb") as f:
            f.write(data)
    lanes = [found["acs1verb.%d" % k] for k in (4, 3, 2, 1)]
    prog = bytearray(4 * len(lanes[0]))
    for l in range(4):
        prog[l::4] = lanes[l]
    with open(os.path.join(TOP, "airco22_main.bin"), "wb") as f:
        f.write(prog)
    print(f"ROMs OK: {len(found)} files copied into extracted/, airco22_main.bin built")
    return 0


if __name__ == "__main__":
    sys.exit(main())
