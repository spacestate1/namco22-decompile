#!/bin/bash
# tools/export_public.sh DEST -- the PUBLIC source tree of Motocross Go!: what a player needs to build and play it from their own motoxgo.zip
# (beside ../tc2's export: Motocross Go! builds against the System 23 host there), and nothing else -- no ROM data, no Ghidra project,
# no MAME traces or disassembly (cov/*.dasm), no MAME source (work/), no scratch. Included: the game program as translated C
# (gen/motoxgo_lifted_*.c: made with Ghidra, which a player should not need), the H8 coverage and the AMC board's static walk -- ADDRESSES
# the build-time translators read (cov/h8*.pcs/.calls/.jumps, cov/amc_static.pcs: numbers only) -- the sources and the tools the build runs.
set -e
DEST=${1:?usage: tools/export_public.sh DEST}
cd "$(dirname "$0")/.."
mkdir -p "$DEST"
FILES=(CMakeLists.txt build.sh launch.sh build-windows.sh README.md
       tools/make_prog.py tools/setup_roms.py tools/export_public.sh tools/asca_jvs_seeds.py
       include/tc2_lifted.h gen/motoxgo_lifted.h gen/motoxgo_lifted_tab.c src/mx_game.c cov/amc_static.pcs)
for f in gen/motoxgo_lifted_[0-9][0-9].c cov/h8sub_*.pcs cov/h8sub_*.calls cov/h8sub_*.jumps cov/h8io_*.pcs cov/h8io_*.calls cov/h8io_*.jumps; do
    [ -e "$f" ] && FILES+=("$f")
done
ls gen/motoxgo_lifted_[0-9][0-9].c >/dev/null 2>&1 || { echo "gen/motoxgo_lifted_NN.c missing: run the lift first (tools/relift.sh)"; exit 1; }
for f in "${FILES[@]}"; do
    [ -f "$f" ] || { echo "missing: $f"; exit 1; }
    mkdir -p "$DEST/$(dirname "$f")"; cp -p "$f" "$DEST/$f"
done
[ -f ../LICENSE ] && cp -p ../LICENSE "$DEST/LICENSE"
cat > "$DEST/.gitignore" <<'IGN'
# Game files are yours and never belong in git.
/extracted/
/roms/
*.zip
# Made by the build or the game.
/build/
/build-win/
/windows-release/
/boot.bin
/prog.bin
/sub.bin
/io.bin
/exio.bin
/gen/mx_sub.c
/gen/mx_io.c
/gen/mx_amc.c
/motoxgo.cfg
/tc2.log
/motoxgo*.log
/motoxgo_backup.nv
/motoxgo_backup.nv.tmp
/motoxgo_last.rec
/motoxgo_prev.rec
/screenshots/
__pycache__/
IGN
echo "Exported ${#FILES[@]} files to $DEST"
