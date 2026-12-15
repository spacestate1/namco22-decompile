/*
 * ac_game.c -- Air Combat 22 (Namco 1995, Super System 22, MAME `airco22b`, Japan ACS1 Ver.B) as a table for the shared Super 22 host
 * (engine/ss22_*.c). Everything here is Air Combat 22's: its ROM chips, its program image's layout, the sound board's wiring, the
 * cabinet's controls and the scripted play a test run feeds them. The program is gen/ac_lifted_NN.c (tools/namco22/lift.py); its
 * master DSP program and its sound program are translated at build time (gen/ac_c25.c, gen/ac_snd_driver.c).
 *
 * THE CABINET is a flight yoke (roll on A-D channel 0, pitch on 1), a self-centring throttle (2), a gun trigger, a missile button and
 * Start (which is also View Change). In the host's table the pitch and the throttle travel as the two "pedals", resting at 0x200.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ss22_game.h"
#include "ac_lifted.h"

bool ac_c25_exec(c71_t *d, int pc);          /* gen/ac_c25.c */

/* tools/setup_roms.py's REQUIRED (Japan, ACS1 Ver.B); the unpacker checks name and size. The DSP BIOS c71.bin is built into the engine. */
static const eng_rom_t k_roms[] = {
    {"acs1verb.1", 0x100000}, {"acs1verb.2", 0x100000}, {"acs1verb.3", 0x100000}, {"acs1verb.4", 0x100000},
    {"acs1data.8k", 0x80000},
    {"acs1scg0.12f", 0x200000}, {"acs1scg1.10f", 0x200000},
    {"acs1cg0.8d", 0x200000}, {"acs1cg1.10d", 0x200000}, {"acs1cg2.12d", 0x200000}, {"acs1cg3.13d", 0x200000},
    {"acs1cg4.14d", 0x200000}, {"acs1cg5.16d", 0x200000}, {"acs1cg6.18d", 0x200000}, {"acs1cg7.19d", 0x200000},
    {"acs1ccrl.3d", 0x200000}, {"acs1ccrh.1d", 0x80000},
    {"acs1ptl0.18k", 0x80000}, {"acs1ptl1.16k", 0x80000}, {"acs1ptl2.15k", 0x80000}, {"acs1ptl3.14k", 0x80000},
    {"acs1ptm0.18j", 0x80000}, {"acs1ptm1.16j", 0x80000}, {"acs1ptm2.15j", 0x80000}, {"acs1ptm3.14j", 0x80000},
    {"acs1ptu0.18f", 0x80000}, {"acs1ptu1.16f", 0x80000}, {"acs1ptu2.15f", 0x80000}, {"acs1ptu3.14f", 0x80000},
    {"acs1wav0.1", 0x400000}, {"acs1wav1.2", 0x400000},
};
#define NROMS ((int)(sizeof k_roms / sizeof k_roms[0]))

/* MAME ROM_LOAD32_BYTE: acs1verb.1 -> byte 3 of every long, .2 -> 2, .3 -> 1, .4 -> 0 (four 1 MB chips) */
static bool ac_load_program(const char *dir)
{
    static const char *const lane[4] = { "acs1verb.4", "acs1verb.3", "acs1verb.2", "acs1verb.1" };      /* byte 0 .. 3 */
    for (int l = 0; l < 4; l++) {
        char p[1024]; snprintf(p, sizeof p, "%s/%s", dir, lane[l]);
        FILE *f = fopen(p, "rb");
        if (!f) { fprintf(stderr, "cannot open %s\n", p); return false; }
        for (uint32_t i = 0; i < SS22_ROM_SIZE / 4; i++) {
            int c = fgetc(f);
            if (c == EOF) { fclose(f); fprintf(stderr, "short %s\n", p); return false; }
            g_ss22.rom[i * 4 + (uint32_t)l] = (uint8_t)c;
        }
        fclose(f);
    }
    return true;
}

/* no default EEPROM image in the set: MAME starts from a blank 2864 (all 0xFF) and the game formats it */
static bool ac_load_eeprom(const char *dir)
{
    (void)dir;
    const char *e = getenv("AC_EEPROM_FILL");
    memset(g_ss22.eeprom, e ? (int)strtol(e, NULL, 0) : 0xFF, SS22_EEPROM_SIZE);
    return true;
}

/* no keycus on this game: MAME answers 0 at every unit (namcos22_keycus_r, NAMCOS22_AIR_COMBAT22) */
static const ss22_board_cfg ac_board = { "AC", 0, 0, ac_load_program, ac_load_eeprom, NULL, true };

/* the cabinet (MAME INPUT_PORTS_START( airco22 )): coin bit 0, service bit 2, the Test switch bit 3 (PORT_SERVICE: a toggle),
 * missile bit 4, gun trigger bit 5, Start / View Change bit 6 */
#define IN_COIN    0x0001
#define IN_SERVICE 0x0004
#define IN_TEST    0x0008
#define IN_MISSILE 0x0010
#define IN_GUN     0x0020
#define IN_START   0x0040
static const ss22_action actions[] = {
    { "Roll left",     "left",    SDL_SCANCODE_LEFT,   SDL_SCANCODE_UNKNOWN, 0, SS22_AX_WHEEL_LEFT,  0 },
    { "Roll right",    "right",   SDL_SCANCODE_RIGHT,  SDL_SCANCODE_UNKNOWN, 0, SS22_AX_WHEEL_RIGHT, 0 },
    { "Pitch down",    "pitch_down", SDL_SCANCODE_UP,   SDL_SCANCODE_UNKNOWN, 0, SS22_AX_PEDAL1_NEG, 0 },
    { "Pitch up",      "pitch_up",   SDL_SCANCODE_DOWN, SDL_SCANCODE_UNKNOWN, 0, SS22_AX_PEDAL1,     0 },
    { "Throttle up",   "faster",  SDL_SCANCODE_A,      SDL_SCANCODE_W,       0, SS22_AX_PEDAL2,     0 },
    { "Throttle down", "slower",  SDL_SCANCODE_Z,      SDL_SCANCODE_S,       0, SS22_AX_PEDAL2_NEG, 0 },
    { "Gun trigger",   "gun",     SDL_SCANCODE_SPACE,  SDL_SCANCODE_LCTRL,   IN_GUN,     0, SS22_PAD(SDL_CONTROLLER_BUTTON_A) | SS22_PAD(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) },
    { "Missile",       "missile", SDL_SCANCODE_X,      SDL_SCANCODE_LALT,    IN_MISSILE, 0, SS22_PAD(SDL_CONTROLLER_BUTTON_B) | SS22_PAD(SDL_CONTROLLER_BUTTON_LEFTSHOULDER) },
    { "Start / view",  "start",   SDL_SCANCODE_1,      SDL_SCANCODE_RETURN,  IN_START,   0, SS22_PAD(SDL_CONTROLLER_BUTTON_START) | SS22_PAD(SDL_CONTROLLER_BUTTON_Y) },
    { "Insert coin",   "coin",    SDL_SCANCODE_5,      SDL_SCANCODE_6,       IN_COIN,    0, SS22_PAD(SDL_CONTROLLER_BUTTON_BACK) },
    { "Service",       "service", SDL_SCANCODE_9,      SDL_SCANCODE_UNKNOWN, IN_SERVICE, 0, 0 },
    { "Test",          "test",    SDL_SCANCODE_F2,     SDL_SCANCODE_UNKNOWN, IN_TEST,    0, 0 },
};
static const ss22_input_game input = {
    actions, (int)(sizeof actions / sizeof *actions),
    0x100, 0x300, 0x100, 12,                /* the roll axis: MAME's range 0x100..0x300, PORT_KEYDELTA 12 */
    { 0x300, 0x300 }, 12,
    { "Enter, then press the new key (Esc cancels)", "Arrows fly, A / Z throttle, Space gun, X missile, Enter start / view, 5 coin (two per game)", "Pad: left stick rolls, A gun, B missile, Start start, Back coin" },
    ss22_snd_inputs,
    IN_TEST, IN_SERVICE,
    false,                                  /* no steering motor */
    .pedal_rest = { 0x200, 0x200 },         /* pitch and throttle rest centred (MAME's range 0x100..0x300 on all three) */
    .pedal_min = { 0x100, 0x100 },
    .pedal_stick_up = { -1, +1 },           /* pad stick up: pitch toward min (stick forward), throttle toward max (faster). Checked in MAME
                                             * (2026-11-29): A-D 1 low dives (the game says "pull the stick to climb"), high climbs; A-D 2
                                             * high lights the afterburners, low spreads the wings and slows */
};

static const ss22_press_name presses[] = { {"coin", IN_COIN}, {"start", IN_START}, {"gun", IN_GUN}, {"missile", IN_MISSILE}, {"service", IN_SERVICE}, {"test", IN_TEST} };

/* AC_AUTOPLAY=test: the operator menu walked at random, tools/mame/cov_trace_test.lua step for step: the Test switch on from frame 300
 * (off for 120 frames every 4000, restarting the menu), then every 12..31 frames a new action held: the yoke up / down / left / right,
 * the throttle, Start, gun, missile, service, coin. AC_TEST_SEED picks the walk. */
static void autoplay_test(long n, uint16_t *p, unsigned *x, unsigned *y, unsigned *z)
{
    static unsigned long long seed; static int init, left; static uint16_t held; static unsigned hx = 0x200, hy = 0x200, hz = 0x200;
    if (!init) { const char *e = getenv("AC_TEST_SEED"); seed = e ? strtoull(e, NULL, 0) : 12345; init = 1; }
    const long t = n - 300;
    if (t >= 0 && !(t >= 4000 && t % 4000 < 120)) *p |= IN_TEST;
    if (n > 400) {
        if (left > 0) left--;
        else {
            #define RND(k) (seed = (seed * 1103515245ull + 12345ull) % 2147483648ull, (unsigned)((seed / 65536) % (k)))
            const unsigned r = RND(100);
            held = 0; hx = hy = hz = 0x200;
            if      (r < 18) hy = 0x2F0;
            else if (r < 36) hy = 0x110;
            else if (r < 44) hx = 0x2F0;
            else if (r < 52) hx = 0x110;
            else if (r < 56) hz = 0x2F0;
            else if (r < 60) hz = 0x110;
            else if (r < 74) held = IN_START;
            else if (r < 82) held = IN_GUN;
            else if (r < 88) held = IN_MISSILE;
            else if (r < 94) held = IN_SERVICE;
            else if (r < 97) held = IN_COIN;
            left = 12 + (int)RND(20);
            #undef RND
        }
        *p |= held;
    }
    *x = hx; *y = hy; *z = hz;
}

/* AC_STAGE=k (a development test, autoplay only): start the chosen mode at stage k instead of the first. The sequencer at 0x3C68E copies a
 * 14-byte record {stage, 2 words, 2 pointers} to A6-0x7140 / -0x7132 / -0x712A / -0x70BC / -0x70B8; the records of a mode lie one after
 * another. When the game has just loaded a mode's first record (the stage word leaves 0xFFFF), record k takes its place. */
static void autoplay_stage(void)
{
    static const uint32_t first[4] = { 0x493DC, 0x4946C, 0x49566, 0x49796 };     /* stage 0's record, per mode (lists at 0x4938C) */
    static int stage = -2; static uint32_t last = 0;
    if (stage == -2) { const char *e = getenv("AC_STAGE"); stage = e ? atoi(e) : -1; }
    if (stage <= 0) return;
    const uint32_t now = rr_read(0xE00EC0, 2);
    if (last == 0xFFFF && now == 0) {
        const uint32_t mode = rr_read(0xE00EBE, 2) & 3, r = first[mode] + 14 * (uint32_t)stage;
        rr_write(0xE00EC0, 2, rr_read(r, 2)); rr_write(0xE00ECE, 2, rr_read(r + 2, 2)); rr_write(0xE00ED6, 2, rr_read(r + 4, 2));
        rr_write(0xE00F44, 4, rr_read(r + 6, 4)); rr_write(0xE00F48, 4, rr_read(r + 10, 4));
        /* the mission count has to agree with the stage, or the game never sees the mode's last mission and walks off the end of its list
         * (natively a stage of modes 1 and 2 is only reached at one mission number): stages per mission, then the last ones */
        static const uint8_t at[3][12] = { { 0, 1, 2, 2, 3, 3 }, { 0, 1, 1, 2, 2, 3, 3 }, { 0, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 4 } };
        const uint32_t w = rr_read(r, 2);
        rr_write(0xE00EC4, 2, mode == 3 ? w : w < 12 ? at[mode][w] : 0);
        fprintf(stderr, "[STAGE] mode %u: record %d at 0x%X (stage word %u)\n", mode, stage, r, rr_read(0xE00EC0, 2));
    }
    last = now;
}

/* AC_WIN=f (a development test, autoplay only): every mission is won f frames after it begins. The mission state word is A6-0x714C (the
 * dispatch at 0x3B282) and state 2 is the flight; what 0x3B3AE does when the last enemy is gone is done here: on to state 3 (the next
 * mission) or, after a mode's last mission, to state 4 (the results). So a run goes through the scenes BETWEEN the missions -- briefings,
 * the refuelling -- and on to the ending. One game per run. */
static int autoplay_win(void)
{
    static int win = -2, t;
    if (win == -2) { const char *e = getenv("AC_WIN"); win = e ? atoi(e) : 0; }
    if (win <= 0) return 0;
    if (rr_read(0xE00EB4, 2) != 2) t = 0;
    else if (++t >= win) {
        const int last = rr_read(0xE00EC6, 2) == rr_read(0xE00EC4, 2);
        fprintf(stderr, "[WIN] mode %u, mission %u (stage word %u)%s\n", rr_read(0xE00EBE, 2), rr_read(0xE00EC4, 2), rr_read(0xE00EC0, 2), last ? ": the last" : "");
        rr_write(0xE0ED66, 2, 0); rr_write(0xE00EF8, 2, 0xFFFF); rr_write(0xE0EBAA, 2, 0); rr_write(0xE0EC42, 2, 0);
        rr_write(0xE00EE8, 2, last ? 0x3C : 0xF0); rr_write(0xE00EB4, 2, last ? 4 : 3);
        if (last) { rr_write(0xE0ECFA, 2, 1); rr_write(0xE0ED02, 2, 0xFFFF); rr_write(0xE0ED00, 2, 3); rr_write(0xE0ECFC, 2, 0x82); }
        else rr_write(0xE006BC, 2, 3);
        t = 0;
    }
    return 1;
}

/* tools/mame/cov_trace_play.lua, frame for frame (its COV_MODE / COV_PLANE are AC_MODE / AC_PLANE): two coins (and one spare) from frame
 * 300, Start pulsed through the menus and now and then in flight, the yoke weaved, the throttle moved, the gun in bursts, missiles
 * pulsed; a new game every 7200 frames in the next mode and another plane. */
static void autoplay(long n, uint16_t *p, unsigned *roll, unsigned *pitch, unsigned *throttle)
{
    static int mode0 = -1, plane0, test = -1;
    if (test < 0) { const char *e = getenv("AC_AUTOPLAY"); test = e && !strcmp(e, "test"); }
    if (test) { autoplay_test(n, p, roll, pitch, throttle); return; }
    autoplay_stage();
    if (mode0 < 0) {
        const char *e = getenv("AC_MODE"), *f = getenv("AC_PLANE");
        mode0 = e ? atoi(e) : 0; plane0 = f ? atoi(f) : 0;
    }
    const int one = autoplay_win();
    const long m = one ? n : n % 7200, game = one ? 0 : n / 7200;
    if (m >= 300 && m < 480 && (m - 300) % 60 < 8) *p |= IN_COIN;
    if (m >= 600 && m % (m < 2000 ? 150 : 600) < 6) *p |= IN_START;
    unsigned x = 0x200, y = 0x200, t = 0x200;
    if (m >= 600 && m < 1500) {
        const long mode = (mode0 + game) % 4, plane = (plane0 + game * 3) % 6;
        if (m >= 620 && m < 740 && (m - 620) % 36 < 8 && (m - 620) / 36 < mode) x = 0x2F0;
        if (m >= 780 && m < 890 && (m - 780) % 18 < 6 && (m - 780) / 18 < plane) x = 0x2F0;
    } else if (m >= 1500) {
        static const unsigned wx[8] = { 0x200, 0x160, 0x200, 0x2A0, 0x200, 0x160, 0x200, 0x2A0 };
        static const unsigned wy[8] = { 0x200, 0x200, 0x200, 0x200, 0x180, 0x280, 0x200, 0x180 };
        static const unsigned wt[8] = { 0x2C0, 0x2C0, 0x200, 0x2C0, 0x140, 0x2C0, 0x2C0, 0x200 };
        const long w = (m / 90) % 8;
        x = wx[w]; y = wy[w]; t = wt[(m / 240) % 8];
    }
    *roll = x; *pitch = y; *throttle = t;
    if (m >= 1500 && m % 120 < 50) *p |= IN_GUN;
    if (m >= 1500 && m % 45 < 6) *p |= IN_MISSILE;
}

/* WIDESCREEN: the flight HUD is up while the SCORE / TIME LIMIT labels (text row 1) or the radar box (row 19, still there at time up) are on screen. The corner panels (score, kills, radar and its
 * blips -- polygons at depth 0 -- and the aircraft icon with its weapon bars, sprite tile 17) go to the screen edges; the reticle, its readouts
 * and the target markers are sprites that belong to the world's centre and stay. */
static const eng_hud_mark hud_marks[] = { { 1, 4, 0xD0AB }, { 1, 17, 0xD135 }, { 19, 1, 0xF13B } };
static const int hud_sprite_tiles[] = { 17 };
static const int hud_text_zones[][4] = {    /* score, kills / enemies, the radar box, the weapon counts (x0, y0, x1, y1) */
    { 0, 0, 160, 96 }, { 480, 0, 640, 96 }, { 0, 288, 200, 480 }, { 440, 288, 640, 480 } };

static const ss22_game game = {
    .name = "Air Combat 22", .tag = "AC", .lname = "ac", .logname = "airco22.log", .zip = "airco22b.zip",
    .out_gain = 2.4,                         /* not measured for this game yet */
    .board = &ac_board,
    .dsp = { { {"acs1ptl0.18k", "acs1ptl1.16k", "acs1ptl2.15k", "acs1ptl3.14k"},
               {"acs1ptm0.18j", "acs1ptm1.16j", "acs1ptm2.15j", "acs1ptm3.14j"},
               {"acs1ptu0.18f", "acs1ptu1.16f", "acs1ptu2.15f", "acs1ptu3.14f"} }, 4, ac_c25_exec },
    /* MAME: plain ROM_LOAD (no byte swap), the first wave chip at 0x400000, the second at 0x800000; output 2 is the seat's
     * "bodysonic" subwoofer at 0.5 (airco22b machine config) */
    .snd = { "acs1data.8k", { "acs1wav0.1", "acs1wav1.2" }, { 0x400000, 0x800000 }, 0x1000000, 0xFFFF, { 1, 2 }, { false, false },
             .aux = { { "Bodysonic", 0.5f } } },
    .video = { { "acs1cg0.8d", "acs1cg1.10d", "acs1cg2.12d", "acs1cg3.13d", "acs1cg4.14d", "acs1cg5.16d", "acs1cg6.18d", "acs1cg7.19d" },
               "acs1ccrl.3d", "acs1ccrh.1d", { "acs1scg0.12f", "acs1scg1.10f" }, 2, 0x1000000, 0xFF,
               false, false,
               .hud = { hud_marks, 3, -1, -1, true, false, hud_sprite_tiles, 1, hud_text_zones, 4 },
               .vics_aircombat = true },    /* MAME draw_sprites, NAMCOS22_AIR_COMBAT22 */
    .input = &input,
    .roms = k_roms, .n_roms = NROMS,
    .entry = L_5000,
    .polls_per_frame = 57745,               /* MAME: 57,744,842 main-CPU instructions in its first 1,000 frames (tools/mame/regtrace_run.sh) */
    .presses = presses, .n_presses = (int)(sizeof presses / sizeof *presses),
    .autoplay = autoplay,
};

int main(int argc, char **argv) { return ss22_main(argc, argv, &game); }
