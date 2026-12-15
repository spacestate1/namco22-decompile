/* s21_game.h -- what differs between the System 21 (C67 board) games this runtime hosts (HARD RULE 3: one runtime, tweaks per game;
 * the System 22 runtime's raverace/include/rr_game.h is the model). Cyber Sled's table is src/board/cs_game.c; another game
 * (../starblade/src/sb_game.c) supplies its own instead of that file and compiles everything else from here (s21.cmake).
 * The translated programs have per-game names, cs_c67_master ... / sb_c67_master ...: S21_PROG(c67_master) with -DS21_PFX=cs. */
#ifndef S21_GAME_H
#define S21_GAME_H
#include <stdint.h>
#include <stdbool.h>

#ifndef S21_PFX
#define S21_PFX cs
#endif
#define S21_CAT2(a, b) a##_##b
#define S21_CAT1(a, b) S21_CAT2(a, b)
#define S21_PROG(x) S21_CAT1(S21_PFX, x)



typedef struct {
    /* names */
    const char *title;                      /* the window title and message boxes */
    const char *cfg_file, *nv_file;         /* settings / the persisted NVRAM of a windowed session, beside the binary */
    const char *log_file;                   /* Windows: stdout / stderr beside the .exe */
    const char *tag, *shot_prefix;          /* environment-variable tag and screenshot prefix of engine/ss22_host.c */
    /* the chips: `u` = the even byte of each word (ROM_LOAD16_BYTE) */
    const char *mprg[2];                    /* master 68000, 512 KB each */
    const char *sprg[2]; uint32_t sprg_size;    /* slave 68000: bytes per chip (the board maps the first 256 KB of each) */
    const char *data[2]; uint32_t data_size;    /* the shared data ROM at 0x800000: bytes per chip (the rest of the 1 MB window reads 0) */
    const char *edata[2];                   /* the extra data ROM at 0xC00000, 512 KB each; NULL = none (reads 0xFFFF) */
    const char *snd;                        /* the 6809 program, 128 KB */
    const char *voi[4];                     /* C140 samples, 512 KB each */
    const char *obj[8];                     /* C355 sprite tiles, 512 KB each (ROM_LOAD32_BYTE, 4 to a bank); NULL = the bank is empty */
    const char *poi[2][3];                  /* point ROM: bank x (high, middle, low byte), 512 KB each */
    const char *nvram; int nvram_optional;  /* default settings (MAME region "nvram"); optional: without it the EEPROM starts blank */
    /* the master DSP program's key check: {PC after the fetch, value}; all zero = the program has none */
    uint16_t cuskey[3][2];
    /* MAME's speaker routes: out[0] and out[1] take chip channel `route[0]` / `route[1]` (0 = left, 1 = right) at these gains */
    uint16_t snd_mbox[3];                   /* the 6809's command mailboxes in the DPRAM: music, sequences, voices (the dev sweep s21_sndsweep) */
    uint8_t snd_route[2]; double c140_gain, ym_gain;
    /* the battle HUD's sprite formats (widescreen HUD at the edges); NULL = the game has none identified */
    int (*hud_fmt)(int fmt);
    int wide;                               /* 1: widescreen works for this game (DSP view header + backdrop); 0: 4:3 only */
    /* a player's first run: MAME's zips and the chips in them (engine/romzip.c) */
    const char *const *zips; int nzips;
    const char *zips_text;                  /* "cybsled.zip, namcoc67.zip and namcoc68.zip" */
    int link;                               /* 1: the C139 cabinet link and the Online page (src/link is written to Cyber Sled's RAM) */
    int debug_page;                         /* 1: the developer test mode page (s21_debug.c's addresses are Cyber Sled's) */
    /* headless `--script play|test`: the game's own scripted session, called before frame f with an s21_inputs (src/io/s21_io.h) at rest --
     * the same inputs as its MAME script (tools/mame/<game>_inputs.lua), so both sides play the same session. NULL: none */
    bool prune_shadow;                      /* the program abandons interrupt handlers (Starblade's test mode): see src/cpu68/s21_cpu_glue.c deliver_irq */
    void (*script)(int f, int frames, int test, void *s21_inputs_io);
} s21_game;
extern const s21_game g_s21_game;
#endif
