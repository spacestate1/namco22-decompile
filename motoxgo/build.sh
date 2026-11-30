#!/bin/bash
# Build Motocross Go! from source (Linux). It builds against the System 23 host in ../tc2 (the same tree).
#   ./build.sh /path/to/motoxgo.zip      first time (unpacks the ROM: the two H8 programs and the AMC board's program are translated from it
#                                        at build time)
#   ./build.sh                           later: just rebuild
# Needs gcc, cmake, make, pkg-config, python3, and the SDL2 / zlib / OpenGL development files. JOBS=n limits the parallel compiles
# (the game program is generated C (gen/motoxgo_lifted_NN.c): each part needs about 1 GB of gcc).
set -e
ARGS=(); for a in "$@"; do ARGS+=("$(realpath -m -- "$a")"); done; set -- "${ARGS[@]}"
cd "$(dirname "$0")"
fail() { printf '\n*** %s\n\n' "$*" >&2; exit 1; }
for t in gcc cmake make pkg-config python3; do command -v "$t" >/dev/null 2>&1 || fail "'$t' is not installed."; done
pkg-config --exists sdl2 || fail "SDL2 development files are missing (Debian/Ubuntu: libsdl2-dev, Fedora: SDL2-devel, Arch: sdl2)."
if [ $# -gt 0 ]; then python3 tools/setup_roms.py "$@" || exit 1
elif ! python3 tools/setup_roms.py --check; then python3 tools/setup_roms.py || fail "No ROMs yet. Run:   ./build.sh /path/to/motoxgo.zip"; fi
python3 tools/make_prog.py extracted >/dev/null
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build --target motoxgo -j"${JOBS:-2}"
printf '\nDone! Start the game with:   ./launch.sh      (5 coin, 1 start, arrows / LT RT lean, X / A throttle, Z / B brake, Esc menu)\n\n'
