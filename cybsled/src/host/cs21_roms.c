/*
 * cs21_roms.c -- the first run: Cyber Sled's ROMs straight out of MAME's zips (the shared engine/romzip.c, as every game does).
 *
 * The set is three zips: cybsled.zip (the game), namcoc67.zip (c67.bin, the C67 DSP's internal ROM) and namcoc68.zip (c68.bin, the
 * C68 I/O MCU's internal ROM); a MAME set that carries the two BIOS files inside cybsled.zip works too. Every chip is taken by name and
 * size, checked against the zip's own CRC and written into the ROM folder (extracted/). The zips are looked for in the current folder,
 * roms/, the program's folder and its roms/. The CY1 files under cybsleda/ in the zip are not used. tools/setup_roms.py stays the
 * developer's way (it also checks every chip against MAME's CRC32 and builds the program images Ghidra reads; the game needs neither).
 */
#include <stdio.h>
#include <string.h>
#include <SDL2/SDL.h>
#include "romzip.h"
#include "s21_host.h"
#include "s21_game.h"

/* the chip list, from the game's table (s21_game.h; CRCs: docs/ROM_CHECKSUMS.md) */
static eng_rom_t roms[40]; static int n_roms;
static void add(const char *name, uint32_t size) { if (name) roms[n_roms++] = (eng_rom_t){ .name = name, .size = size }; }
static void list_roms(void)
{
    const s21_game *G = &g_s21_game;
    if (n_roms) return;
    for (int i = 0; i < 2; i++) add(G->mprg[i], 0x80000);
    for (int i = 0; i < 2; i++) add(G->sprg[i], G->sprg_size);
    add(G->snd, 0x20000);
    for (int i = 0; i < 8; i++) add(G->obj[i], 0x80000);
    for (int i = 0; i < 2; i++) add(G->data[i], G->data_size);
    for (int i = 0; i < 2; i++) add(G->edata[i], 0x80000);
    for (int b = 0; b < 2; b++) for (int i = 0; i < 3; i++) add(G->poi[b][i], 0x80000);
    for (int i = 0; i < 4; i++) add(G->voi[i], 0x80000);
    if (G->nvram) { add(G->nvram, 0x2000); roms[n_roms - 1].optional = G->nvram_optional; }   /* MAME's default NVRAM: the settings and calibration */
    add("c67.bin", 0x2000);                                  /* namcoc67.zip */
    add("c68.bin", 0x8000);                                  /* namcoc68.zip */
}

const char *cs21_rom_setup(const char *romdir, int window)
{
    list_roms();
    if (eng_romzip_missing(romdir, roms, n_roms) && !strcmp(romdir, "extracted") && !eng_romzip_missing("roms", roms, n_roms))
        return "roms";                                   /* chips unzipped loose into roms/ work too */
    if (!eng_romzip_missing(romdir, roms, n_roms)) return romdir;
    char err[512], *base = SDL_GetBasePath();
    const bool ok = eng_romzip_autosetup(romdir, base, g_s21_game.zips, g_s21_game.nzips, roms, n_roms, err, sizeof err);
    SDL_free(base);
    if (ok) return romdir;
    fprintf(stderr, "%s needs its ROMs: %s\n", g_s21_game.title, err);
    if (window) {
        char msg[1024];
        snprintf(msg, sizeof msg, "%s needs its ROMs.\n\nPut %s (the MAME ROM sets) in the "
                 "\"roms\" folder next to this program, then start it again.\n\n(%s)", g_s21_game.title, g_s21_game.zips_text, err);
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, g_s21_game.title, msg, NULL);
    }
    return NULL;
}
