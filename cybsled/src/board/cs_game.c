/* cs_game.c -- Cyber Sled's table for the System 21 runtime (s21_game.h). MAME set `cybsled` (CY2, World). */
#include <stddef.h>
#include "s21_game.h"

/* the battle HUD's C355 formats: measured over 24,000 frames of play and a random walk (s21_video.c "THE HUD AT THE SCREEN EDGES") */
static int hud_fmt(int f)
{
    return (f >= 904 && f <= 905) || f == 921 || (f >= 923 && f <= 926) || (f >= 930 && f <= 934) || f == 937 || f == 939
        || (f >= 943 && f <= 946) || (f >= 951 && f <= 953) || f == 955 || f == 957 || f == 958 || f == 962 || f == 963
        || (f >= 986 && f <= 989) || (f >= 994 && f <= 997) || f == 1002 || f == 1107 || f == 1108 || f == 884;
}
static const char *const zips[] = { "cybsled.zip", "namcoc67.zip", "namcoc68.zip" };

const s21_game g_s21_game = {
    .title = "Cyber Sled", .cfg_file = "cs21_controls.cfg", .nv_file = "cs21.nv", .log_file = "cybsled.log", .tag = "CS", .shot_prefix = "cs",
    .mprg = { "cy2-mpr-u.3j", "cy2-mpr-l.1j" },
    .sprg = { "cy2-spr-u.6c", "cy2-spr-l.4c" }, .sprg_size = 0x80000,             /* 512 KB chips; MAME maps 512 KB in all, the upper halves are 0xFF */
    .data = { "cy1-data-u.3a", "cy1-data-l.1a" }, .data_size = 0x80000,
    .edata = { "cy1-edata0-u.3b", "cy1-edata0-l.1b" },
    .snd = "cy1-snd0.8j",
    .voi = { "cy1-voi0.12b", "cy1-voi1.12c", "cy1-voi2.12d", "cy1-voi3.12e" },
    .obj = { "cy1-obj0.5s", "cy1-obj1.5x", "cy1-obj2.3s", "cy1-obj3.3x", "cy1-obj4.4s", "cy1-obj5.4x", "cy1-obj6.2s", "cy1-obj7.2x" },
    .poi = { { "cy1-poi-h1.2f", "cy1-poi-lu1.2k", "cy1-poi-ll1.2n" }, { "cy1-poi-h2.2j", "cy1-poi-lu2.2l", "cy1-poi-ll2.2p" } },
    .nvram = "cybsled.nv",
    .cuskey = { { 0x8061, 0xFE95 }, { 0x8069, 0xFFFF }, { 0x8070, 0x016A } },
    .snd_mbox = { 0x110, 0x210, 0x410 }, .snd_route = { 1, 0 }, .c140_gain = 0.25, .ym_gain = 0.15,   /* MAME: route 0 (left) -> the rear speaker, route 1 (right) -> the front */
    .hud_fmt = hud_fmt, .wide = 1, .link = 1, .debug_page = 1,
    .zips = zips, .nzips = 3, .zips_text = "cybsled.zip, namcoc67.zip and namcoc68.zip",
};
