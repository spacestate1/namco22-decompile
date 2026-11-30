#!/bin/bash
# Build Air Combat 22.
#
#   ./build.sh /path/to/airco22b.zip                         first time
#   ./build.sh                                               later: just rebuild
#
# The ROM set is MAME's airco22b.zip (Japan, ACS1 Ver.B). If you don't pass a
# path, this looks for it in this folder, the folder above, roms/ and ~/Downloads.
# Missing tools? Run ../install-deps.sh first.
set -e
# Paths you give are relative to where you ran this; resolve them before
# moving into the raverace folder.
ARGS=()
for a in "$@"; do ARGS+=("$(realpath -m -- "$a")"); done
set -- "${ARGS[@]}"
cd "$(dirname "$0")"

fail() { printf '\n*** %s\n\n' "$*" >&2; exit 1; }

for t in gcc cmake make pkg-config python3; do
    command -v "$t" >/dev/null 2>&1 || fail "'$t' is not installed. Run ../install-deps.sh first."
done
pkg-config --exists sdl2 || fail "SDL2 development files are missing. Run ../install-deps.sh first."

if [ $# -gt 0 ]; then
    python3 tools/setup_roms.py "$@" || exit 1
elif ! python3 tools/setup_roms.py --check; then
    ZIPS=()
    for z in airco22b.zip; do
        for d in . .. roms ../roms "$HOME/Downloads"; do
            if [ -f "$d/$z" ]; then ZIPS+=("$d/$z"); echo "Found ROMs: $d/$z"; break; fi
        done
    done
    [ ${#ZIPS[@]} -gt 0 ] && python3 tools/setup_roms.py "${ZIPS[@]}" || true
    python3 tools/setup_roms.py --check || fail \
"No ROMs yet. Run:   ./build.sh /path/to/airco22b.zip
    (MAME's Air Combat 22 set. It is not included: you need your own copy.)"
fi

# The game's program is big generated C (gen/ac_lifted_NN.c, 16 parts); the first build takes several minutes.
if [ -f build/CMakeCache.txt ] && ! grep -q 'CMAKE_C_COMPILER:[A-Z]*=.*gcc' build/CMakeCache.txt; then
    rm -rf build
fi
cmake -S . -B build -DCMAKE_C_COMPILER=gcc -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build --target ac -j2

printf '\nDone! From the top folder, start the game with:   ./build/ac extracted\n'
printf '  5 = coin (two per game)   arrows = yoke   A / Z = throttle   Space = gun   X = missile   Enter = start   Esc = menu\n\n'
