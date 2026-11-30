#!/bin/bash
# launch.sh -- Motocross Go! (Namco System 23) on the shared System 23 host: builds what is missing, then runs from power-on.
#   ./launch.sh                  a window (Esc = the menu)
#   ./launch.sh 2                at 2x            ./launch.sh --fullscreen
#   ./launch.sh --headless N     no window: N frames, screenshots every 300 frames into work/run/shots, the sound into work/run/motoxgo.wav
# The AMC board's program is translated (PLAN.md T4): coins, the menus and the race work. Needs the motoxgo set (tools/setup_roms.py motoxgo.zip) in extracted/ and the lift in gen/ (tools/relift.sh).
# Memory: the build uses JOBS (default 2) gcc jobs of ~1 GB.
cd "$(dirname "$(readlink -f "$0")")" || exit 1
if [ ! -f extracted/mg3vera.ic2 ]; then echo "launch.sh: put the motoxgo ROM files (python3 tools/setup_roms.py motoxgo.zip) in extracted/ first" >&2; exit 1; fi
if [ ! -f boot.bin ] || [ ! -f sub.bin ] || [ ! -f io.bin ] || [ ! -f exio.bin ]; then python3 tools/make_prog.py extracted || exit 1; fi
if [ ! -x build/motoxgo ] || [ -n "$(find src include gen cov ../tc2/src ../tc2/include ../tc2/tools/h8 ../tools/f2mc16 CMakeLists.txt ../tc2/host.cmake -newer build/motoxgo -print -quit 2>/dev/null)" ]; then
    mkdir -p build && (cd build && cmake .. >/dev/null && make -j"${JOBS:-2}" motoxgo) || exit 1
fi
if [ "$1" = "--headless" ]; then
    n=${2:-1800}; mkdir -p work/run/shots
    TC2_SHOTS=work/run/shots:300 TC2_WAV=work/run/motoxgo.wav exec build/motoxgo reset $((n * 2833000))
fi
echo "[launch] Motocross Go! -- 5 coin, 1 start, arrows / LT RT lean, X / A throttle, Z / B brake, Esc menu" >&2
[ -z "$WAYLAND_DISPLAY" ] && [ -z "$DISPLAY" ] && [ -S /run/user/$(id -u)/wayland-0 ] && export WAYLAND_DISPLAY=wayland-0 XDG_RUNTIME_DIR=/run/user/$(id -u)
exec build/motoxgo --window "$@"
