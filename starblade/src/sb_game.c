/* sb_game.c -- Starblade's table for the shared System 21 runtime (../cybsled/src/board/s21_game.h). MAME set `starblad` (ST2, World). */
#include <stddef.h>
#include <math.h>
#include "s21_game.h"
#include "../../cybsled/src/io/s21_io.h"

static const char *const zips[] = { "starblad.zip", "namcoc67.zip", "namcoc68.zip" };

/* ../cybsled/tools/mame/starblade_inputs.lua, line for line: 2 coins + Start every 600 frames from 1500, the stick swept, every button */
static void script(int f, int last, int test, void *io)
{
    s21_inputs *in = io; const int n = f;
    static const uint8_t bit[4] = { 0x20, 0x08, 0x02, 0x01 };
    #define HOLD(port, b, on) do { if (on) in->port &= (uint8_t)~(b); } while (0)
    if (test) {
        HOLD(dsw, 0x01, n >= 1500 && n < last - 900);
        if (n > 1600 && n < last - 900) {
            const int k = n / 40, p = n % 40 < 4;
            HOLD(mcuh, bit[0], p && k % 3 == 0); HOLD(mcuh, bit[1], p && k % 7 == 3); HOLD(mcuh, bit[2], p && k % 11 == 5); HOLD(mcuh, bit[3], p && k % 13 == 6);
            HOLD(mcub, 0x80, p && k % 5 == 1); HOLD(mcuc, 0x80, p && k % 17 == 9);
            in->an[2] = k % 4 == 2 ? 0x20 : k % 9 == 4 ? 0xE0 : 0x80; in->an[1] = k % 6 == 5 ? 0x10 : k % 10 == 7 ? 0xF0 : 0x80;
        }
        return;
    }
    const int c = n % 600;
    HOLD(mcuc, 0x20, n >= 1500 && (c < 5 || (c >= 15 && c < 20)));
    HOLD(mcub, 0x80, n >= 1500 && c >= 40 && c < 46);
    if (n > 1600) {
        HOLD(mcuh, bit[0], n % 12 < 7); HOLD(mcuh, bit[1], n % 90 < 5); HOLD(mcuh, bit[2], n % 170 < 5); HOLD(mcuh, bit[3], n % 230 < 5);
        in->an[1] = (uint8_t)floor(0x80 + 0x22 * sin(n / 37.0)); in->an[2] = (uint8_t)floor(0x80 + 0x22 * sin(n / 23.0));
    }
    #undef HOLD
}

const s21_game g_s21_game = {
    .title = "Starblade", .cfg_file = "starblade_controls.cfg", .nv_file = "starblade.nv", .log_file = "starblade.log", .tag = "SB", .shot_prefix = "sb",
    .mprg = { "st2_mpu.mpru", "st2_mpl.mprl" },
    .sprg = { "st1-sp-u.bin", "st1-sp-l.bin" }, .sprg_size = 0x40000,
    .data = { "st1-data-u.bin", "st1-data-l.bin" }, .data_size = 0x20000,
    .edata = { NULL, NULL },                                  /* none: the window reads 0xFFFF */
    .snd = "st1-snd0.bin",
    .voi = { "st1-voi0.bin", "st1-voi1.bin", "st1-voi2.bin", "st1-voi3.bin" },
    .obj = { "st1-obj0.bin", "st1-obj1.bin", "st1-obj2.bin", "st1-obj3.bin" },     /* one bank: 0x2000 tiles */
    .poi = { { "st1-pt0-h.bin", "st1-pt0-u.bin", "st1-pt0-l.bin" }, { "st1-pt1-h.bin", "st1-pt1-u.bin", "st1-pt1-l.bin" } },
    .nvram = "starblad.nv", .nvram_optional = 1,              /* MAME sets before it was added lack it; the game writes its own defaults */
    /* .cuskey: the master DSP program has no key check (Cyber Sled's three reads at 0x8060.. are not in it) */
    .snd_mbox = { 0x100, 0x200, 0x400 }, .snd_route = { 0, 1 }, .c140_gain = 0.50, .ym_gain = 0.30,
    .hud_fmt = NULL, .wide = 0,                               /* 4:3 until its DSP view header and HUD formats are identified */
    .link = 0, .debug_page = 0, .script = script, .prune_shadow = true,
    .zips = zips, .nzips = 3, .zips_text = "starblad.zip, namcoc67.zip and namcoc68.zip",
};
