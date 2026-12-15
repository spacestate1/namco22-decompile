/*
 * sb_input.c -- Starblade's cabinet on a keyboard, gamepads and joysticks: ONE flight stick (AN1 = X, AN2 = Y) that moves the sight, four
 * buttons (port H: 0x20, 0x08, 0x02, 0x01 = SHOOT1..4; the program ORs all four into one trigger at 0x4672, and its test menu uses SHOOT1 to select and
 * SHOOT2 to leave), coin, start, the Test switch (a TOGGLE, like MAME's PORT_SERVICE) and the Service button.
 * Every direction and button is bound on the Controls page through the shared engine/twin_stick.c (the cabinet's stick is its LEFT stick;
 * the right stick's four rows are not shown), and the MOUSE aims too: the sight goes where the pointer is, its buttons fire. How a position
 * reaches the program smoothly: THE SIGHT below. The module's interface is s21_host.h's, as Cyber Sled's src/host/s21_input.c.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "eng_cfg.h"
#include "eng_ui.h"
#include "twin_stick.h"
#include "ss22_host.h"
#include "s21_board.h"
#include "s21_host.h"
#include "s21_io.h"

enum { SB_B1 = TS_NDIR, SB_B2, SB_B3, SB_B4, SB_COIN, SB_START, SB_SERVICE, SB_NCTL };
static const ts_def ctl[SB_NCTL] = {
    [TS_L_UP]    = { "Sight up",    "up",    "Up",    "-lefty" },  [TS_L_DOWN]  = { "Sight down",  "down",  "Down",  "+lefty" },
    [TS_L_LEFT]  = { "Sight left",  "left",  "Left",  "-leftx" },  [TS_L_RIGHT] = { "Sight right", "right", "Right", "+leftx" },
    [TS_R_UP]    = { "-", "unused_ru", NULL, NULL }, [TS_R_DOWN] = { "-", "unused_rd", NULL, NULL },
    [TS_R_LEFT]  = { "-", "unused_rl", NULL, NULL }, [TS_R_RIGHT] = { "-", "unused_rr", NULL, NULL },
    [SB_B1]      = { "Fire (menu: select)", "button1", "Left Ctrl,Z", "a,+righttrigger" }, [SB_B2] = { "Fire 2 (menu: exit)", "button2", "Left Alt,X", "b,+lefttrigger" },
    [SB_B3]      = { "Fire 3", "button3", "Space,C", "x" },  [SB_B4] = { "Fire 4", "button4", "Left Shift,V", "y" },
    [SB_COIN]    = { "Coin", "coin", "5", "back" },  [SB_START] = { "Start", "start", "1,Return", "start" },
    [SB_SERVICE] = { "Service button", "service", "9", "leftshoulder" },
};
static const uint8_t btn_bit[4] = { 0x20, 0x08, 0x02, 0x01 };

static int test_on, test_prev, flip_y, mouse_on = 1, stick_pct = 100;
static void cfg_save(const char *k, const char *v) { eng_cfg_set(k, v); }

void s21_input_init(void)
{
    SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK);
    ts_init(ctl, SB_NCTL, cfg_save);
    ts_load_from(eng_cfg_get);
    const char *v = eng_cfg_get("flip_y"); flip_y = v && atoi(v);
    mouse_on = eng_cfg_int("mouse_aim", 1) != 0;
    stick_pct = eng_cfg_int("stick_speed", 100); if (stick_pct < 50 || stick_pct > 200) stick_pct = 100;
}
void s21_input_event(const SDL_Event *e) { ts_event(e); }

/*
 * THE SIGHT. The program (master 0x5C38) turns the stick into two angles: (count - centre) * gain, limited to +-0x1000 (22.5 degrees) sideways and
 * +-0xCCD (18 degrees) up and down, and filters nothing. Its factory calibration is 0x60..0xA0, so the whole picture is 64 x 51 counts: every count is
 * a visible jump, and anything past a quarter of the converter's range is the edge of the screen. The centre (RAM 0x10E336 / 0x10E338) and the gain
 * (0x10E346 / 0x10E348) are 16-bit words the program computes from the calibration (0xC140) and then only reads, so while a player aims we put a
 * finer position there -- gain 1 and "centre" = count - angle: the program's own arithmetic then yields our angle, to 1/4096 of the half range. The
 * recorded demo (RAM 0x10E008 = 1: counts from ROM times the same gain) and the operator test mode get the calibrated values back. Headless runs
 * never come here: every gate drives the ports themselves.
 */
#define MW(a) g_s21.mram[((a) - 0x100000) >> 1]
#define SH(a) g_s21.shared[((a) - 0x900000) >> 1]
#define YAW_MAX 4096
#define PITCH_MAX 3277
/* the calibration as 0xC140 reads it: false = not set yet (or nonsense) */
static bool calibration(uint32_t lo_a, uint32_t hi_a, int *centre, int *gain, int *half)
{
    const int lo = (int16_t)SH(lo_a), hi = (int16_t)SH(hi_a), d = hi - lo;
    if (!d || lo < 0 || hi < 0 || lo > 255 || hi > 255) return false;
    *gain = 0x2000 / d; *centre = ((d >> 1) + lo) & 0xFF; *half = d / 2;
    return true;
}
/* sets the two converter counts, and the fine angles while the game is played. x / y: -1..1, + = right / DOWN on the screen (the program's own
 * vertical angle points up: a larger count is a higher sight, the cabinet's yoke pulled back) */
static void set_aim(s21_inputs *in, double x, double y)
{
    int cx, gx, hx, cy, gy, hy;
    const bool cal = calibration(0x90FFB2, 0x90FFB6, &cx, &gx, &hx) && calibration(0x90FFBC, 0x90FFB8, &cy, &gy, &hy);
    if (test_on || !cal) {                               /* the test mode (and its calibration page): the whole stick, as the converter sees it */
        in->an[1] = (uint8_t)(0x80 + lround(x * 127)); in->an[2] = (uint8_t)(0x80 + lround(y * 104));
        return;
    }
    y = -y;
    const int rx = cx + (int)lround(x * hx), ry = cy + (int)lround(y * hy * 0.8);   /* 0.8: the program's limit up and down (0xCCD of 0x1000) */
    in->an[1] = (uint8_t)(rx < 0 ? 0 : rx > 255 ? 255 : rx); in->an[2] = (uint8_t)(ry < 0 ? 0 : ry > 255 ? 255 : ry);
    const bool demo = MW(0x10E008) == 1;
    const int sx = gx < 0 ? -1 : 1, sy = gy < 0 ? -1 : 1;
    MW(0x10E336) = (uint16_t)(demo ? cx : in->an[1] - sx * (int)lround(x * YAW_MAX));   MW(0x10E346) = (uint16_t)(demo ? gx : sx);
    MW(0x10E338) = (uint16_t)(demo ? cy : in->an[2] - sy * (int)lround(y * PITCH_MAX)); MW(0x10E348) = (uint16_t)(demo ? gy : sy);
}

static double aim_x, aim_y, key_vx, key_vy;              /* where the sight is, -1..1 of the program's limits */
static enum { BY_REST, BY_KEYS, BY_STICK, BY_MOUSE } by;
static int mouse_x = -1, mouse_y = -1; static bool mouse_wait;
static double clamp1(double v) { return v < -1 ? -1 : v > 1 ? 1 : v; }

/* the analog stick, both axes together: a ROUND deadzone, then 0..1 from its edge to full travel; the stick's circle is widened towards the
 * corners as it is pushed out, so the corners of the picture can be reached */
static bool stick(double *x, double *y)
{
    const double rx = ts_lever_raw(TS_L_LEFT, TS_L_RIGHT), ry = ts_lever_raw(TS_L_UP, TS_L_DOWN), m = hypot(rx, ry), dz = ts_deadzone() / 100.0;
    if (m <= dz || m <= 0) { *x = *y = 0; return false; }
    double f = (m - dz) / (0.97 - dz); if (f > 1) f = 1;
    const double ux = rx / m, uy = ry / m, big = fabs(ux) > fabs(uy) ? fabs(ux) : fabs(uy);
    f *= (1 + f * (1 / big - 1)) * stick_pct / 100.0;
    *x = clamp1(ux * f); *y = clamp1(uy * f);
    return true;
}
/* the mouse: the sight sits under the pointer. Where the program draws it, measured from its pictures at 15 positions (within 2 of 496 x 480 pixels):
 * 1.165 of the width * tan(yaw) beside, 1.5125 of the height * tan(pitch) / cos(yaw) above the point (0.499, 0.5046) of the picture */
static bool mouse(double *x, double *y, bool *moved)
{
    float nx, ny; bool inside; int mx, my;
    *moved = false;
    if (!mouse_on || !ss22_host_pointer(&nx, &ny, &inside)) return false;
    SDL_GetMouseState(&mx, &my);
    if (SDL_GetMouseFocus()) { *moved = mouse_x >= 0 && (mx != mouse_x || my != mouse_y); mouse_x = mx; mouse_y = my; }
    const double k = 32768 / 3.14159265358979;
    const double yaw = atan((nx - 0.499) / 1.165);
    *x = clamp1(yaw * k / YAW_MAX);
    *y = clamp1(atan((ny - 0.5046) / 1.5125 * cos(yaw)) * k / PITCH_MAX);
    return true;
}
static double key_axis(double v, double *vel, int d)     /* a held key: starts slowly for small corrections, the half picture in ~0.5 s */
{
    if (!d || d * *vel < 0) *vel = 0;
    if (d) { *vel += d * 0.0025; if (fabs(*vel) > 0.045) *vel = d * 0.045; }
    return clamp1(v + *vel);
}
static void aim(void)
{
    const int kx = (ts_digital(TS_L_RIGHT) ? 1 : 0) - (ts_digital(TS_L_LEFT) ? 1 : 0), ky = ((ts_digital(TS_L_DOWN) ? 1 : 0) - (ts_digital(TS_L_UP) ? 1 : 0)) * (flip_y ? -1 : 1);
    double sx, sy, mx = 0, my = 0; bool moved;
    const bool st = stick(&sx, &sy), ms = mouse(&mx, &my, &moved);
    if (flip_y) sy = -sy;
    if (kx || ky) by = BY_KEYS; else if (st) by = BY_STICK; else if (ms && moved) by = BY_MOUSE; else if (by == BY_MOUSE && !ms) by = BY_REST;
    switch (by) {
    case BY_MOUSE: aim_x = mx; aim_y = my; key_vx = key_vy = 0; break;
    case BY_STICK: aim_x += (sx - aim_x) * 0.5; aim_y += (sy - aim_y) * 0.5; break;       /* a 2-frame ease: hides a pad's own steps and noise */
    default:
        aim_x = key_axis(aim_x, &key_vx, kx); aim_y = key_axis(aim_y, &key_vy, ky);
        if (!kx) aim_x *= 0.92; if (!ky) aim_y *= 0.92;                                  /* let go: it springs back like the cabinet's, gently */
        break;
    }
}
bool s21_input_hide_pointer(void) { return mouse_on && by == BY_MOUSE; }

static void sight_send(int neutral)
{
    s21_inputs in; s21_io_default_inputs(&in);
    if (!neutral) {
        aim();
        /* DEV: SB_AIMTEST=<frame>:<x>,<y>;... = coins and Start by themselves from frame 1500, the sight put at x, y from each frame on */
        static const char *at; static int n, init; if (!init) { init = 1; at = getenv("SB_AIMTEST"); } n++;
        if (at) {
            for (const char *p = at; p; p = strchr(p, ';') ? strchr(p, ';') + 1 : NULL) { int f; double x, y; if (sscanf(p, "%d:%lf,%lf", &f, &x, &y) == 3 && n >= f) { aim_x = x; aim_y = y; } }
            const int c = n % 600; if (n >= 1500 && n < 3700) { if (c < 5 || (c >= 15 && c < 20)) in.mcuc &= (uint8_t)~0x20; if (c >= 40 && c < 46) in.mcub &= (uint8_t)~0x80; }
        }
        set_aim(&in, aim_x, aim_y);
        unsigned mb = mouse_on && SDL_GetMouseFocus() ? SDL_GetMouseState(NULL, NULL) : 0;
        if (mouse_wait) { if (!mb) mouse_wait = false; mb = 0; }                          /* the click that closed the menu is not a shot */
        for (int i = 0; i < 4; i++) if (ts_held(SB_B1 + i) || (i == 0 && (mb & SDL_BUTTON_LMASK)) || (i == 1 && (mb & SDL_BUTTON_RMASK))) in.mcuh &= (uint8_t)~btn_bit[i];
        if (ts_held(SB_COIN)) in.mcuc &= (uint8_t)~0x20;
        if (ts_held(SB_SERVICE)) in.mcuc &= (uint8_t)~0x80;
        if (ts_held(SB_START)) in.mcub &= (uint8_t)~0x80;
    } else set_aim(&in, aim_x, aim_y);
    in.dsw = (uint8_t)((in.dsw & ~1) | (test_on ? 0 : 1));
    static s21_inputs prev; static int log = -1; if (log < 0) log = getenv("SB_INLOG") != NULL;      /* SB_INLOG=1: every change of the ports; =2: and of the sight */
    if (log && memcmp(&prev, &in, sizeof in)) { fprintf(stderr, "[INPUT] b %02X c %02X h %02X dsw %02X x %02X y %02X\n", in.mcub, in.mcuc, in.mcuh, in.dsw, in.an[1], in.an[2]); prev = in; }
    if (log && *getenv("SB_INLOG") == '2') fprintf(stderr, "[SIGHT] by %d x %+.4f y %+.4f mode %u\n", (int)by, aim_x, aim_y, MW(0x10E008));
    s21_io_set_inputs(&in);
}
void s21_input_set_test(int on) { if (test_on != !!on) fprintf(stderr, "[INPUT] test switch %s\n", on ? "ON" : "OFF"); test_on = !!on; }
void s21_input_update(void)
{
    SDL_GameControllerUpdate(); SDL_JoystickUpdate();
    const int t = SDL_GetKeyboardState(NULL)[SDL_SCANCODE_F2];
    if (t && !test_prev) s21_input_set_test(!test_on);
    test_prev = t;
    sight_send(0);
}
void s21_input_neutral(void) { mouse_wait = true; sight_send(1); }      /* the menu / a pause: the sight stays where it is */

/* the Controls page */
static const int row_ctl[] = { TS_L_UP, TS_L_DOWN, TS_L_LEFT, TS_L_RIGHT, SB_B1, SB_B2, SB_B3, SB_B4, SB_COIN, SB_START, SB_SERVICE };
enum { NC = (int)(sizeof row_ctl / sizeof row_ctl[0]), P_MOUSE = NC, P_SPEED, P_FLIP, P_DEADZONE, P_TEST, P_RESET, P_N };
static int nrows(void) { return P_N; }
static bool has_value(int r) { return r != P_RESET; }
static bool capture_cb(const SDL_Event *e, void *u) { (void)u; return ts_capture_event(e); }
static void text(int r, char *l, size_t ln, char *v, size_t vn)
{
    if (r < NC) { snprintf(l, ln, "%s", ts_label(row_ctl[r])); ts_value_text(row_ctl[r], v, vn); return; }
    switch (r) {
    case P_MOUSE: snprintf(l, ln, "Mouse"); snprintf(v, vn, "%s", mouse_on ? "aims; left / right button fire" : "off"); break;
    case P_SPEED: snprintf(l, ln, "Stick sensitivity"); snprintf(v, vn, "%d%%", stick_pct); break;
    case P_FLIP: snprintf(l, ln, "Stick up / down"); snprintf(v, vn, "%s", flip_y ? "flight stick: push = down" : "push up = sight up"); break;
    case P_DEADZONE: snprintf(l, ln, "Stick deadzone"); snprintf(v, vn, "%d%%", ts_deadzone()); break;
    case P_TEST: snprintf(l, ln, "Test switch"); snprintf(v, vn, "%s (F2)", test_on ? "ON" : "OFF"); break;
    default: snprintf(l, ln, "Reset all controls"); snprintf(v, vn, "Enter: every row above back to its defaults"); break;
    }
}
static void change(int r, int dir)
{
    if (r < NC) { ts_change(row_ctl[r], dir); if (dir == 0) eng_ui_capture_input(capture_cb, NULL); return; }
    switch (r) {
    case P_MOUSE: mouse_on = !mouse_on; eng_cfg_set("mouse_aim", mouse_on ? "1" : "0"); break;
    case P_SPEED: { int v = stick_pct + (dir ? dir : 1) * 10; v = v < 50 ? 50 : v > 200 ? (dir ? 200 : 50) : v; stick_pct = v; char t[16]; snprintf(t, sizeof t, "%d", v); eng_cfg_set("stick_speed", t); break; }
    case P_FLIP: flip_y = !flip_y; eng_cfg_set("flip_y", flip_y ? "1" : "0"); break;
    case P_DEADZONE: { int v = ts_deadzone() + (dir ? dir : 1) * 5; if (!dir && v > 50) v = 0; ts_set_deadzone(v); break; }
    case P_TEST: s21_input_set_test(!test_on); break;
    default: if (dir == 0) for (int c = 0; c < NC; c++) ts_change(row_ctl[c], +1); break;
    }
}
static void notes(void (*line)(const char *fmt, ...))
{
    line("Enter on a row, then press a key or button, push a hat or move a stick (Esc cancels).");
    line("Left clears a row, Right puts its defaults back.");
}
static const eng_ui_page page = { "Controls", 640, 170, 20, nrows, has_value, NULL, text, change, notes };
const eng_ui_page *s21_input_page(void) { return &page; }
