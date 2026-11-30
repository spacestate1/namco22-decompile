/* ss22_input.c -- see ss22_input.h. Shared keyboard, pad and raw wheel/joystick input for Super System 22 games. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "ss22_input.h"
#include "eng_cfg.h"
#include "eng_ffb.h"
#include "eng_ui.h"
#include "ss22_board.h"
#include "ss22_gl.h"
#include "eng_display.h"

#define PAD_DEADZONE   4000     /* of 32767: an Xbox pad rests near 3000. 8000 left a quarter of the stick dead, and with the curve below the steering
                                * all came in the stick's outer half -- easing off a turn dropped it back towards the centre */
#define STICK_RATE     0x50     /* the most the stick moves the wheel in a frame (centre to full lock ~0.1 s): a stick flicked or let go
                                * jumped the wheel the whole way in one frame, and the car jerked */
#define WHEEL_DEADZONE 32      /* of 32767 (0.1% of the lock): a wheel's sensor noise. 1000 left +-4 degrees of the cabinet's 270 with no
                                * steering and no centring, the spring catching the wheel at its edge -- a notch at the centre in play */
#define MAX_ACTIONS    16
#define MAX_DEV        8
#define MAX_CAP_AXES   16

static const ss22_input_game *game;
static SDL_Scancode bound[MAX_ACTIONS];
static int rebinding = -1;                       /* action waiting for a key, button or axis, or -1 */
/* The stick's travel past the deadzone, t in 0..1, steers t^curve of full lock. A thumbstick's short throw driving the wheel linearly
 * was too sensitive to steer with ("controls too sensitive" on a pad); a curve keeps the centre fine and still reaches full lock. */
static const struct { const char *name; double curve; } steer_levels[] = {
    { "Linear", 1.0 }, { "Medium", 1.5 }, { "Smooth", 2.0 }, { "Very smooth", 2.5 } };
#define STEER_N ((int)(sizeof steer_levels / sizeof *steer_levels))
#define STEER_DEFAULT 1
static int steer_level = STEER_DEFAULT;
static bool test_latch, test_prev[MAX_ACTIONS];
static int service_frames;
static double tank_lev[2];                       /* tank games: the left and right levers, -1 back .. +1 forward */
static bool tank_keyed[2];                       /* a key / button / hat moved that lever: it springs back at the keys' pace */

/* ---- raw wheels / joysticks -------------------------------------------------
 * SDL game controllers keep their standard layout. Everything else (wheels,
 * pedal sets, arcade controls) is opened as SDL_Joystick.
 *
 * Axis settings use the same syntax as Rave Racer:
 *   joy_steer = <axis>[ invert]
 *   joy_gas   = <axis>[ invert][ positive|negative]
 *   joy_brake = <axis>[ invert][ positive|negative]
 *
 * A Controls-menu bind records the SDL GUID too, so a separate USB pedal set
 * is not confused with the wheel base, and the device's axis and button counts
 * (joy_<axis>_shape = A<axes>B<buttons>): one wheel can be several devices
 * under one GUID -- a Fanatec DD base is two "FANATEC Wheel"s (12 axes / 63
 * buttons and 8 axes / 108 buttons), and the first match need not be the one bound. "positive"/"negative" is learnt from
 * the direction in which the pedal moved while binding.
 */
typedef struct {
    int axis;
    bool invert;
    int direction;                              /* 0 auto, +1 pressed raises value, -1 lowers it */
    char guid[40];                              /* SDL GUID string; empty = first raw device */
    int shape_axes, shape_buttons;              /* the bound device's axis and button counts (0 = not recorded: the first GUID match) */
} raw_axis_bind;

typedef struct {
    SDL_Joystick *js;
    SDL_JoystickID id;
    char guid[40];
    char name[96];
} raw_dev;

typedef struct {
    bool rest_valid;
    int rest;
    int learned_direction;
} pedal_cal;

static raw_axis_bind joy_steer = { 0, false, 0, "" };
static raw_axis_bind joy_gas   = { -1, false, 0, "" };
static raw_axis_bind joy_brake = { -1, false, 0, "" };
static int joy_button[MAX_ACTIONS];
static char joy_button_guid[MAX_ACTIONS][40];
static raw_dev raws[MAX_DEV];
static pedal_cal gas_cal, brake_cal;

/* axis capture in the Controls menu: 0 steer, 1 gas, 2 brake */
static int axis_capture = -1;
static int cap_base[MAX_DEV][MAX_CAP_AXES];
static bool cap_valid[MAX_DEV][MAX_CAP_AXES];
static int cap_pbase[MAX_DEV][MAX_CAP_AXES];           /* the same for the standard gamepads (GitHub #21: their axes could not be bound) */
static bool cap_pvalid[MAX_DEV][MAX_CAP_AXES];
/* the buttons already held when a capture starts. GitHub #21: on a pad, the A press that OPENS a binding row also arrives as an
 * SDL_JOYBUTTONDOWN after the menu has acted on its SDL_CONTROLLERBUTTONDOWN (SDL queues the controller event first), so the very
 * press meant to start "move the stick..." was captured as the binding -- button 0 -- and no axis could ever be bound from the pad. */
#define MAX_CAP_BUTTONS 128
static bool cap_rheld[MAX_DEV][MAX_CAP_BUTTONS], cap_pheld[MAX_DEV][MAX_CAP_BUTTONS];

static const char *axis_cfg_name(int k) { return k == 0 ? "joy_steer" : k == 1 ? "joy_gas" : "joy_brake"; }
static const char *guid_cfg_name(int k) { return k == 0 ? "joy_steer_guid" : k == 1 ? "joy_gas_guid" : "joy_brake_guid"; }
static const char *shape_cfg_name(int k) { return k == 0 ? "joy_steer_shape" : k == 1 ? "joy_gas_shape" : "joy_brake_shape"; }
static raw_axis_bind *axis_bind(int k) { return k == 0 ? &joy_steer : k == 1 ? &joy_gas : &joy_brake; }

static void parse_axis(raw_axis_bind *b, const char *key, int def_axis)
{
    const char *v = eng_cfg_get(key);
    b->axis = v && *v ? atoi(v) : def_axis;
    b->invert = v && strstr(v, "invert") != NULL;
    b->direction = v && strstr(v, "positive") ? +1 : v && strstr(v, "negative") ? -1 : 0;
}

static void raw_bindings_load(void)
{
    parse_axis(&joy_steer, "joy_steer", 0);
    parse_axis(&joy_gas, "joy_gas", -1);
    parse_axis(&joy_brake, "joy_brake", -1);
    for (int k = 0; k < 3; k++) {
        raw_axis_bind *b = axis_bind(k);
        const char *g = eng_cfg_get(guid_cfg_name(k));
        snprintf(b->guid, sizeof b->guid, "%s", g ? g : "");
        const char *sh = eng_cfg_get(shape_cfg_name(k));
        if (!sh || sscanf(sh, "A%dB%d", &b->shape_axes, &b->shape_buttons) != 2) b->shape_axes = b->shape_buttons = 0;
    }
    for (int a = 0; a < MAX_ACTIONS; a++) joy_button[a] = -1;
    for (int a = 0; a < game->n && a < MAX_ACTIONS; a++) {
        char k[64]; snprintf(k, sizeof k, "joy_button_%s", game->actions[a].key);
        joy_button[a] = eng_cfg_int(k, -1);
        /* Legacy button keys overlap joy_gas/joy_brake axis settings. */
        if (!eng_cfg_get(k) && game->actions[a].axis == SS22_AX_NONE) {
            snprintf(k, sizeof k, "joy_%s", game->actions[a].key);
            joy_button[a] = eng_cfg_int(k, -1);
        }
        snprintf(k, sizeof k, "joy_button_%s_guid", game->actions[a].key);
        const char *guid = eng_cfg_get(k);
        snprintf(joy_button_guid[a], sizeof joy_button_guid[a], "%s", guid ? guid : "");
    }
}

static void raw_bind_save(int kind)
{
    raw_axis_bind *b = axis_bind(kind);
    char v[64];
    snprintf(v, sizeof v, "%d%s%s", b->axis, b->invert ? " invert" : "",
             b->direction > 0 ? " positive" : b->direction < 0 ? " negative" : "");
    eng_cfg_set(axis_cfg_name(kind), v);
    eng_cfg_set(guid_cfg_name(kind), b->guid);
    snprintf(v, sizeof v, "A%dB%d", b->shape_axes, b->shape_buttons);
    eng_cfg_set(shape_cfg_name(kind), v);
}

/* ---- keyboard bindings --------------------------------------------------- */
static void bindings_load(void)
{
    for (int a = 0; a < game->n; a++) {
        bound[a] = game->actions[a].def;
        char k[48]; snprintf(k, sizeof k, "key_%s", game->actions[a].key);
        const char *v = eng_cfg_get(k);
        if (v && *v) {
            const SDL_Scancode sc = SDL_GetScancodeFromName(v);
            if (sc != SDL_SCANCODE_UNKNOWN) bound[a] = sc;
        }
    }
    steer_level = eng_cfg_int("stick_steering", STEER_DEFAULT);
    if (steer_level < 0 || steer_level >= STEER_N) steer_level = STEER_DEFAULT;
}

static void steer_set(int level)
{
    steer_level = level;
    eng_cfg_set_int("stick_steering", level);
    fprintf(stderr, "[INPUT] stick steering = %s (saved)\n", steer_levels[level].name);
}

static void binding_set(int a, SDL_Scancode sc)
{
    bound[a] = sc;
    char k[48]; snprintf(k, sizeof k, "key_%s", game->actions[a].key);
    eng_cfg_set(k, SDL_GetScancodeName(sc));
    fprintf(stderr, "[INPUT] %s = %s (saved)\n", game->actions[a].label, SDL_GetScancodeName(sc));
}

static bool key_held(const uint8_t *k, int a)
{
    const SDL_Scancode alt = game->actions[a].alt;
    return k[bound[a]] || (alt != SDL_SCANCODE_UNKNOWN && k[alt]);
}

/* ---- the wheel motor (force feedback) -------------------------------------
 * The cabinet's Motor/Feedback PCB turns each UART0 byte of the MCU into a
 * steering torque (ss22_input_motor), played on the device the steering axis
 * is bound to (engine/eng_ffb.c). Settings: ffb_strength 0-100 (0 = off) and
 * ffb_invert for a wheel whose driver pushes the other way.
 *
 * With the game's torque word (ss22_input_game.torque) the force is taken from
 * the sum the 68K builds instead of the byte: the byte is that sum clamped,
 * cut to 64 steps and dithered by a 4-frame pattern, which the cabinet's motor
 * smoothed away but a modern wheel plays as a notch where the sign flips at the
 * centre. The terms also split into centring and road, each with its own gain
 * (ffb_centering / ffb_road, 0-200 %). */
static int ffb_strength = 100, ffb_centre = 100, ffb_road = 100;
static bool ffb_invert;
static double force;                             /* the last command, -1..1: negative pushes toward the higher A-D side */

/* the torque word's writes this frame: the running sum, term by term */
static int tq_sum[8], tq_n, tq_centre, tq_roadv;
static uint32_t tq_frame, tq_seen = ~0u;
extern uint32_t rr_frame;
static void torque_write(uint32_t v, int size)
{
    if (size != 2) return;
    if (rr_frame != tq_frame || tq_n >= (int)(sizeof tq_sum / sizeof *tq_sum)) { tq_frame = rr_frame; tq_n = 0; }
    tq_sum[tq_n++] = (int16_t)v;
    if (tq_n == game->torque.parts) {            /* the whole sum: split it into its terms */
        tq_centre = 0;
        for (int i = 0; i < tq_n; i++)
            if (game->torque.centre >> i & 1) tq_centre += tq_sum[i] - (i ? tq_sum[i - 1] : 0);
        tq_roadv = tq_sum[tq_n - 1] - tq_centre;
    } else { tq_centre = tq_sum[tq_n - 1]; tq_roadv = 0; }      /* a one-write path (the game's own centring mode) */
    tq_seen = rr_frame;
}

void ss22_input_close(void) { eng_ffb_close(); }

/* ---- controller / raw-device discovery ---------------------------------- */
typedef struct { SDL_GameController *gc; SDL_JoystickID id; } pad_dev;
static pad_dev pads[MAX_DEV];

/* a short kick on every connected game pad (the gun's recoil solenoid; a Steam Deck's own motors included). A pad without rumble ignores it. */
static bool pad_rumble = true;                                  /* Controls > Pad rumble on recoil (out_rumble in the cfg, as Time Crisis 2's) */
bool ss22_input_pad_rumble(void) { return pad_rumble; }
void ss22_input_rumble(uint16_t low, uint16_t high, uint32_t ms)
{
    if (!pad_rumble) return;
    for (int i = 0; i < MAX_DEV; i++) if (pads[i].gc) SDL_GameControllerRumble(pads[i].gc, low, high, ms);
}

static int pad_find(SDL_JoystickID id)
{
    for (int i = 0; i < MAX_DEV; i++) if (pads[i].gc && pads[i].id == id) return i;
    return -1;
}
static int raw_find(SDL_JoystickID id)
{
    for (int i = 0; i < MAX_DEV; i++) if (raws[i].js && raws[i].id == id) return i;
    return -1;
}

static void pad_scan(void)
{
    for (int i = 0; i < MAX_DEV; i++)
        if (pads[i].gc && !SDL_GameControllerGetAttached(pads[i].gc)) {
            SDL_GameControllerClose(pads[i].gc); pads[i].gc = NULL; pads[i].id = -1;
        }

    for (int j = 0, n = SDL_NumJoysticks(); j < n; j++) {
        if (!SDL_IsGameController(j)) continue;
        const SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(j);
        if (pad_find(id) >= 0) continue;
        int slot = -1;
        for (int i = 0; i < MAX_DEV; i++) if (!pads[i].gc) { slot = i; break; }
        if (slot < 0) break;
        SDL_GameController *c = SDL_GameControllerOpen(j);
        if (!c) continue;
        pads[slot].gc = c; pads[slot].id = id;
        fprintf(stderr, "[INPUT] gamepad %d: %s\n", slot, SDL_GameControllerName(c));
    }
}

static void raw_scan(void)
{
    for (int i = 0; i < MAX_DEV; i++)
        if (raws[i].js && !SDL_JoystickGetAttached(raws[i].js)) {
            eng_ffb_forget(raws[i].id);                                  /* the haptic side goes before its joystick */
            SDL_JoystickClose(raws[i].js); memset(&raws[i], 0, sizeof raws[i]); raws[i].id = -1;
        }

    for (int j = 0, n = SDL_NumJoysticks(); j < n; j++) {
        if (SDL_IsGameController(j)) continue;
        const SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(j);
        if (raw_find(id) >= 0) continue;
        int slot = -1;
        for (int i = 0; i < MAX_DEV; i++) if (!raws[i].js) { slot = i; break; }
        if (slot < 0) break;
        SDL_Joystick *js = SDL_JoystickOpen(j);
        if (!js) continue;
        raws[slot].js = js; raws[slot].id = id;
        const SDL_JoystickGUID guid = SDL_JoystickGetGUID(js);
        SDL_JoystickGetGUIDString(guid, raws[slot].guid, (int)sizeof raws[slot].guid);
        snprintf(raws[slot].name, sizeof raws[slot].name, "%s", SDL_JoystickName(js) ? SDL_JoystickName(js) : "joystick");
        fprintf(stderr, "[INPUT] raw %d: %s [%s], %d axes, %d buttons\n", slot, raws[slot].name, raws[slot].guid,
                SDL_JoystickNumAxes(js), SDL_JoystickNumButtons(js));
    }
}

static int raw_slot_for(const raw_axis_bind *b)
{
    if (b->guid[0]) {
        for (int i = 0; i < MAX_DEV; i++)
            if (raws[i].js && !strcmp(raws[i].guid, b->guid) &&
                (!b->shape_axes || (SDL_JoystickNumAxes(raws[i].js) == b->shape_axes &&
                                    SDL_JoystickNumButtons(raws[i].js) == b->shape_buttons))) return i;
        return -1;
    }
    for (int i = 0; i < MAX_DEV; i++) if (raws[i].js) return i;
    return -1;
}

/* the joystick an axis binding reads: a raw device (raw_slot_for), or -- only when the binding names its device (a GUID, saved by the
 * Controls page) -- a standard gamepad's underlying joystick. GitHub #21: a gamepad's sticks and triggers could not be bound at all.
 * The unbound default (`joy_steer = 0`, no GUID) stays on raw devices only, so a gamepad's left stick is never read twice. */
static SDL_Joystick *bind_js(const raw_axis_bind *b)
{
    const int d = raw_slot_for(b);
    if (d >= 0) return raws[d].js;
    if (!b->guid[0]) return NULL;
    for (int i = 0; i < MAX_DEV; i++) {
        if (!pads[i].gc) continue;
        SDL_Joystick *js = SDL_GameControllerGetJoystick(pads[i].gc);
        char g[40]; SDL_JoystickGetGUIDString(SDL_JoystickGetGUID(js), g, sizeof g);
        if (!strcmp(g, b->guid) && (!b->shape_axes || (SDL_JoystickNumAxes(js) == b->shape_axes && SDL_JoystickNumButtons(js) == b->shape_buttons)))
            return js;
    }
    return NULL;
}

/* the steering device's haptic side (engine/eng_ffb.c opens it once per device) */
static bool ffb_device(void)
{
    /* the candidates: the devices sharing the steering binding's GUID -- the one the axis is read from first, then those SDL
     * calls haptic, then the rest. A Fanatec DD base is two "FANATEC Wheel"s under one GUID and the motor need not sit on the
     * steering axis' one; eng_ffb_device_from() opens the first that takes a force */
    SDL_Joystick *cand[MAX_DEV];
    int n = 0;
    const int first = joy_steer.axis >= 0 ? raw_slot_for(&joy_steer) : -1;
    for (int pass = 0; pass < 3 && first >= 0; pass++)
        for (int i = 0; i < MAX_DEV; i++) {
            if (!raws[i].js || (joy_steer.guid[0] && strcmp(raws[i].guid, joy_steer.guid))) continue;
            const bool capable = eng_ffb_capable(raws[i].js);
            if (pass == 0 ? i == first : pass == 1 ? i != first && capable : i != first && !capable) cand[n++] = raws[i].js;
        }
    return eng_ffb_device_from(cand, n);
}

static void ffb_apply(void)
{
    if (game->wheel_motor && ffb_device()) eng_ffb_force_f(force, ffb_strength, joy_steer.invert != ffb_invert);
}

/* THE HANDLE SOLENOID (kick_wheel games): a few frames of alternating force, the jolt the cabinet's handle gives with each shot */
static int kick_left;
void ss22_input_kick(void)
{
    if (!game || !game->kick_wheel || !ffb_strength) return;
    kick_left = 6;
    static int lg = -1; if (lg < 0) lg = getenv("SS22_INLOG") != NULL;
    if (lg) fprintf(stderr, "[INPUT] kick (handle solenoid)%s\n", ffb_device() ? " on the wheel" : ": no force-feedback wheel bound");
}
void ss22_input_kick_frame(void)
{
    if (kick_left <= 0) return;
    kick_left--;
    if (!ffb_device()) return;
    eng_ffb_force_f(kick_left == 0 ? 0.0 : (kick_left & 1) ? 0.9 : -0.9, ffb_strength, joy_steer.invert != ffb_invert);
}

void ss22_input_motor(uint8_t b)
{
    if (!game || !game->wheel_motor) return;
    /* the torque sum while the game builds it (this frame or the last); the byte when it does not (menus, attract) */
    if (game->torque.addr && tq_seen != ~0u && rr_frame - tq_seen <= 1) {
        double t = (tq_centre * ffb_centre + tq_roadv * ffb_road) / 100.0;
        if (t > game->torque.limit) t = game->torque.limit;
        if (t < -game->torque.limit) t = -game->torque.limit;
        force = t / game->torque.limit;
    } else force = eng_ffb_decode(b) / 63.0;
    ffb_apply();
}

/* Explicit button bindings also accept standard game controllers. */
static SDL_Joystick *button_device(SDL_JoystickID id)
{
    int d = raw_find(id);
    if (d >= 0) return raws[d].js;
    d = pad_find(id);
    return d >= 0 ? SDL_GameControllerGetJoystick(pads[d].gc) : NULL;
}

static bool button_matches(SDL_Joystick *js, int a)
{
    if (!js || joy_button[a] >= SDL_JoystickNumButtons(js)) return false;
    if (joy_button_guid[a][0]) {
        char guid[40];
        SDL_JoystickGetGUIDString(SDL_JoystickGetGUID(js), guid, sizeof guid);
        if (strcmp(guid, joy_button_guid[a])) return false;
    }
    return SDL_JoystickGetButton(js, joy_button[a]) != 0;
}

static bool raw_button_held(int a)
{
    if (a < 0 || a >= game->n || joy_button[a] < 0) return false;
    for (int i = 0; i < MAX_DEV; i++) {
        if (button_matches(raws[i].js, a)) return true;
        if (pads[i].gc && button_matches(SDL_GameControllerGetJoystick(pads[i].gc), a)) return true;
    }
    return false;
}

/* ---- Controls menu ------------------------------------------------------- */
static bool centred(int i) { return game->pedal_rest[i] != 0; }      /* a flight channel (ss22_input_game.pedal_rest) */
static bool pitch_invert;                                       /* flight: pitch reversed (pitch_invert in the cfg) */
static int nflight(void) { return centred(0) ? 1 : 0; }          /* the Invert pitch row */
static int action_axis(int a)
{
    switch (game->actions[a].axis) {
    case SS22_AX_WHEEL_LEFT: case SS22_AX_WHEEL_RIGHT: return 0;
    case SS22_AX_PEDAL1: case SS22_AX_PEDAL1_NEG: return 1;
    case SS22_AX_PEDAL2: case SS22_AX_PEDAL2_NEG: return 2;
    default: return -1;
    }
}
static bool capture_input(const SDL_Event *e, void *u);

static void axis_capture_begin(int kind)
{
    axis_capture = kind;
    memset(cap_valid, 0, sizeof cap_valid);
    for (int d = 0; d < MAX_DEV; d++) if (raws[d].js) {
        const int na = SDL_JoystickNumAxes(raws[d].js) < MAX_CAP_AXES ? SDL_JoystickNumAxes(raws[d].js) : MAX_CAP_AXES;
        for (int a = 0; a < na; a++) {
            cap_base[d][a] = SDL_JoystickGetAxis(raws[d].js, a);
            cap_valid[d][a] = true;
        }
    }
    memset(cap_pvalid, 0, sizeof cap_pvalid);
    for (int d = 0; d < MAX_DEV; d++) if (pads[d].gc) {
        SDL_Joystick *js = SDL_GameControllerGetJoystick(pads[d].gc);
        const int na = SDL_JoystickNumAxes(js) < MAX_CAP_AXES ? SDL_JoystickNumAxes(js) : MAX_CAP_AXES;
        for (int a = 0; a < na; a++) { cap_pbase[d][a] = SDL_JoystickGetAxis(js, a); cap_pvalid[d][a] = true; }
    }
    memset(cap_rheld, 0, sizeof cap_rheld); memset(cap_pheld, 0, sizeof cap_pheld);
    for (int d = 0; d < MAX_DEV; d++) {
        SDL_Joystick *rj = raws[d].js, *pj = pads[d].gc ? SDL_GameControllerGetJoystick(pads[d].gc) : NULL;
        for (int b = 0; rj && b < SDL_JoystickNumButtons(rj) && b < MAX_CAP_BUTTONS; b++) cap_rheld[d][b] = SDL_JoystickGetButton(rj, b) != 0;
        for (int b = 0; pj && b < SDL_JoystickNumButtons(pj) && b < MAX_CAP_BUTTONS; b++) cap_pheld[d][b] = SDL_JoystickGetButton(pj, b) != 0;
    }
}
/* a button that was down when the capture began: ignored until it is released (then a new press of it binds) */
static bool *cap_held_slot(SDL_JoystickID id, int b)
{
    if (b < 0 || b >= MAX_CAP_BUTTONS) return NULL;
    int d = raw_find(id); if (d >= 0) return &cap_rheld[d][b];
    d = pad_find(id);     if (d >= 0) return &cap_pheld[d][b];
    return NULL;
}

static void axis_label(int kind, char *v, size_t vn)
{
    if (axis_capture == kind) {
        snprintf(v, vn, "%s", kind == 0 ? (centred(0) ? "move the stick..." : "move wheel...") : centred(kind - 1) ? (kind == 1 ? "move for pitch..." : "move throttle...") : kind == 1 ? "press gas..." : "press brake...");
        return;
    }
    const raw_axis_bind *b = axis_bind(kind);
    if (b->axis < 0) { snprintf(v, vn, "(not bound)"); return; }
    snprintf(v, vn, "axis %d%s%s", b->axis, b->invert ? " (inv)" : "",
             raw_slot_for(b) < 0 && b->guid[0] ? " (disconnected)" : "");
}

static int nsw(void) { return (game->test_bit ? 1 : 0) + (game->service_bit ? 1 : 0); }
static int nffb0(void) { return game->wheel_motor ? (game->torque.addr ? 4 : 2) : game->kick_wheel ? 1 : 0; }   /* motor: Force feedback, FFB direction[, FFB centering, FFB road effects]; kick only: Force feedback */
static int nffb(void) { return nffb0() + (game->wheel_motor ? 2 : 0); }   /* + FFB keep-alive restart, FFB log (GitHub #73) */
static int gun_flash_on = 1;                                     /* light-gun games: draw the shot flash (gun_flash in the cfg; ss22_gl.c hides it when 0) */
static int ngun(void) { return game->trackball ? 12 : game->light_gun ? 5 : game->kick_wheel ? 1 : 0; }   /* Gun shot flash, Gun border, Pad aim speed, Pad aim deadzone, Pad rumble on recoil -- or (kick_wheel: Pad rumble on recoil) -- or Trackball sensitivity, orientation, keys/pad steering, keys/pad smoothing, pad+keys invert x/y, mouse invert x/y, swap stick axes, stick layout, stick deadzone, stick curve */
static int aim_speed = 100;                                     /* light gun: % of the default crosshair speed for the sticks / D-pad / arrow keys (aim_speed in the cfg) */
static int aim_dz = 12;                                         /* light gun: the sticks' deadzone, % of full deflection (aim_deadzone in the cfg; 12% = the old PAD_DEADZONE) */
static int tb_sens = 100;                                       /* trackball: % of the default counts per mouse pixel / stick deflection (tb_sens in the cfg) */
static bool tb_direct;                                          /* trackball: MAME's "Direct" orientation instead of the cabinet's 45-degree "Natural" */
static int tb_steer = 40;                                       /* trackball, keys / pad: the sideways roll at full deflection, % of the forward roll (tb_steer in the cfg) */
static int tb_smooth = 2;                                       /* trackball, keys / D-pad: how a press spins the ball up and down (tb_smooth: 0 off .. 3 heavy) */
static bool tb_pinv_x, tb_pinv_y;                               /* trackball: invert left/right, forward/back for the pad and the keys (tb_pad_invert_x / _y) */
static bool tb_minv_x, tb_minv_y;                               /* trackball: the same for the mouse / USB trackball (tb_mouse_invert_x / _y); both pairs start
                                                                 * from the old shared tb_invert_x / tb_invert_y when a cfg has only those */
static bool tb_swap;                                            /* trackball: the stick's X and Y swapped -- in twin-stick layout, the two sticks' roles (tb_swap_stick) */
static bool tb_twin;                                            /* trackball: twin-stick layout -- left stick Y runs, right stick X steers (tb_twin_stick) */
static int tb_dz = 12;                                          /* trackball: the sticks' deadzone, % of full deflection (tb_stick_deadzone; 12% = PAD_DEADZONE) */
static int tb_curve = 16;                                       /* trackball: the steering stick's response curve x10 -- 10 linear .. 30 (tb_stick_curve; 16 = the old fixed 1.6) */
static const struct { const char *name; int frames; } tb_smooth_levels[] = { {"off (instant)", 1}, {"light", 6}, {"normal", 12}, {"heavy", 24} };
void ss22_snd_trackball_direct(bool on);
void ss22_snd_trackball(int dx, int dy);                         /* engine/ss22_snd.c */
static int ntank_rows(void) { return game->tank ? game->ntank + 1 : 0; }   /* a tank game: its twin-stick rows and the Stick deadzone */
static int tank_row0(void) { return nsw() + nffb() + ngun() + nflight() + 2 + game->n; }
static int pg_n(void) { return tank_row0() + ntank_rows(); }    /* the switches, the FFB rows, the gun rows, Reset, Stick steering, the actions, the tank rows */
static bool pg_val(int r) { return (r >= nsw() && r < nsw() + nffb() + ngun() + nflight()) || r == nsw() + nffb() + ngun() + nflight() + 1 || r >= tank_row0(); }
static void tank_save(const char *k, const char *v) { eng_cfg_set(k, v); }
/* SS22_FAKESTICKS=F (TEST, tank games): two SDL virtual joysticks of ONE model (same GUID: two of the same arcade stick), 2 axes and 3
 * buttons each, attached at start; from frame F: both forward 120 f, left forward + right back 120 f, both back 120 f, centre 60 f,
 * button 0 of the second stick 20 f; before that button 1 of stick 1 at 400 and 800 (coin), button 2 of stick 2 at 1000-1200 (start), both forward 20 f at 1400 and 1600. Bind them in the cfg (ja:-1.0@1@<guid> ...; the GUID is logged) and read SS22_INLOG=1. */
static SDL_Joystick *fake_js[2];
static long fake_from = -1, fake_f;
static void fakesticks_init(void)
{
    const char *e = getenv("SS22_FAKESTICKS");
    if (!e) return;
    fake_from = atol(e);
#if SDL_VERSION_ATLEAST(2, 24, 0)
    for (int i = 0; i < 2; i++) {
        SDL_VirtualJoystickDesc d; SDL_zero(d);
        d.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION; d.type = SDL_JOYSTICK_TYPE_ARCADE_STICK;
        d.naxes = 2; d.nbuttons = 3; d.vendor_id = 0x1234; d.product_id = 0x5678; d.name = "Fake arcade stick (SS22_FAKESTICKS)";
        const int idx = SDL_JoystickAttachVirtualEx(&d);
        if (idx >= 0) fake_js[i] = SDL_JoystickOpen(idx);
        char g[40] = ""; if (fake_js[i]) SDL_JoystickGetGUIDString(SDL_JoystickGetGUID(fake_js[i]), g, sizeof g);
        fprintf(stderr, "[INPUT] SS22_FAKESTICKS: stick %d %s %s\n", i + 1, fake_js[i] ? "attached" : SDL_GetError(), g);
    }
#endif
}
static void fakesticks_frame(void)
{
#if SDL_VERSION_ATLEAST(2, 24, 0)
    if (!fake_js[0] || !fake_js[1]) return;
    const long t = fake_f++ - fake_from;
    int l = 0, r = 0;
    SDL_JoystickSetVirtualButton(fake_js[0], 1, (Uint8)(fake_f % 400 < 6 && fake_f >= 300 && fake_f < 900));     /* button 1: bind coin / start to try a match */
    SDL_JoystickSetVirtualButton(fake_js[1], 2, (Uint8)(fake_f % 100 < 6 && fake_f >= 1000 && fake_f < 1300));
    if (fake_f >= 1400 && fake_f < 1800 && fake_f % 200 < 20) l = r = -32767;                                          /* the battlefield select's pedal */
    if (t >= 0 && t < 120) l = r = -32767;
    else if (t >= 120 && t < 240) { l = -32767; r = 32767; }
    else if (t >= 240 && t < 360) l = r = 32767;
    SDL_JoystickSetVirtualAxis(fake_js[0], 1, (Sint16)l); SDL_JoystickSetVirtualAxis(fake_js[1], 1, (Sint16)r);
    SDL_JoystickSetVirtualButton(fake_js[1], 0, (Uint8)(t >= 420 && t < 440));
    SDL_JoystickUpdate();
#endif
}
static bool tank_capture(const SDL_Event *e, void *u) { (void)u; return ts_capture_event(e); }

static void pg_text(int r, char *l, size_t ln, char *v, size_t vn)
{
    *v = 0;
    if (game->tank && r >= tank_row0()) {
        const int c = r - tank_row0();
        if (c < game->ntank) { snprintf(l, ln, "%s", ts_label(c)); ts_value_text(c, v, vn); }
        else { snprintf(l, ln, "Stick deadzone"); snprintf(v, vn, "%d%%", ts_deadzone()); }
        return;
    }
    if (game->test_bit && r == 0) { snprintf(l, ln, "Test mode"); snprintf(v, vn, "%s", test_latch ? "ON" : "OFF"); return; }
    if (game->service_bit && r == (game->test_bit ? 1 : 0)) { snprintf(l, ln, "Service button"); snprintf(v, vn, "press"); return; }
    r -= nsw();
    if (r == 0 && nffb()) {
        snprintf(l, ln, "Force feedback");
        if (ffb_strength) snprintf(v, vn, "%d%%%s", ffb_strength, ffb_device() ? "" : " (no FFB wheel bound)");
        else snprintf(v, vn, "OFF");
        return;
    }
    if (r == 1 && nffb0() > 1) { snprintf(l, ln, "FFB direction"); snprintf(v, vn, "%s", ffb_invert ? "reversed" : "normal"); return; }
    if (r == 2 && nffb0() > 2) { snprintf(l, ln, "FFB centering"); snprintf(v, vn, "%d%%", ffb_centre); return; }
    if (r == 3 && nffb0() > 2) { snprintf(l, ln, "FFB road effects"); snprintf(v, vn, "%d%%", ffb_road); return; }
    if (game->wheel_motor && r == nffb0()) { snprintf(l, ln, "FFB keep-alive restart"); snprintf(v, vn, "%s", eng_ffb_restart() ? "ON (every second)" : "OFF (only when stopped)"); return; }
    if (game->wheel_motor && r == nffb0() + 1) { snprintf(l, ln, "FFB log"); snprintf(v, vn, "%s", eng_ffb_log() ? "ON (once a second, to the log)" : "OFF"); return; }
    r -= nffb();
    if (r == 0 && ngun() && game->trackball) { snprintf(l, ln, "Trackball / mouse sensitivity"); snprintf(v, vn, "%d%%", tb_sens); return; }
    if (r == 1 && ngun() && game->trackball) { snprintf(l, ln, "Trackball orientation"); snprintf(v, vn, "%s", tb_direct ? "direct" : "natural (the cabinet's)"); return; }
    if (r == 2 && game->trackball) { snprintf(l, ln, "Keys / pad steering"); snprintf(v, vn, "%d%%", tb_steer); return; }
    if (r == 3 && game->trackball) { snprintf(l, ln, "Keys / pad smoothing"); snprintf(v, vn, "%s", tb_smooth_levels[tb_smooth].name); return; }
    if (r == 4 && game->trackball) { snprintf(l, ln, "Pad / keys: invert left / right"); snprintf(v, vn, "%s", tb_pinv_x ? "ON" : "OFF"); return; }
    if (r == 5 && game->trackball) { snprintf(l, ln, "Pad / keys: invert forward / back"); snprintf(v, vn, "%s", tb_pinv_y ? "ON" : "OFF"); return; }
    if (r == 6 && game->trackball) { snprintf(l, ln, "Mouse / trackball: invert left / right"); snprintf(v, vn, "%s", tb_minv_x ? "ON" : "OFF"); return; }
    if (r == 7 && game->trackball) { snprintf(l, ln, "Mouse / trackball: invert forward / back"); snprintf(v, vn, "%s", tb_minv_y ? "ON" : "OFF"); return; }
    if (r == 8 && game->trackball) { snprintf(l, ln, tb_twin ? "Swap sticks (run <-> steer)" : "Swap stick axes (X <-> Y)"); snprintf(v, vn, "%s", tb_swap ? "ON" : "OFF"); return; }
    if (r == 9 && game->trackball) { snprintf(l, ln, "Pad stick layout"); snprintf(v, vn, "%s", tb_twin ? "twin: left Y runs, right X steers" : "left stick runs and steers"); return; }
    if (r == 10 && game->trackball) { snprintf(l, ln, "Pad stick deadzone"); snprintf(v, vn, "%d%%", tb_dz); return; }
    if (r == 11 && game->trackball) { snprintf(l, ln, "Pad steering curve"); if (tb_curve == 10) snprintf(v, vn, "linear"); else snprintf(v, vn, "%d.%d (finer near centre)", tb_curve / 10, tb_curve % 10); return; }
    if (r == 4 && game->light_gun) { snprintf(l, ln, "Pad rumble on recoil"); snprintf(v, vn, "%s", pad_rumble ? "ON" : "OFF"); return; }
    if (r == 0 && !game->light_gun && game->kick_wheel) { snprintf(l, ln, "Pad rumble on recoil"); snprintf(v, vn, "%s", pad_rumble ? "ON" : "OFF"); return; }
    if (r == 0 && game->light_gun) { snprintf(l, ln, "Gun shot flash"); snprintf(v, vn, "%s", gun_flash_on ? "ON (as the arcade)" : "OFF (no white flash)"); return; }
    if (r == 1 && game->light_gun) { snprintf(l, ln, "Gun border"); if (g_eng_disp.gun_border) snprintf(v, vn, "%d%%", g_eng_disp.gun_border); else snprintf(v, vn, "OFF"); return; }
    if (r == 2 && game->light_gun) { snprintf(l, ln, "Pad / keys aim speed"); snprintf(v, vn, "%d%%", aim_speed); return; }
    if (r == 3 && game->light_gun) { snprintf(l, ln, "Pad aim deadzone"); snprintf(v, vn, "%d%%", aim_dz); return; }
    r -= ngun();
    if (r == 0 && nflight()) { snprintf(l, ln, "Invert pitch"); snprintf(v, vn, "%s", pitch_invert ? "ON" : "OFF"); return; }
    r -= nflight();
    if (r == 0) { snprintf(l, ln, "Reset to defaults (keys, buttons, axes)"); return; }
    if (r == 1) { snprintf(l, ln, centred(0) ? "Stick response" : "Stick steering"); snprintf(v, vn, "%s", steer_levels[steer_level].name); return; }
    r -= 2;
    const int a = r;
    snprintf(l, ln, "%s", game->actions[a].label);
    if (rebinding == a) {
        snprintf(v, vn, "%s", action_axis(a) >= 0 ? "key, button or move control..." : "press key or button...");
        return;
    }
    const char *key = SDL_GetScancodeName(bound[a]);
    snprintf(v, vn, "%s", key && *key ? key : "(none)");
    if (joy_button[a] >= 0) {
        size_t used = strlen(v);
        snprintf(v + used, vn - used, " / button %d", joy_button[a]);
    }
    const int kind = action_axis(a);
    if (kind >= 0 && axis_bind(kind)->axis >= 0) {
        char label[128];
        axis_label(kind, label, sizeof label);
        size_t used = strlen(v);
        snprintf(v + used, vn - used, " / %s", label);
    }
}

static void pg_change(int r, int dir)
{
    if (game->tank && r >= tank_row0()) {                /* a twin-stick row: Enter binds, Left clears, Right puts its defaults back */
        const int c = r - tank_row0();
        if (c < game->ntank) { ts_change(c, dir); if (dir == 0) eng_ui_capture_input(tank_capture, NULL); }
        else { int v = ts_deadzone() + (dir ? dir : 1) * 5; if (!dir && v > 50) v = 0; ts_set_deadzone(v); }   /* Enter cycles */
        return;
    }
    if (r == nsw() + nffb() + ngun() + nflight() + 1) {  /* Stick steering: left/right step through the levels, a press moves on (wrapping) */
        const int lv = dir < 0 ? steer_level - 1 : dir > 0 ? steer_level + 1 : (steer_level + 1) % STEER_N;
        if (lv >= 0 && lv < STEER_N) steer_set(lv);
        return;
    }
    if (dir != 0 && !pg_val(r)) return;
    if (game->test_bit && r == 0) { test_latch = !test_latch; fprintf(stderr, "[INPUT] test switch %s\n", test_latch ? "ON" : "OFF"); eng_ui_set_open(false); return; }
    if (game->service_bit && r == (game->test_bit ? 1 : 0)) { service_frames = 12; eng_ui_set_open(false); return; }
    r -= nsw();
    if (r == 0 && nffb()) {                                        /* Left/Right 10% steps, Enter cycles */
        ffb_strength = dir ? ffb_strength + 10 * dir : (ffb_strength + 10) % 110;
        if (ffb_strength < 0) ffb_strength = 0;
        if (ffb_strength > 100) ffb_strength = 100;
        eng_cfg_set_int("ffb_strength", ffb_strength);
        return;
    }
    if (r == 1 && nffb0() > 1) { ffb_invert = !ffb_invert; eng_cfg_set_int("ffb_invert", ffb_invert); return; }
    if ((r == 2 || r == 3) && nffb0() > 2) {                      /* 0-200 %: Left/Right 10% steps, Enter cycles */
        int *g = r == 2 ? &ffb_centre : &ffb_road;
        *g = dir ? *g + 10 * dir : (*g + 10) % 210;
        if (*g < 0) *g = 0;
        if (*g > 200) *g = 200;
        eng_cfg_set_int(r == 2 ? "ffb_centering" : "ffb_road", *g);
        return;
    }
    if (game->wheel_motor && r == nffb0()) { eng_ffb_set_restart(!eng_ffb_restart()); eng_cfg_set_int("ffb_restart", eng_ffb_restart()); return; }
    if (game->wheel_motor && r == nffb0() + 1) { eng_ffb_set_log(!eng_ffb_log()); eng_cfg_set_int("ffb_log", eng_ffb_log());
        fprintf(stderr, "[FFB] log %s\n", eng_ffb_log() ? "ON" : "OFF"); return; }
    r -= nffb();
    if (r == 0 && ngun() && game->trackball) {                    /* 25..400 %: Left/Right 25% steps, Enter cycles */
        tb_sens = dir ? tb_sens + 25 * dir : (tb_sens >= 400 ? 25 : tb_sens + 25);
        if (tb_sens < 25) tb_sens = 25;
        if (tb_sens > 400) tb_sens = 400;
        eng_cfg_set_int("tb_sens", tb_sens);
        return;
    }
    if (r == 1 && ngun() && game->trackball) { tb_direct = !tb_direct; ss22_snd_trackball_direct(tb_direct); eng_cfg_set_int("tb_direct", tb_direct); return; }
    if (r == 2 && game->trackball) {                               /* 10..100 %: Left/Right 10% steps, Enter cycles */
        tb_steer = dir ? tb_steer + 10 * dir : (tb_steer >= 100 ? 10 : tb_steer + 10);
        if (tb_steer < 10) tb_steer = 10;
        if (tb_steer > 100) tb_steer = 100;
        eng_cfg_set_int("tb_steer", tb_steer);
        return;
    }
    if (r == 3 && game->trackball) {
        tb_smooth = dir ? tb_smooth + dir : (tb_smooth + 1) % 4;
        if (tb_smooth < 0) tb_smooth = 0;
        if (tb_smooth > 3) tb_smooth = 3;
        eng_cfg_set_int("tb_smooth", tb_smooth);
        return;
    }
    if (r == 4 && game->trackball) { tb_pinv_x = !tb_pinv_x; eng_cfg_set_int("tb_pad_invert_x", tb_pinv_x); return; }
    if (r == 5 && game->trackball) { tb_pinv_y = !tb_pinv_y; eng_cfg_set_int("tb_pad_invert_y", tb_pinv_y); return; }
    if (r == 6 && game->trackball) { tb_minv_x = !tb_minv_x; eng_cfg_set_int("tb_mouse_invert_x", tb_minv_x); return; }
    if (r == 7 && game->trackball) { tb_minv_y = !tb_minv_y; eng_cfg_set_int("tb_mouse_invert_y", tb_minv_y); return; }
    if (r == 8 && game->trackball) { tb_swap = !tb_swap; eng_cfg_set_int("tb_swap_stick", tb_swap); return; }
    if (r == 9 && game->trackball) { tb_twin = !tb_twin; eng_cfg_set_int("tb_twin_stick", tb_twin); return; }
    if (r == 10 && game->trackball) {                              /* 0..40 %: Left/Right 2% steps, Enter cycles */
        tb_dz = dir ? tb_dz + 2 * dir : (tb_dz >= 40 ? 0 : tb_dz + 2);
        if (tb_dz < 0) tb_dz = 0;
        if (tb_dz > 40) tb_dz = 40;
        eng_cfg_set_int("tb_stick_deadzone", tb_dz);
        return;
    }
    if (r == 11 && game->trackball) {                              /* 1.0..3.0: Left/Right 0.2 steps, Enter cycles */
        tb_curve = dir ? tb_curve + 2 * dir : (tb_curve >= 30 ? 10 : tb_curve + 2);
        if (tb_curve < 10) tb_curve = 10;
        if (tb_curve > 30) tb_curve = 30;
        eng_cfg_set_int("tb_stick_curve", tb_curve);
        return;
    }
    if (r == 2 && game->light_gun) {                               /* 25..300 %: Left/Right 25% steps, Enter cycles */
        aim_speed = dir ? aim_speed + 25 * dir : (aim_speed >= 300 ? 25 : aim_speed + 25);
        if (aim_speed < 25) aim_speed = 25;
        if (aim_speed > 300) aim_speed = 300;
        eng_cfg_set_int("aim_speed", aim_speed);
        return;
    }
    if (r == 3 && game->light_gun) {                               /* 0..40 %: Left/Right 2% steps, Enter cycles */
        aim_dz = dir ? aim_dz + 2 * dir : (aim_dz >= 40 ? 0 : aim_dz + 2);
        if (aim_dz < 0) aim_dz = 0;
        if (aim_dz > 40) aim_dz = 40;
        eng_cfg_set_int("aim_deadzone", aim_dz);
        return;
    }
    if ((r == 4 && game->light_gun) || (r == 0 && !game->light_gun && game->kick_wheel)) { pad_rumble = !pad_rumble; eng_cfg_set_int("out_rumble", pad_rumble); return; }
    if (r == 0 && game->light_gun) { gun_flash_on = !gun_flash_on; ss22_gl_set_gun_flash(gun_flash_on); eng_cfg_set_int("gun_flash", gun_flash_on); return; }
    if (r == 1 && game->light_gun) {                               /* Gun border: off, 1..6 % (F8 too) */
        if (dir < 0) { for (int k = 0; k < 6; k++) eng_disp_cycle_gun_border(); } else eng_disp_cycle_gun_border();
        return;
    }
    r -= ngun();
    if (r == 0 && nflight()) { pitch_invert = !pitch_invert; eng_cfg_set_int("pitch_invert", pitch_invert); return; }
    r -= nflight();
    if (r == 0) {
        for (int a = 0; a < game->n; a++) if (bound[a] != game->actions[a].def) binding_set(a, game->actions[a].def);
        if (steer_level != STEER_DEFAULT) steer_set(STEER_DEFAULT);
        /* the pad / joystick buttons and axes too: there is no other way to clear one (and the pad press that opened a row used to get bound) */
        for (int a = 0; a < game->n; a++) if (joy_button[a] >= 0) {
            char key[64];
            joy_button[a] = -1; joy_button_guid[a][0] = 0;
            snprintf(key, sizeof key, "joy_button_%s", game->actions[a].key); eng_cfg_set(key, "");
            snprintf(key, sizeof key, "joy_button_%s_guid", game->actions[a].key); eng_cfg_set(key, "");
        }
        for (int k = 0; k < 3; k++) {
            raw_axis_bind *b = axis_bind(k);
            if (b->axis == (k == 0 ? 0 : -1) && !b->guid[0] && !b->invert && !b->direction) continue;
            *b = (raw_axis_bind){ k == 0 ? 0 : -1, false, 0, "" };
            eng_cfg_set(axis_cfg_name(k), ""); eng_cfg_set(guid_cfg_name(k), ""); eng_cfg_set(shape_cfg_name(k), "");
        }
        memset(&gas_cal, 0, sizeof gas_cal); memset(&brake_cal, 0, sizeof brake_cal);
        if (game->tank) for (int c = 0; c < game->ntank; c++) ts_change(c, +1);
        return;
    }
    r -= 2;
    rebinding = r;
    axis_capture_begin(action_axis(r));
    eng_ui_capture_input(capture_input, NULL);
}

static void pg_notes(void (*line)(const char *fmt, ...))
{
    line("Select an action, then press a key/button or move its control.");
    line("Esc cancels. Wheel left/right share one axis binding.");
    if (!centred(0)) line("Pedal direction is learned automatically and saved.");
    else line("Flight: pitch and throttle rest centred. Pad: left stick pitch / roll, right stick or RT / LT throttle.");
    if (game->wheel_motor) line("Force feedback: the cabinet's wheel motor, on the bound steering wheel.");
    if (game->kick_wheel) line("Force feedback: the cannon's kick in the handle, on the bound wheel (and pad rumble).");
    if (game->tank) line("Two sticks (the rows at the bottom): both forward / back drive, one against the other turns. Two joysticks of one model are told apart (#2).");
    if (game->trackball) line("Trackball: the mouse (a USB trackball is a mouse) is captured while playing. Keys: arrows / WASD. Pad: left stick (or D-pad; twin-stick: left Y runs, right X steers), RT rolls forward, LT back.");
    for (int i = 1; i < 3; i++) if (game->notes[i]) line("%s", game->notes[i]);
}

static const eng_ui_page controls_page = { "Controls", 520, 170, 22, pg_n, pg_val, NULL, pg_text, pg_change, pg_notes };
const eng_ui_page *ss22_input_page(void) { return &controls_page; }

/* ---- input lifecycle ----------------------------------------------------- */
static unsigned wheel = 0x200, pedal[2];

void ss22_input_init(const ss22_input_game *g)
{
    game = g;
    pedal[0] = g->pedal_rest[0]; pedal[1] = g->pedal_rest[1];
    if (centred(0)) pitch_invert = eng_cfg_int("pitch_invert", 0) != 0;
    if (g->trackball) {
        tb_sens = eng_cfg_int("tb_sens", 100);
        if (tb_sens < 25) tb_sens = 25;
        if (tb_sens > 400) tb_sens = 400;
        tb_direct = eng_cfg_int("tb_direct", 0) != 0;
        ss22_snd_trackball_direct(tb_direct);
        tb_steer = eng_cfg_int("tb_steer", 40);
        if (tb_steer < 10) tb_steer = 10;
        if (tb_steer > 100) tb_steer = 100;
        tb_smooth = eng_cfg_int("tb_smooth", 2);
        if (tb_smooth < 0 || tb_smooth > 3) tb_smooth = 2;
        const int old_x = eng_cfg_int("tb_invert_x", 0), old_y = eng_cfg_int("tb_invert_y", 0);    /* the old shared switches seed both devices */
        tb_pinv_x = eng_cfg_int("tb_pad_invert_x", old_x) != 0;
        tb_pinv_y = eng_cfg_int("tb_pad_invert_y", old_y) != 0;
        tb_minv_x = eng_cfg_int("tb_mouse_invert_x", old_x) != 0;
        tb_minv_y = eng_cfg_int("tb_mouse_invert_y", old_y) != 0;
        tb_swap = eng_cfg_int("tb_swap_stick", 0) != 0;
        tb_twin = eng_cfg_int("tb_twin_stick", 0) != 0;
        tb_dz = eng_cfg_int("tb_stick_deadzone", 12);
        if (tb_dz < 0 || tb_dz > 40) tb_dz = 12;
        tb_curve = eng_cfg_int("tb_stick_curve", 16);
        if (tb_curve < 10 || tb_curve > 30) tb_curve = 16;
    }
    bindings_load();
    raw_bindings_load();
    pad_rumble = eng_cfg_int("out_rumble", 1) != 0;              /* Pad rumble on recoil (SS22_RUMBLE=0 in ss22_out.c still forces it off) */
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER);
    if (g->wheel_motor || g->kick_wheel) {
        ffb_strength = eng_cfg_int("ffb_strength", 100);
        if (ffb_strength < 0) ffb_strength = 0;
        if (ffb_strength > 100) ffb_strength = 100;
        ffb_invert = eng_cfg_int("ffb_invert", 0) != 0;
        ffb_centre = eng_cfg_int("ffb_centering", 100);
        ffb_road = eng_cfg_int("ffb_road", 100);
        if (ffb_centre < 0) ffb_centre = 0;
        if (ffb_centre > 200) ffb_centre = 200;
        if (ffb_road < 0) ffb_road = 0;
        if (ffb_road > 200) ffb_road = 200;
        eng_ffb_set_restart(eng_cfg_int("ffb_restart", 1) != 0);
        eng_ffb_set_log(eng_cfg_int("ffb_log", 0) != 0);
        if (g->torque.addr && g->torque.parts > 0) {          /* tap the torque sum as the 68K writes it */
            g_ss22_wram_watch_off = g->torque.addr - 0xE00000u;
            g_ss22_wram_watch = torque_write;
        }
    }
    if (g->light_gun) {
        gun_flash_on = eng_cfg_int("gun_flash", 1) != 0;
        if (getenv("ENG_GUN_FLASH")) gun_flash_on = atoi(getenv("ENG_GUN_FLASH")) != 0;   /* tests: without touching the cfg */
        ss22_gl_set_gun_flash(gun_flash_on);
        aim_speed = eng_cfg_int("aim_speed", 100);
        if (aim_speed < 25) aim_speed = 25;
        if (aim_speed > 300) aim_speed = 300;
        aim_dz = eng_cfg_int("aim_deadzone", 12);
        if (aim_dz < 0) aim_dz = 0;
        if (aim_dz > 40) aim_dz = 40;
    }
    SDL_GameControllerAddMappingsFromFile("gamecontrollerdb.txt");
    pad_scan();
    raw_scan();
    if (g->tank) { fakesticks_init(); ts_init(g->tank, g->ntank, tank_save); ts_load_from(eng_cfg_get); }
}

static int tb_mx, tb_my;                                         /* trackball: mouse motion since the last frame (relative mode) */
void ss22_input_event(const SDL_Event *e)
{
    if (game && game->tank) ts_event(e);
    if (e->type == SDL_MOUSEMOTION && game && game->trackball && SDL_GetRelativeMouseMode()) { tb_mx += e->motion.xrel; tb_my += e->motion.yrel; }
    if (e->type == SDL_JOYDEVICEADDED || e->type == SDL_CONTROLLERDEVICEADDED) {
        pad_scan(); raw_scan();
    } else if (e->type == SDL_JOYDEVICEREMOVED || e->type == SDL_CONTROLLERDEVICEREMOVED) {
        pad_scan(); raw_scan();
        memset(&gas_cal, 0, sizeof gas_cal); memset(&brake_cal, 0, sizeof brake_cal);
    }

}

/* UI capture consumes the binding event before it can navigate the menu. */
static bool capture_input(const SDL_Event *e, void *u)
{
    (void)u;
    if (!e || (e->type == SDL_KEYDOWN && e->key.keysym.scancode == SDL_SCANCODE_ESCAPE)) {
        rebinding = axis_capture = -1;
        return true;
    }
    if (e->type == SDL_KEYDOWN && !e->key.repeat) {
        binding_set(rebinding, e->key.keysym.scancode);
        rebinding = axis_capture = -1;
        return true;
    }
    if (e->type == SDL_JOYBUTTONUP) { bool *h = cap_held_slot(e->jbutton.which, e->jbutton.button); if (h) *h = false; return false; }
    if (e->type == SDL_JOYBUTTONDOWN) {
        SDL_Joystick *js = button_device(e->jbutton.which);
        if (!js) return false;
        { bool *h = cap_held_slot(e->jbutton.which, e->jbutton.button); if (h && *h) return false; }   /* the press that opened the row */
        joy_button[rebinding] = e->jbutton.button;
        SDL_JoystickGetGUIDString(SDL_JoystickGetGUID(js), joy_button_guid[rebinding],
                                 sizeof joy_button_guid[rebinding]);
        char key[64];
        snprintf(key, sizeof key, "joy_button_%s", game->actions[rebinding].key);
        eng_cfg_set_int(key, joy_button[rebinding]);
        snprintf(key, sizeof key, "joy_button_%s_guid", game->actions[rebinding].key);
        eng_cfg_set(key, joy_button_guid[rebinding]);
        rebinding = axis_capture = -1;
        return true;
    }
    { static int lg = -1; if (lg < 0) lg = getenv("SS22_INLOG") != NULL;
      if (lg && e->type == SDL_JOYAXISMOTION && abs(e->jaxis.value) > 6000)
          fprintf(stderr, "[INPUT] capture: action %d kind %d, device %d axis %d = %d (raw slot %d, pad slot %d)\n", rebinding, axis_capture,
                  (int)e->jaxis.which, e->jaxis.axis, e->jaxis.value, raw_find(e->jaxis.which), pad_find(e->jaxis.which)); }
    if (axis_capture < 0 || e->type != SDL_JOYAXISMOTION) return false;
    int d = raw_find(e->jaxis.which);
    const int a = e->jaxis.axis;
    SDL_Joystick *cjs = NULL; char cguid[40] = "", cname[96] = "";
    int delta;
    if (d >= 0) {
        if (a < 0 || a >= MAX_CAP_AXES || !cap_valid[d][a]) return false;
        delta = (int)e->jaxis.value - cap_base[d][a];
        cjs = raws[d].js; snprintf(cguid, sizeof cguid, "%s", raws[d].guid); snprintf(cname, sizeof cname, "%s", raws[d].name);
    } else {                                             /* a standard gamepad's stick or trigger (GitHub #21) */
        const int p = pad_find(e->jaxis.which);
        if (p < 0 || a < 0 || a >= MAX_CAP_AXES || !cap_pvalid[p][a]) return false;
        delta = (int)e->jaxis.value - cap_pbase[p][a];
        cjs = SDL_GameControllerGetJoystick(pads[p].gc);
        SDL_JoystickGetGUIDString(SDL_JoystickGetGUID(cjs), cguid, sizeof cguid);
        snprintf(cname, sizeof cname, "%s", SDL_GameControllerName(pads[p].gc) ? SDL_GameControllerName(pads[p].gc) : "gamepad");
    }
    if (abs(delta) < 6000) return false;

    raw_axis_bind *b = axis_bind(axis_capture);
    b->axis = a;
    const int ak = game->actions[rebinding].axis;
    const bool two_way = axis_capture == 0 || centred(axis_capture - 1);
    b->invert = two_way &&
        (((ak == SS22_AX_WHEEL_LEFT || ak == SS22_AX_PEDAL1_NEG || ak == SS22_AX_PEDAL2_NEG) && delta > 0) ||
         ((ak == SS22_AX_WHEEL_RIGHT || (two_way && axis_capture && (ak == SS22_AX_PEDAL1 || ak == SS22_AX_PEDAL2))) && delta < 0));
    b->direction = two_way ? 0 : (delta > 0 ? +1 : -1);
    snprintf(b->guid, sizeof b->guid, "%s", cguid);
    b->shape_axes = SDL_JoystickNumAxes(cjs);
    b->shape_buttons = SDL_JoystickNumButtons(cjs);
    raw_bind_save(axis_capture);
    if (axis_capture == 1) memset(&gas_cal, 0, sizeof gas_cal);
    if (axis_capture == 2) memset(&brake_cal, 0, sizeof brake_cal);
    fprintf(stderr, "[INPUT] %s bound to %s axis %d%s\n",
            axis_capture == 0 ? "wheel" : axis_capture == 1 ? "gas" : "brake",
            cname, a, b->direction > 0 ? " (+)" : b->direction < 0 ? " (-)" : "");
    rebinding = axis_capture = -1;
    return true;
}

/* GitHub #21: a pad's DEFAULT buttons (ss22_action.pad, e.g. Y = View) stayed live after the player bound that very button to
 * something else, so one press did both (Shift Up AND View). A default yields when its physical button is bound explicitly -- and
 * an action the player bound a button to no longer answers to its defaults at all (ss22_input_update). */
static bool pad_button_rebound(SDL_GameController *c, SDL_GameControllerButton b)
{
    const SDL_GameControllerButtonBind bb = SDL_GameControllerGetBindForButton(c, b);
    if (bb.bindType != SDL_CONTROLLER_BINDTYPE_BUTTON) return false;
    char g[40]; SDL_JoystickGetGUIDString(SDL_JoystickGetGUID(SDL_GameControllerGetJoystick(c)), g, sizeof g);
    for (int a = 0; a < game->n; a++)
        if (joy_button[a] == bb.value.button && (!joy_button_guid[a][0] || !strcmp(joy_button_guid[a], g))) return true;
    return false;
}

/* GitHub #86: a pad trigger's default pedal (RT gas, LT brake) gives way like a default button does (#21) -- when the input under the
 * trigger is bound to something else (a NeGcon on an adapter reports its "4" button as the left trigger: bound to Shift Down, it still
 * braked), or when the pedal itself has been bound to another button or axis. kind: SS22_AX_PEDAL1 / SS22_AX_PEDAL2. */
static bool pad_trigger_rebound(SDL_GameController *c, SDL_GameControllerAxis ax, int kind)
{
    for (int a = 0; a < game->n; a++)
        if (game->actions[a].axis == kind && joy_button[a] >= 0) return true;      /* the pedal is on a button now */
    if (axis_bind(kind == SS22_AX_PEDAL1 ? 1 : 2)->axis >= 0) return true;          /* ... or on a raw axis */
    const SDL_GameControllerButtonBind bb = SDL_GameControllerGetBindForAxis(c, ax);
    char g[40]; SDL_JoystickGetGUIDString(SDL_JoystickGetGUID(SDL_GameControllerGetJoystick(c)), g, sizeof g);
    if (bb.bindType == SDL_CONTROLLER_BINDTYPE_BUTTON) {
        for (int a = 0; a < game->n; a++)
            if (joy_button[a] == bb.value.button && (!joy_button_guid[a][0] || !strcmp(joy_button_guid[a], g))) return true;
    } else if (bb.bindType == SDL_CONTROLLER_BINDTYPE_AXIS) {
        for (int k = 0; k < 3; k++) {
            const raw_axis_bind *b = axis_bind(k);
            if (b->axis == bb.value.axis && b->guid[0] && !strcmp(b->guid, g)) return true;
        }
    }
    return false;
}

static unsigned ramp(unsigned v, unsigned target, unsigned step)
{
    if (v < target) return v + step > target ? target : v + step;
    if (v > target) return v < target + step ? target : v - step;
    return v;
}

static bool raw_wheel_value(int *out)
{
    SDL_Joystick *js = bind_js(&joy_steer);
    if (!js || joy_steer.axis < 0 || joy_steer.axis >= SDL_JoystickNumAxes(js)) return false;
    if (game->tank && !joy_steer.guid[0] && ts_uses_joystick(js)) return false;   /* the unbound default wheel is no joystick that IS a tank stick */
    int v = SDL_JoystickGetAxis(js, joy_steer.axis);
    if (joy_steer.invert) v = -v;
    if (v > -WHEEL_DEADZONE && v < WHEEL_DEADZONE) v = 0;
    else {
        const int s = v < 0 ? -1 : 1;
        const int m = abs(v) - WHEEL_DEADZONE;
        v = s * (int)((long long)m * 32767 / (32767 - WHEEL_DEADZONE));
    }
    if (v < -32767) v = -32767;
    if (v >  32767) v =  32767;
    *out = v;
    return true;
}

/* a flight channel's raw axis, -32767..32767 around its centre (the wheel's dead band for sensor noise) */
static bool raw_centred_value(const raw_axis_bind *b, int *out)
{
    SDL_Joystick *js = bind_js(b);
    if (!js || b->axis < 0 || b->axis >= SDL_JoystickNumAxes(js)) return false;
    int v = SDL_JoystickGetAxis(js, b->axis);
    if (b->invert) v = -v;
    if (v > -WHEEL_DEADZONE && v < WHEEL_DEADZONE) v = 0;
    *out = v < -32767 ? -32767 : v > 32767 ? 32767 : v;
    return true;
}
/* t in -1..1 -> the channel's A-D value */
static unsigned centred_value(int i, double t)
{
    const int rest = (int)game->pedal_rest[i];
    return (unsigned)(rest + (int)lround(t * (t > 0 ? game->pedal_max[i] - rest : rest - (int)game->pedal_min[i])));
}

static bool raw_pedal_value(raw_axis_bind *b, pedal_cal *cal, int *out)
{
    SDL_Joystick *js = bind_js(b);
    if (!js || b->axis < 0 || b->axis >= SDL_JoystickNumAxes(js)) return false;
    int r = SDL_JoystickGetAxis(js, b->axis);
    if (b->invert) r = -r;

    if (!cal->rest_valid) {
        cal->rest = r;
        cal->rest_valid = true;
        cal->learned_direction = b->direction;
        if (!cal->learned_direction) {
            if (r > 12000) cal->learned_direction = -1;
            else if (r < -12000) cal->learned_direction = +1;
        }
    }
    if (!cal->learned_direction) {
        const int delta = r - cal->rest;
        if (delta > 4000) cal->learned_direction = +1;
        else if (delta < -4000) cal->learned_direction = -1;
        else { *out = 0; return true; }
    }

    const int dir = cal->learned_direction;
    const int delta = dir > 0 ? r - cal->rest : cal->rest - r;
    const int range = dir > 0 ? 32767 - cal->rest : cal->rest + 32768;
    double f = range > 0 ? (double)delta / range : 0.0;
    if (f < 0.02) f = 0.0;
    else f = (f - 0.02) / 0.98;
    if (f < 0.0) f = 0.0;
    if (f > 1.0) f = 1.0;
    *out = (int)(f * 32767.0 + 0.5);
    return true;
}

/* ---- the light gun: where it points, from the mouse, the right stick or the arrow keys ------------------------------------------ */
#include "ss22_board.h"
#include "ss22_host.h"
static float aim_x = 0.5f, aim_y = 0.5f;
static bool  aim_on;                                    /* the crosshair is on the picture */
static int   aim_src;                                   /* 0 none yet, 1 mouse, 2 stick / keys */
bool ss22_input_aim(float *nx, float *ny) { if (!game || !game->light_gun || !aim_on) return false; *nx = aim_x; *ny = aim_y; return true; }
static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static void aim_update(const uint8_t *k)
{
    static int last_mx = -1, last_my = -1;
    int mx, my; const uint32_t mb_now = SDL_GetMouseState(&mx, &my);
    float px, py; bool inside;
    const bool have = ss22_host_pointer(&px, &py, &inside);
    if (have && (mx != last_mx || my != last_my)) { aim_src = 1; last_mx = mx; last_my = my; }
    float dx = 0, dy = 0;                               /* the stick and the arrow keys move the crosshair (a full deflection crosses the picture in ~1 s) */
    for (int i = 0; i < MAX_DEV; i++) {
        SDL_GameController *c = pads[i].gc; if (!c) continue;
        /* EITHER stick aims (GitHub #28: the console ports aim with the left stick / D-pad, the trigger is on the right hand) */
        static const SDL_GameControllerAxis ax[2][2] = { { SDL_CONTROLLER_AXIS_RIGHTX, SDL_CONTROLLER_AXIS_RIGHTY },
                                                         { SDL_CONTROLLER_AXIS_LEFTX,  SDL_CONTROLLER_AXIS_LEFTY } };
        const int dz = aim_dz == 12 ? PAD_DEADZONE : (int)(aim_dz * 327.67f);   /* Pad aim deadzone (the default 12% is PAD_DEADZONE exactly) */
        for (int s = 0; s < 2; s++) {
            const int x = SDL_GameControllerGetAxis(c, ax[s][0]), y = SDL_GameControllerGetAxis(c, ax[s][1]);
            if (abs(x) > dz) dx += x / 32767.0f;
            if (abs(y) > dz) dy += y / 32767.0f;
        }
        if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_LEFT))  dx -= 1;     /* and the D-pad */
        if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) dx += 1;
        if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_UP))    dy -= 1;
        if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_DOWN))  dy += 1;
    }
    if (k[SDL_SCANCODE_LEFT])  dx -= 1; if (k[SDL_SCANCODE_RIGHT]) dx += 1;
    if (k[SDL_SCANCODE_UP])    dy -= 1; if (k[SDL_SCANCODE_DOWN])  dy += 1;
    if (dx > 1) dx = 1; if (dx < -1) dx = -1; if (dy > 1) dy = 1; if (dy < -1) dy = -1;   /* two sticks (or a stick and a key) do not aim twice as fast */
    if (dx != 0 || dy != 0) {
        if (aim_src == 1 && have) { aim_x = clamp01(px); aim_y = clamp01(py); }   /* start from where the mouse was */
        aim_src = 2; aim_on = true;
        aim_x = clamp01(aim_x + dx * 0.018f * aim_speed / 100.0f); aim_y = clamp01(aim_y + dy * 0.024f * aim_speed / 100.0f);
    } else if (aim_src == 1) {
        aim_on = have && inside;                        /* the pointer left the picture: the gun is off-screen (a reload shot) */
        if (have) { aim_x = clamp01(px); aim_y = clamp01(py); }
    } else if (aim_src == 0) aim_on = false;
    if ((mb_now & SDL_BUTTON_X1MASK) || k[SDL_SCANCODE_R]) aim_on = false;     /* an "aim off-screen" button / key (a reload without moving the gun) */
    g_ss22_gun_off = !aim_on;
    g_ss22_gun_x = (uint16_t)(68 + aim_x * 626);        /* the cabinet's port ranges (engine/ss22_board.h) */
    g_ss22_gun_y = (uint16_t)(43 + aim_y * 241);
    { static int dbg = -1, n; if (dbg < 0) dbg = getenv("SS22_AIMDBG") != NULL;       /* SS22_AIMDBG=1: the aim, once a second */
      if (dbg && ++n % 60 == 0) fprintf(stderr, "[AIM] src %d on %d  norm %.3f,%.3f  port %u,%u  buttons 0x%X\n", aim_src, aim_on, aim_x, aim_y, g_ss22_gun_x, g_ss22_gun_y, SDL_GetMouseState(NULL, NULL)); } 
}

/* ---- the trackball: the mouse (captured), the left stick and the arrow keys roll it ------------------------------------------------
 * Units are MAME's OPT.0 / OPT.1 port counts. The board reads the movement every 20 ms and saturates at 0x7F counts per look (engine/ss22_snd.c), so
 * a full stick or a held key is ~0x7F per 20 ms: 127 * 60 / 50 ~ 152 counts a frame. A mouse pixel is 2 counts at 100 % (a brisk roll of a desk
 * trackball, ~3000 px/s, is about full speed). The ball's Y port is REVERSED (MAME PORT_REVERSE): rolling it away from you -- the mouse moving up,
 * the stick pushed up, the Up key -- counts up. */
#define TB_FULL 152.0
static double tb_ramp(double v, double target, int frames)     /* a key-driven ball spins up and coasts down over `frames` frames */
{
    const double step = 1.0 / frames;
    if (v < target) { v += step; if (v > target) v = target; }
    else if (v > target) { v -= step; if (v < target) v = target; }
    return v;
}
static double tb_axis(int v)                                    /* a stick axis past the deadzone (Pad stick deadzone), -1..1 */
{
    const double dz = 32767.0 * tb_dz / 100.0;
    if (fabs((double)v) <= dz) return 0;
    const double t = (fabs((double)v) - dz) / (32767.0 - dz);
    return v < 0 ? -(t > 1 ? 1 : t) : (t > 1 ? 1 : t);
}
static void tb_update(const uint8_t *k)
{
    const bool focus = SDL_GetKeyboardFocus() != NULL;
    if (focus && !SDL_GetRelativeMouseMode()) { SDL_SetRelativeMouseMode(SDL_TRUE); tb_mx = tb_my = 0; }
    double mdx = 0, mdy = 0;                                    /* the mouse / USB trackball, inverted on its own switches below */
    if (SDL_GetRelativeMouseMode()) { mdx = tb_mx * 2.0 * tb_sens / 100.0; mdy = tb_my * 2.0 * tb_sens / 100.0; }
    tb_mx = tb_my = 0;
    if (tb_minv_x) mdx = -mdx;
    if (tb_minv_y) mdy = -mdy;
    /* keys / pad: FORWARD (+ = rolled away from you) and SIDEWAYS (+ = right), each -1..1. Digital inputs (keys, D-pad) ramp like a spinning ball
     * (Keys / pad smoothing), so a tap is a small correction; the stick is analog, its sideways axis on a curve for fine steering near the centre.
     * The sideways roll is scaled by Keys / pad steering: at full trackball speed a sideways press spun the ball as hard as running forward. */
    double kfwd = 0, kside = 0, afwd = 0, aside = 0;
    if (k[SDL_SCANCODE_UP] || k[SDL_SCANCODE_W])    kfwd += 1;
    if (k[SDL_SCANCODE_DOWN] || k[SDL_SCANCODE_S])  kfwd -= 1;
    if (k[SDL_SCANCODE_LEFT] || k[SDL_SCANCODE_A])  kside -= 1;
    if (k[SDL_SCANCODE_RIGHT] || k[SDL_SCANCODE_D]) kside += 1;
    for (int i = 0; i < MAX_DEV; i++) {
        SDL_GameController *c = pads[i].gc; if (!c) continue;
        if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_UP))    kfwd += 1;
        if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_DOWN))  kfwd -= 1;
        if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_LEFT))  kside -= 1;
        if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) kside += 1;
        double sx, sy;                                          /* sx: the steering axis, sy: the run axis (stick up = negative) */
        if (tb_twin) {                                          /* Pad stick layout: twin -- left Y runs, right X steers; Swap sticks trades them */
            sy = tb_axis(SDL_GameControllerGetAxis(c, tb_swap ? SDL_CONTROLLER_AXIS_RIGHTY : SDL_CONTROLLER_AXIS_LEFTY));
            sx = tb_axis(SDL_GameControllerGetAxis(c, tb_swap ? SDL_CONTROLLER_AXIS_LEFTX : SDL_CONTROLLER_AXIS_RIGHTX));
        } else {
            sx = tb_axis(SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTX));
            sy = tb_axis(SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTY));
            if (tb_swap) { const double t = sx; sx = sy; sy = t; }    /* Swap stick axes */
        }
        aside += (sx < 0 ? -1 : 1) * pow(fabs(sx), tb_curve / 10.0);  /* Pad steering curve */
        afwd  -= sy;
        const int rt = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_TRIGGERRIGHT), lt = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_TRIGGERLEFT);
        if (rt > PAD_DEADZONE) afwd += (rt - PAD_DEADZONE) / (32767.0 - PAD_DEADZONE);
        if (lt > PAD_DEADZONE) afwd -= (lt - PAD_DEADZONE) / (32767.0 - PAD_DEADZONE);
    }
    kfwd = kfwd > 1 ? 1 : kfwd < -1 ? -1 : kfwd;
    kside = kside > 1 ? 1 : kside < -1 ? -1 : kside;
    static double vfwd, vside;                                   /* the key-driven ball */
    const int fr = tb_smooth_levels[tb_smooth].frames;
    vfwd = tb_ramp(vfwd, kfwd, fr);
    vside = tb_ramp(vside, kside, fr);
    double fwd = vfwd + afwd, side = vside + aside;
    fwd = fwd > 1 ? 1 : fwd < -1 ? -1 : fwd;
    side = side > 1 ? 1 : side < -1 ? -1 : side;
    double dx = TB_FULL * side * tb_steer / 100.0, dy = -TB_FULL * fwd;
    if (tb_pinv_x) dx = -dx;                                    /* Pad / keys: invert left / right, forward / back */
    if (tb_pinv_y) dy = -dy;
    dx += mdx; dy += mdy;
    static double fx, fy;                                       /* fractions carried to the next frame */
    fx += dx; fy += dy;
    const int ix = (int)fx, iy = (int)fy;
    fx -= ix; fy -= iy;
    if (ix || iy) ss22_snd_trackball(ix, -iy);
    { static int dbg = -1, n; if (dbg < 0) dbg = getenv("SS22_TBDBG") != NULL;       /* SS22_TBDBG=1: the trackball once a second */
      if (dbg && ++n % 60 == 0) fprintf(stderr, "[TB] frame dx %d dy %d (relative mouse %d)  pad/keys fwd %+.2f side %+.2f  inv pad %d%d mouse %d%d swap %d twin %d dz %d curve %d\n", ix, -iy, SDL_GetRelativeMouseMode(), fwd, side, tb_pinv_x, tb_pinv_y, tb_minv_x, tb_minv_y, tb_swap, tb_twin, tb_dz, tb_curve); }
}

static uint16_t swallow;                 /* buttons held since the menu closed: masked until released */
static bool swallow_arm;

void ss22_input_update(void)
{
    const uint8_t *k = SDL_GetKeyboardState(NULL);
    uint16_t p = 0;
    int left = 0, right = 0, pk[2] = { 0, 0 }, nk[2] = { 0, 0 };
    const uint32_t mb = game->light_gun || (game->trackball && SDL_GetRelativeMouseMode()) ? SDL_GetMouseState(NULL, NULL) : 0;   /* a trackball's buttons: only while the mouse is the game's */
    if (game->light_gun) aim_update(k);
    if (game->trackball) tb_update(k);

    for (int a = 0; a < game->n; a++) {
        const ss22_action *ac = &game->actions[a];
        const bool held = key_held(k, a) || raw_button_held(a) || (ac->mouse && (mb & ac->mouse));
        if (ac->bit && ac->bit == game->test_bit) {
            if (held && !test_prev[a]) { test_latch = !test_latch; fprintf(stderr, "[INPUT] test switch %s\n", test_latch ? "ON" : "OFF"); }
            test_prev[a] = held;
        } else if (ac->bit && held) p |= ac->bit;
        if (held) switch (ac->axis) {
            case SS22_AX_WHEEL_LEFT: left = 1; break;
            case SS22_AX_WHEEL_RIGHT: right = 1; break;
            case SS22_AX_PEDAL1: pk[0] = 1; break;
            case SS22_AX_PEDAL2: pk[1] = 1; break;
            case SS22_AX_PEDAL1_NEG: nk[0] = 1; break;
            case SS22_AX_PEDAL2_NEG: nk[1] = 1; break;
            default: break;
        }
    }

    const int dir = right - left;
    const unsigned centre = (unsigned)((game->wheel_min + game->wheel_max) / 2);
    const unsigned wt = (unsigned)((int)centre + dir * game->wheel_key_span);
    static bool cstick_drove[2];
    double cstick[2] = { 0, 0 };                        /* the pads' pull on the centred channels, -1 (min) .. +1 (max) */
    for (int i = 0; i < 2; i++)
        if (!centred(i)) pedal[i] = ramp(pedal[i], pk[i] ? (unsigned)game->pedal_max[i] : 0, (unsigned)game->pedal_step);

    /* Standard gamepads: a stick out of its deadzone steers, and wins over the keys. */
    bool stick = false;
    unsigned stick_wheel = centre;
    for (int i = 0; i < MAX_DEV; i++) {
        SDL_GameController *c = pads[i].gc;
        if (!c) continue;
        const int lx = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTX);
        if (lx > PAD_DEADZONE || lx < -PAD_DEADZONE) {
            const double t = pow(((lx < 0 ? -lx : lx) - PAD_DEADZONE) / (32767.0 - PAD_DEADZONE), steer_levels[steer_level].curve);
            stick_wheel = (unsigned)((int)centre + (lx < 0 ? -1 : 1) * (int)(t * game->wheel_key_span));
            stick = true;
        }
        const int rt = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
        const int lt = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_TRIGGERLEFT);
        for (int j = 0; j < 2; j++) {                    /* flight: left stick Y = pitch, right stick Y (and RT / LT) = throttle */
            if (!centred(j)) continue;
            const int y = SDL_GameControllerGetAxis(c, j ? SDL_CONTROLLER_AXIS_RIGHTY : SDL_CONTROLLER_AXIS_LEFTY);
            const int up = game->pedal_stick_up[j] > 0 ? 1 : -1;
            double t = 0;
            if (y > PAD_DEADZONE || y < -PAD_DEADZONE)
                t = (y < 0 ? up : -up) * pow(((y < 0 ? -y : y) - PAD_DEADZONE) / (32767.0 - PAD_DEADZONE), steer_levels[steer_level].curve);
            if (j == 1) {
                if (rt > 2000 && !pad_trigger_rebound(c, SDL_CONTROLLER_AXIS_TRIGGERRIGHT, SS22_AX_PEDAL2)) t += up * (rt / 32767.0);
                if (lt > 2000 && !pad_trigger_rebound(c, SDL_CONTROLLER_AXIS_TRIGGERLEFT, SS22_AX_PEDAL2)) t -= up * (lt / 32767.0);
            }
            if (j == 0 && pitch_invert) t = -t;
            if (t != 0) cstick[j] = t > 1 ? 1 : t < -1 ? -1 : t;
        }
        if (!centred(0) && rt > 2000 && !pad_trigger_rebound(c, SDL_CONTROLLER_AXIS_TRIGGERRIGHT, SS22_AX_PEDAL1)) {
            const unsigned v = (unsigned)((double)rt * game->pedal_max[0] / 32767);
            if (v > pedal[0]) pedal[0] = v;
        }
        if (!centred(1) && !centred(0) && lt > 2000 && !pad_trigger_rebound(c, SDL_CONTROLLER_AXIS_TRIGGERLEFT, SS22_AX_PEDAL2)) {
            const unsigned v = (unsigned)((double)lt * game->pedal_max[1] / 32767);
            if (v > pedal[1]) pedal[1] = v;
        }
        for (int a = 0; a < game->n; a++) {
            const ss22_action *ac = &game->actions[a];
            if (!ac->bit || !ac->pad || ac->bit == game->test_bit) continue;
            if (joy_button[a] >= 0) continue;            /* GitHub #21: a button the player bound REPLACES the action's default pad buttons */
            for (int b = 0; b < SDL_CONTROLLER_BUTTON_MAX; b++)
                if ((ac->pad >> b & 1u) && SDL_GameControllerGetButton(c, (SDL_GameControllerButton)b) && !pad_button_rebound(c, (SDL_GameControllerButton)b)) {
                    p |= ac->bit; break;
                }
        }
    }

    { static bool stick_drove;
      if (stick) { stick_drove = true; wheel = ramp(wheel, stick_wheel, STICK_RATE); }
      else if (stick_drove && dir == 0) {                /* let go: back to centre at the stick's pace, not the keys' (PORT_KEYDELTA counts a */
          wheel = ramp(wheel, centre, STICK_RATE);       /* frame, ~0.35 s: the car kept steering after the stick was released) */
          if (wheel == centre) stick_drove = false;
      } else { stick_drove = false; wheel = ramp(wheel, wt, (unsigned)game->wheel_step); } }

    /* A raw wheel is absolute while it is moving; when centred, keyboard/pad remain usable. */
    { static bool raw_drove;
      int rw;
      if (raw_wheel_value(&rw)) {
          if (rw != 0) {
              const int negspan = (int)centre - game->wheel_min;
              const int posspan = game->wheel_max - (int)centre;
              int w = (int)centre + (rw < 0 ? (int)((long long)rw * negspan / 32767)
                                            : (int)((long long)rw * posspan / 32767));
              if (w < game->wheel_min) w = game->wheel_min;
              if (w > game->wheel_max) w = game->wheel_max;
              wheel = (unsigned)w;
              raw_drove = true;
          } else if (raw_drove) {
              wheel = centre;
              raw_drove = false;
          }
      } else raw_drove = false;
    }

    /* the centred channels: a pad stick wins over the keys, which ramp at PORT_KEYDELTA and spring back; a bound raw axis is absolute */
    for (int i = 0; i < 2; i++) {
        if (!centred(i)) continue;
        int kdir = pk[i] - nk[i];
        if (i == 0 && pitch_invert) kdir = -kdir;
        if (cstick[i] != 0) { cstick_drove[i] = true; pedal[i] = ramp(pedal[i], centred_value(i, cstick[i]), STICK_RATE); }
        else if (cstick_drove[i] && !kdir) {
            pedal[i] = ramp(pedal[i], game->pedal_rest[i], STICK_RATE);
            if (pedal[i] == game->pedal_rest[i]) cstick_drove[i] = false;
        } else {
            cstick_drove[i] = false;
            pedal[i] = ramp(pedal[i], centred_value(i, kdir), (unsigned)game->pedal_step);
        }
        static bool craw_drove[2];
        int rv;
        if (raw_centred_value(axis_bind(i + 1), &rv)) {
            if (i == 0 && pitch_invert) rv = -rv;
            if (rv) { pedal[i] = centred_value(i, rv / 32767.0); craw_drove[i] = true; }
            else if (craw_drove[i]) { pedal[i] = game->pedal_rest[i]; craw_drove[i] = false; }
        } else craw_drove[i] = false;
    }

    int rp;
    if (!centred(0) && raw_pedal_value(&joy_gas, &gas_cal, &rp)) {
        const unsigned v = (unsigned)((long long)rp * game->pedal_max[0] / 32767);
        if (v > pedal[0]) pedal[0] = v;
    }
    if (!centred(1) && raw_pedal_value(&joy_brake, &brake_cal, &rp)) {
        const unsigned v = (unsigned)((long long)rp * game->pedal_max[1] / 32767);
        if (v > pedal[1]) pedal[1] = v;
    }

    /* THE TWO STICKS (a tank game): each a track's lever. An axis sets its lever, a key / button / hat ramps it 1/8 a frame and it
     * springs back. While either lever is off centre they drive: the mean is the forward / backward pedal, half the difference the
     * wheel (left forward, right back = full right) -- the wheel and pedals above stay usable when the sticks are let go. */
    if (game->tank) {
        fakesticks_frame();
        for (int i = 0; i < 2; i++) {
            bool dig;
            const double v = ts_lever(i ? SS22_TANK_R_BACK : SS22_TANK_L_BACK, i ? SS22_TANK_R_FWD : SS22_TANK_L_FWD, &dig);
            if (dig) tank_keyed[i] = true;
            if (tank_keyed[i]) {
                const double t = dig ? v : 0;
                tank_lev[i] = tank_lev[i] < t ? (tank_lev[i] + 0.125 > t ? t : tank_lev[i] + 0.125) : (tank_lev[i] - 0.125 < t ? t : tank_lev[i] - 0.125);
                if (!dig && tank_lev[i] == 0) tank_keyed[i] = false;
            } else tank_lev[i] = v;
        }
        static bool tank_drove;
        if (tank_drove && tank_lev[0] == 0 && tank_lev[1] == 0 && dir == 0 && !stick) wheel = centre;   /* let go: the tank stops turning now */
        tank_drove = tank_lev[0] != 0 || tank_lev[1] != 0;
        if (tank_drove) {
            const double fwd = (tank_lev[0] + tank_lev[1]) / 2, turn = (tank_lev[0] - tank_lev[1]) / 2;
            const int c = (game->wheel_min + game->wheel_max) / 2;
            wheel = (unsigned)(c + (int)lround(turn * (turn > 0 ? game->wheel_max - c : c - game->wheel_min)));
            const unsigned f = (unsigned)lround(fwd * game->pedal_max[0]), b = (unsigned)lround(-fwd * game->pedal_max[1]);
            pedal[0] = fwd > 0 ? f : 0; pedal[1] = fwd < 0 ? b : 0;      /* the sticks say how far: no pedal key's ramp lingering */
        }
        for (int c = SS22_TANK_LEVERS; c < game->ntank; c++) if (game->tank_bits[c] && ts_held(c)) p |= game->tank_bits[c];
    }

    if ((int)wheel < game->wheel_min) wheel = (unsigned)game->wheel_min;
    if ((int)wheel > game->wheel_max) wheel = (unsigned)game->wheel_max;
    for (int i = 0; i < 2; i++) {
        if ((int)pedal[i] > game->pedal_max[i]) pedal[i] = (unsigned)game->pedal_max[i];
        if (centred(i) && pedal[i] < game->pedal_min[i]) pedal[i] = game->pedal_min[i];
    }
    /* The press that closed the menu (a click on Service / Test mode, pad A or B) must not reach the game as a shot or a pedal: after the
     * menu, every button still held is masked until it is released. */
    if (swallow_arm) { swallow = p; swallow_arm = false; }
    swallow &= p; p &= (uint16_t)~swallow;
    if (game->test_bit && test_latch) p |= game->test_bit;
    if (game->service_bit && service_frames > 0) { p |= game->service_bit; service_frames--; }
    { static int lg = -1; static uint16_t lp = 0xFFFF; static unsigned lw = ~0u, l0 = ~0u, l1 = ~0u;   /* SS22_INLOG=1: every change */
      if (lg < 0) lg = getenv("SS22_INLOG") != NULL;
      if (lg && (p != lp || wheel != lw || pedal[0] != l0 || pedal[1] != l1)) {
          fprintf(stderr, "[INPUT] buttons %04X wheel %03X pedal %03X %03X\n", p, wheel, pedal[0], pedal[1]);
          lp = p; lw = wheel; l0 = pedal[0]; l1 = pedal[1];
      } }
    game->send(p, wheel, pedal[0], pedal[1]);
}

void ss22_input_neutral(void)
{
    if (game && game->trackball && SDL_GetRelativeMouseMode()) SDL_SetRelativeMouseMode(SDL_FALSE);   /* the menu / the pause: the pointer is the player's again */
    swallow_arm = true;                                      /* the buttons held when the menu closes are ignored until released */
    const unsigned centre = (unsigned)((game->wheel_min + game->wheel_max) / 2);
    wheel = centre; pedal[0] = game->pedal_rest[0]; pedal[1] = game->pedal_rest[1];
    tank_lev[0] = tank_lev[1] = 0; tank_keyed[0] = tank_keyed[1] = false;
    force = 0; ffb_apply();                                  /* the next byte from the game restores the force */
    if (kick_left > 0) {                                     /* a kick cut short: the frames that would end it do not run while paused or in the menu */
        kick_left = 0;
        if (ffb_device()) eng_ffb_force_f(0.0, ffb_strength, joy_steer.invert != ffb_invert);
    }
    game->send(game->test_bit && test_latch ? game->test_bit : 0, wheel, pedal[0], pedal[1]);
}
