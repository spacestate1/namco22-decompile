/* mx_game.c -- MOTOCROSS GO!'s table for the System 23 host (../tc2/include/tc2_game.h): MAME's motoxgo set (World, MG3 Ver. A), plain
 * System 23 (MAME machine s23: the clocks and interrupt routing of Time Crisis 2). The JVS I/O board is namco_asca3a, an ASCA-3 (H8/3334)
 * running asca-3a.ic14 ("ASCA-3;Ver2.02"), which the host models as Angler King's (io_asca3). Behind it on the JVS bus is the AMC board
 * (MAME namco_amc: an MB90611A running mg1prog0a.3a, ../tc2/src/tc2_amc.c), its program TRANSLATED (gen/mx_amc.c from
 * ../tools/f2mc16/f2mc_translate.py): without that board the game takes no coin, switch or control (PLAN.md T4). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tc2_game.h"

static const eng_rom_t chips[] = {
    { "mg3vera.ic2", 0x200000, NULL, NULL, 0x1BF06F00 }, { "mg3vera.ic1", 0x200000, NULL, NULL, 0xF5E6E25B },
    { "mg3vera.ic3", 0x80000, NULL, NULL, 0x9E3D46A8 },
    { "asca-3a.ic14", 0x40000, NULL, NULL, 0x8E9266E5 },
    { "mg1prog0a.3a", 0x20000, NULL, NULL, 0xB2B5BE8F },
    { "mg1mtah.2j", 0x800000, NULL, NULL, 0x845F4768 }, { "mg1mtal.2h", 0x800000, NULL, NULL, 0xFDAD0F0A },
    { "mg1cgll.4m", 0x800000, NULL, NULL, 0x175DFE34 }, { "mg1cglm.4k", 0x800000, NULL, NULL, 0xB3E648E7 },
    { "mg1cgum.4j", 0x800000, NULL, NULL, 0x46A77D73 },
    { "mg1ccrl.7f", 0x400000, NULL, NULL, 0x5372E300 }, { "mg1ccrh.7e", 0x200000, NULL, NULL, 0x2E77597D },
    { "mg1pt0h.7a", 0x400000, NULL, NULL, 0xC9BA1B47 }, { "mg1pt0l.7c", 0x400000, NULL, NULL, 0x3B9E95D3 },
    { "mg1pt1h.5a", 0x400000, NULL, NULL, 0x8D4F7097 }, { "mg1pt1l.5c", 0x400000, NULL, NULL, 0x0DD2F358 },
    { "mg1wavel.2c", 0x800000, NULL, NULL, 0xF78B1B4D }, { "mg1waveh.2a", 0x800000, NULL, NULL, 0x8CB73877 },
};
static const char *const zips[] = { "motoxgo.zip" };

int tc2_rom_read(const char *dir, const char *name, uint8_t *dst, size_t n);   /* ../tc2/src/tc2_rom.c */

/* the boot ROM (4 MB at 0x1FC00000): mg3vera.ic2 and .ic1 byte-interleaved, .ic2 first (MAME ROM_LOAD16_BYTE); NMON 0.8.7 and, 0x20000 on,
 * the game's ELF (tools/make_prog.py prints the layout) */
static int rom_boot(const char *dir, uint8_t *boot)
{
    uint8_t *a = malloc(0x200000), *b = malloc(0x200000);
    const int ok = a && b && tc2_rom_read(dir, "mg3vera.ic1", a, 0x200000) && tc2_rom_read(dir, "mg3vera.ic2", b, 0x200000);
    if (ok) for (size_t k = 0; k < 0x200000; k++) { boot[2 * k] = b[k]; boot[2 * k + 1] = a[k]; }
    free(a); free(b);
    return ok;
}
static void unswap(uint8_t *d, size_t n) { for (size_t k = 0; k + 1 < n; k += 2) { const uint8_t t = d[k]; d[k] = d[k + 1]; d[k + 1] = t; } }
/* the sub-CPU's (H8/3002) program: mg3vera.ic3, word-swapped (MAME ROM_LOAD16_WORD_SWAP) */
static int rom_sub(const char *dir, uint8_t *dst, size_t n)
{
    if (n < 0x80000 || !tc2_rom_read(dir, "mg3vera.ic3", dst, 0x80000)) return 0;
    unswap(dst, 0x80000);
    return 1;
}
/* the I/O board's (H8/3334) program: the first n bytes of asca-3a.ic14 (256 KB; the code is in the first 8 KB) */
static int rom_io(const char *dir, uint8_t *dst, size_t n)
{
    uint8_t *all = malloc(0x40000);
    const int ok = all && n <= 0x40000 && tc2_rom_read(dir, "asca-3a.ic14", all, 0x40000);
    if (ok) memcpy(dst, all, n);
    free(all);
    return ok;
}

/* the AMC board's (MB90611A) program: mg1prog0a.3a, 128 KB at 0xFE0000 */
static int rom_amc(const char *dir, uint8_t *dst, size_t n) { return n == 0x20000 && tc2_rom_read(dir, "mg1prog0a.3a", dst, n); }
struct f2mc_cpu;
void mx_amc_run(struct f2mc_cpu *c);                 /* gen/mx_amc.c */
int mx_amc_run_check(const uint8_t *rom, uint32_t size);
void mx_amc_run_trap(struct f2mc_cpu *c) { void tc2_amc_trap(struct f2mc_cpu *); tc2_amc_trap(c); }

const tc2_game_t tc2_game = {
    .title = "Motocross Go!", .tag = "motoxgo", .window_title = "Motocross Go!", .mame_set = "motoxgo",
    .io_asca3 = 1,                                /* the JVS board an ASCA-3 (MAME namco_asca_3a_device = namco_asca_3_device + its ROM) */
    .zip_help = "MAME's motoxgo.zip (Motocross Go!, World, MG3 Ver. A)",
    .zips = zips, .nzips = (int)(sizeof zips / sizeof zips[0]), .chips = chips, .nchips = (int)(sizeof chips / sizeof chips[0]),
    .clock = 169344000u,                          /* BUSCLOCK * 5 (MAME s23) */
    .px_num = 200, .px_den = 1323,                /* 25.6 MHz / 169.344 MHz */
    .sub_div = 10,                                /* 16.9344 MHz */
    .io_num = 64, .io_den = 735,                  /* 14.7456 MHz */
    .c352_div = 1920,                             /* 88200 Hz */
    .ip = { [TC2_SRC_VBLANK] = TC2_IP(0), [TC2_SRC_C361] = TC2_IP(1), [TC2_SRC_SUB] = TC2_IP(1), [TC2_SRC_C435] = TC2_IP(2),
            [TC2_SRC_C422] = TC2_IP(3), [TC2_SRC_TIMER] = TC2_IP(5) },   /* System 23's routing, as Time Crisis 2 */
    .boot_size = 0x400000, .rom_boot = rom_boot, .rom_sub = rom_sub, .rom_io = rom_io, .io_rom_size = 0x4000, .c417_status = 0x008E, .depth_default = 0,
    .gun_x0 = 0, .gun_xw = 1023, .gun_y0 = 0, .gun_yh = 1023,
    .data_rom = { { "mg1mtah.2j", "mg1mtal.2h" }, { NULL, NULL } },
    .npt = 2, .pt_rom = { { "mg1pt0h.7a", "mg1pt0l.7c" }, { "mg1pt1h.5a", "mg1pt1l.5c" } },
    .ccrl = "mg1ccrl.7f", .ccrh = "mg1ccrh.7e", .cg = { "mg1cgll.4m", "mg1cglm.4k", "mg1cgum.4j", NULL },
    .wave = { "mg1wavel.2c", "mg1waveh.2a" },
    .rom_amc = rom_amc, .amc_run = mx_amc_run, .amc_check = mx_amc_run_check,
    .controls = TC2_CTL_BIKE,
    .analog_init = { 0x8000, 0x8000, 0x8000, 0x8000, 0x0200 },   /* MAME motoxgo: analog_input<4> = 0x200 (FREEZE/RELAY; below = BANK ERR) */
};
