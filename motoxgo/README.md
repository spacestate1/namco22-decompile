# Motocross Go! for PC

Namco's 1997 arcade motocross game **Motocross Go!** (System 23), rebuilt to run natively on a PC on the same System 23 host as
Time Crisis 2 (`../tc2`), Crisis Zone (`../crszone`) and Angler King (`../aking`): the game's own programs -- the MIPS main CPU, the H8
sub CPU, the ASCA-3 I/O board's H8 and the **AMC board's Fujitsu MB90611A** (the handlebar / motor board, without which the cabinet
takes no coin and no control) -- are translated to C, and the hardware around them is our own code. Nothing interprets ROM code; MAME was
used only as a reference (MAME itself cannot play this game: with the AMC board fitted it runs at well under 1 % speed).

**No game data is included.** You need your own copy of MAME's ROM set `motoxgo.zip` (Motocross Go!, World, MG3 Ver. A).

## Download

Motocross Go! is in the combined release (0.11.0 and later) on the [Releases page](https://github.com/spacestate1/namco22-decompile/releases):

| Package | For |
|---|---|
| `MotocrossGo-x86_64.AppImage` | Linux (64-bit) and the **Steam Deck** -- `chmod +x` it and run it |
| `namco-2x-systems_VERSION_amd64.deb` | Ubuntu / Debian / Mint: the `motocrossgo` command and a menu entry |
| `windows-release-VERSION.zip` | Windows 10 / 11 (64-bit) -- unzip, put `motoxgo.zip` in `roms`, double-click `MotocrossGo.exe` |

The first start unpacks `motoxgo.zip` and checks every chip against MAME's checksums.

## Building from source (Linux)

```bash
./build.sh /path/to/motoxgo.zip      # unpacks and checks the ROM, translates the two H8 programs and the AMC board's program, builds
./launch.sh                          # play (./launch.sh 2 = a 2x window, --fullscreen)
```
The game program is generated C (`gen/motoxgo_lifted_*.c`): allow about 1 GB of memory per parallel compile (`JOBS=2 ./build.sh ...`).
Windows: `./build-windows.sh` (MinGW-w64 cross compiler) after `./build.sh`.

## Controls

| | Keyboard | Pad |
|---|---|---|
| Coin (two a game) | `5` | Back |
| Start | `1`, `Enter` | Start |
| Lean the bike (and turn the bars) | the arrow keys, `A` / `D` | LT / RT (how far you pull), the left stick |
| Throttle | `X`, `Up` | A, RB |
| Brake | `Z`, `Down` | B, LB |
| View | `V` | Y |
| Menu selection up / down | `W` / `S`, `PageUp` / `PageDown` | D-pad |
| Test switch / Service | `F2` / `9` | |
| Menu | `Esc` | R3 |

Every key and button can be changed in Esc > Controls. A steering wheel with pedals works too, and a wheel with force feedback gets the
handlebar motor the game drives (Esc > Controls > Force feedback; 0 % is off). `bike_lean = 30` in `motoxgo.cfg` sets how far a full
stick leans the bike (percent of the cabinet's range).

## What works

Power-on, the attract, coins, the course and bike menus, a whole race with the throttle, brake and leaning, the handlebar motor on a
force-feedback wheel, widescreen and the display options. The AMC board's translated program is checked instruction for instruction
against MAME's own interpreter over a whole session (`tools/amc_gate.sh`).

Not yet: the picture and sound are not compared against MAME yet; not tested on real Windows hardware or a real force-feedback wheel.
