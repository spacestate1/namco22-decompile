/*
 * ss22_dsp.c -- a Super System 22 game's master DSP, the way MAME's namcos22.cpp wires it (Super System 22).
 *
 *  syscon 0x1C (syscon_dspcontrol): 0 holds the master and slave in reset, 1 runs both with the
 *    DSP interrupts on, 0xFF runs the master alone (the 68K's code-upload mode). Leaving reset
 *    restarts the C71 at its BIOS reset vector; the program the BIOS was given survives in extram.
 *  The upload is the DSP BIOS's own protocol through polygon RAM (FUN_0012ED28 on the 68K side:
 *    count at 0xC00C00, words from 0xC00C04, 0xC00030 = 0 when the BIOS has taken a block), so the
 *    BIOS runs from its reset vector and the game program arrives through it -- nothing here loads
 *    the game's DSP program.
 *  INT0 at every vblank and RINT/XINT from a 100 Hz serial pulse, both only while the DSP
 *    interrupts are on (HOLD_LINE: pending until taken).
 *  Point RAM at 0xF80000. The slave DSP's program passes through the master's port 7 (the master
 *    relays what the 68K uploads as blocks 2 and 3); it is kept in slave_ram for the slave's own
 *    translation (T4b) and the slave is not run: its job, walking the master's display list, is
 *    the engine's (engine/slave_list.c).
 *
 * The master PROGRAM is gen/<game>_c25.c, translated from the ROM files at build time by the shared
 * tools/gen/c25_translate.py; the interpreter exists only in the dev builds (SS22_ORACLE):
 *   C25=oracle    the interpreter runs the program (also what records coverage: C71_COV=file)
 *   C25=lockstep  the translation runs, a shadow master on the interpreter runs beside it on
 *                    the same inputs, and after every slice their state must be EQUAL
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ss22_game.h"
#include "c25.h"
#ifdef SS22_ORACLE
#include "c25_oracle.h"
#endif

int32_t  *g_ss22_pointrom;
uint32_t  g_ss22_pointrom_words;
bool      g_ss22_in_vblank;

#define NM 2
static c71_t *m[NM];              /* m[0] the game's master; m[1] the lockstep shadow (oracle builds) */
static int    nm;
#ifdef SS22_ORACLE
static uint32_t shadow_poly[SS22_POLY_WORDS];
static long     slices, bad_slices;
static bool     lockstep;
#else
#define lockstep 0
#endif
static uint8_t  ctrl;             /* last syscon 0x1C value */
static bool     running, irq_on, faulted;
static uint16_t slave_ram[0x2000];
static int      upload_state, upload_idx;
static long     slave_words;                 /* words the master has relayed to the slave's RAM */
static bool     slave_on;

static void port3_r(void) { upload_state = 0; }
static void slave_w(uint16_t v)          /* upload_code_to_slave_dsp_w */
{
    switch (upload_state) {
    case 0:
        if (v == 0) slave_on = false;
        else if (v == 1) upload_state = 1;
        else if (v == 3 || v == 0x10) slave_on = true;
        break;
    case 1: upload_idx = v; upload_state = 2; break;
    case 2: slave_ram[upload_idx & 0x1FFF] = v; upload_idx++; slave_words++; break;
    }
}

static bool load_pointrom(const char *dir)
{
    const ss22_dsp_cfg *c = &g_ss22_game->dsp;
    const uint32_t chip = 0x80000, n = (uint32_t)c->chips * chip;   /* the region is three planes of `chips` chips, in order */
    uint8_t *b = malloc(3 * (size_t)n);
    g_ss22_pointrom = malloc(n * sizeof *g_ss22_pointrom);
    if (!b || !g_ss22_pointrom) return false;
    for (int p = 0; p < 3; p++)
        for (int k = 0; k < c->chips; k++) {
            char path[1024];
            snprintf(path, sizeof path, "%s/%s", dir, c->pointrom[p][k]);
            FILE *f = fopen(path, "rb");
            if (!f || fread(b + (size_t)p * n + (size_t)k * chip, 1, chip, f) != chip) {
                fprintf(stderr, "[DSP] cannot read %s\n", path);
                if (f) fclose(f);
                free(b); return false;
            }
            fclose(f);
        }
    for (uint32_t i = 0; i < n; i++) {
        uint32_t v = (uint32_t)b[2 * (size_t)n + i] << 16 | (uint32_t)b[n + i] << 8 | b[i];
        g_ss22_pointrom[i] = (int32_t)(v << 8) >> 8;         /* signed24 */
    }
    g_ss22_pointrom_words = n;
    free(b);
    return true;
}

static void setup(c71_t *d, uint32_t *poly)
{
    d->poly = poly;
    d->ptrom = (const uint32_t *)(const void *)g_ss22_pointrom;
    d->ptrom_words = g_ss22_pointrom_words;
    d->ptram_base = C71_PTRAM_SS22;
    d->ss22 = 1;                          /* a port-2 read runs the PDP command block (Super 22) */
    d->idle_halts = 1;                    /* TI IDLE: INTM 0, halt until an interrupt */
    d->port3_bioz = 1;
    d->xlat = g_ss22_game->dsp.xlat;
    d->spin_pc = g_ss22_game->dsp.spin_pc; d->spin_op = g_ss22_game->dsp.spin_op;
    d->slave_w = slave_w; d->port3_r = port3_r;    /* render_w: not used on Super 22 */
    d->pdp_begin = ss22_video_pdp_begin;    /* MAME's render_frame_active: which screen updates draw the list (engine/frame_rule.h) */
    d->render_reset = ss22_video_render_refresh;
}

bool ss22_dsp_init(const char *dir)
{
    g_ss22_dsp_control = ss22_dsp_control;             /* syscon 0x1C reaches this master (engine/ss22_board.c) */
    if (!load_pointrom(dir)) return false;
    m[0] = calloc(1, sizeof *m[0]);
    if (!m[0]) return false;
    c71_load_builtin_bios(m[0]);                       /* the DSP's BIOS is built in (engine/c25/c71_bios.c): no c71.bin to find */
    setup(m[0], g_ss22.poly);
    nm = 1;
#ifdef SS22_ORACLE
    char ev[64]; snprintf(ev, sizeof ev, "%s_C25", g_ss22_game->tag);
    const char *e = getenv(ev);
    if (e && !strcmp(e, "oracle")) { c25_oracle_use(m[0]); fprintf(stderr, "[DSP] master program: the interpreter ORACLE\n"); }
    else if (e && !strcmp(e, "lockstep")) {
        m[1] = malloc(sizeof *m[1]);
        *m[1] = *m[0];
        m[1]->poly = shadow_poly;
        c25_oracle_use(m[1]);                      /* the hooks are global: coverage/trace see both */
        nm = 2; lockstep = true;
        fprintf(stderr, "[DSP] lockstep: the translation against the interpreter oracle\n");
    }
#endif
    return true;
}

static void start(void)
{
    for (int i = 0; i < nm; i++) {
        c71_reset(m[i]);
        m[i]->ptram_base = C71_PTRAM_SS22;
        m[i]->pc = 0x0000;                 /* the BIOS reset vector */
    }
    faulted = false;
}

extern unsigned rr_frame;
void ss22_dsp_control(uint8_t v)
{
    { static int lg = -1; if (lg < 0) lg = getenv("SS22_DSPLOG") != NULL; if (lg) fprintf(stderr, "[DSP] control write %02X (was %02X, running %d) frame %u\n", v, ctrl, running, rr_frame); }
    if (!m[0] || v == ctrl) return;        /* MAME: no-op when unchanged */
    ctrl = v;
    if (v == 0) { running = false; irq_on = false; slave_on = false; }
    else if (v == 1) { if (!running) start(); running = true; irq_on = true; slave_on = true; }
    else if (v == 0xFF) { if (!running) start(); running = true; irq_on = false; }
}

#ifdef SS22_ORACLE
static const char *compare(const c71_t *a, const c71_t *b)
{
#define F(x) if (a->x != b->x) return #x
    F(pc); F(pfc); F(t); F(acc); F(p); F(arp); F(arb); F(dp); F(pm); F(sxm); F(ovm); F(intm);
    F(c); F(tc); F(cnf); F(imr); F(prd); F(tim); F(tint_pend); F(sp); F(rpt); F(bank); F(latch);
    F(pt_addr); F(pt_data); F(bioz); F(idle); F(ifr); F(steps); F(n_written); F(pdp_base); F(pdp_begins);
#undef F
    if (memcmp(a->ar, b->ar, sizeof a->ar)) return "ar";
    if (memcmp(a->stack, b->stack, sizeof a->stack)) return "stack";
    if (memcmp(a->mstk, b->mstk, sizeof a->mstk)) return "mstk";
    if (memcmp(a->ram, b->ram, sizeof a->ram)) return "data RAM";
    if (memcmp(a->prog, b->prog, sizeof a->prog)) return "program RAM";
    if (memcmp(a->ptram, b->ptram, sizeof a->ptram)) return "point RAM";
    if (memcmp(a->poly, b->poly, sizeof shadow_poly)) return "polygon RAM";
    return NULL;
}
#endif

#ifdef SS22_ORACLE
static unsigned last_pc;
#endif
static const char *compare_regs(const c71_t *a, const c71_t *b)
{
#define F(x) if (a->x != b->x) return #x
    F(pc); F(t); F(acc); F(p); F(arp); F(arb); F(dp); F(c); F(tc); F(ovm); F(intm); F(tim); F(sp); F(rpt); F(idle); F(ifr);
#undef F
    if (memcmp(a->ar, b->ar, sizeof a->ar)) return "ar";
    return NULL;
}
void ss22_dsp_run(long steps)
{
    if (!m[0] || !running || faulted) return;
#ifdef SS22_ORACLE
    if (lockstep) memcpy(shadow_poly, m[0]->poly, sizeof shadow_poly);   /* the 68K's writes since last slice */
#endif
    int single_step = 0;
#ifdef SS22_ORACLE
    { static int on = -1; if (on < 0) on = getenv("SS22_DSPBP") != NULL; single_step = on; }      /* the DSP breakpoint below needs every step */
#endif
    if (nm == 1 && !single_step) {        /* the shipped game: same result as `steps` calls of c71_step, a halted DSP fast-forwarded */
        if (!c71_run(m[0], steps)) {
            fprintf(stderr, "[DSP] master stopped at %04X: %s\n", m[0]->cur_pc, m[0]->error);
            fprintf(stderr, "[DSP] program memory 0x4000:");            /* which uploaded program: search the 68K ROM for these words */
            for (int k = 0; k < 16; k++) fprintf(stderr, " %04X", m[0]->prog[0x4000 + k]);
            fprintf(stderr, "\n[DSP] around the stop:");
            for (int k = -4; k < 8; k++) fprintf(stderr, " %04X", m[0]->prog[(m[0]->cur_pc + k) & 0xFFFF]);
            fprintf(stderr, "\n");
            faulted = true; return;
        }
        return;
    }
    for (long s = 0; s < steps; s++) {
#ifdef SS22_ORACLE
        static int fine = -1; if (fine < 0) fine = getenv("C25_LS_FINE") != NULL;
        if (lockstep && fine && s > 0) {          /* C25_LS_FINE=1: compare the registers after EVERY step and name the first instruction that differs (RAM is compared per slice) */
            const char *d = compare_regs(m[0], m[1]);
            if (d) { static int n; if (++n <= 5) fprintf(stderr, "[C25-LOCKSTEP] step %ld of slice %ld: %s differs after the instruction at %04X (translation pc %04X, oracle pc %04X)\n   cur_pc T %04X O %04X  prog[last] T %04X O %04X [last+1] T %04X O %04X ar0 %04X/%04X\n   T: sp %d intm %d ifr %X imr %X tim %04X rpt %d idle %d acc %08X | O: sp %d intm %d ifr %X imr %X tim %04X rpt %d idle %d acc %08X\n", s, slices + 1, d, last_pc, m[0]->pc, m[1]->pc,
                        m[0]->cur_pc, m[1]->cur_pc, m[0]->prog[last_pc], m[1]->prog[last_pc], m[0]->prog[0x19], m[1]->prog[0x19], m[0]->ar[0], m[1]->ar[0],
                        m[0]->sp, m[0]->intm, m[0]->ifr, m[0]->imr, m[0]->tim, m[0]->rpt, m[0]->idle, (unsigned)m[0]->acc, m[1]->sp, m[1]->intm, m[1]->ifr, m[1]->imr, m[1]->tim, m[1]->rpt, m[1]->idle, (unsigned)m[1]->acc);
                     uint32_t *keep = m[1]->poly; bool (*x)(c71_t *, int) = m[1]->xlat; *m[1] = *m[0]; m[1]->poly = keep; m[1]->xlat = x; }
        }
        last_pc = m[0]->pc;
        {   /* SS22_DSPBP=<hex pc>[:<times>]: when the master is about to run that address, say so -- frame, the first polygon words, the
             * address and polygon word each of the last instructions before it ran at */
            static long bp = -2, left; static uint16_t ring[1024]; static unsigned ri;
            if (bp == -2) { const char *e = getenv("SS22_DSPBP"); bp = e ? strtol(e, NULL, 16) : -1; const char *c = e ? strchr(e, ':') : NULL; left = c ? atol(c + 1) : 3; }
            if (bp >= 0 && !m[0]->idle) {
                if (m[0]->pc == (uint16_t)bp && left > 0) {
                    left--;
                    fprintf(stderr, "[DSPBP] frame %u pc %04lX poly 0..7:", rr_frame, bp);
                    for (int k = 0; k < 8; k++) fprintf(stderr, " %06X", (unsigned)m[0]->poly[k] & 0xFFFFFF);
                    fprintf(stderr, " | page4 213..21B:");
                    for (int k = 0x213; k <= 0x21B; k++) fprintf(stderr, " %04X", m[0]->ram[k]);
                    fprintf(stderr, " | last pcs (oldest first):");
                    for (int k = 0; k < 1024; k++) fprintf(stderr, " %04X", ring[(ri + k) & 1023]);
                    fprintf(stderr, "\n");
                }
                if (ring[(ri - 1) & 1023] != m[0]->pc && !(m[0]->rpt)) ring[ri++ & 1023] = m[0]->pc;
            }
        }
#endif
        for (int i = 0; i < nm; i++)
            if (!c71_step(m[i])) {
                fprintf(stderr, "[DSP] master%s stopped at %04X: %s\n", i ? " (oracle shadow)" : "", m[i]->cur_pc, m[i]->error);
                if (i == 0) { fprintf(stderr, "[DSP] stack (sp %d, top first):", m[i]->sp); for (int k = m[i]->sp - 1; k >= 0 && k >= m[i]->sp - 24; k--) fprintf(stderr, " %04X", m[i]->stack[k]); fprintf(stderr, "\n"); }
                faulted = true; return;
            }
    }
#ifdef SS22_ORACLE
    if (lockstep) {
        slices++;
        const char *diff = compare(m[0], m[1]);
        static long inj = -2;                  /* C25_LS_INJECT=<slice>: negative control */
        if (inj == -2) { const char *e = getenv("C25_LS_INJECT"); inj = e ? atol(e) : -1; }
        if (inj == slices) m[0]->ram[0x300] ^= 1, diff = compare(m[0], m[1]);
        if (diff) {
            if (++bad_slices <= 5)
                fprintf(stderr, "[C25-LOCKSTEP] slice %ld: translation != oracle (%s); pc %04X vs %04X\n", slices, diff, m[0]->pc, m[1]->pc);
            uint32_t *keep = m[1]->poly; bool (*x)(c71_t *, int) = m[1]->xlat;     /* resync: report a fault once */
            *m[1] = *m[0]; m[1]->poly = keep; m[1]->xlat = x;
            memcpy(shadow_poly, m[0]->poly, sizeof shadow_poly);
        }
    }
#endif
}

void ss22_dsp_vblank(void) { if (running && irq_on) for (int i = 0; i < nm; i++) c71_irq(m[i], 1); }
void ss22_dsp_serial(void) { if (running && irq_on) for (int i = 0; i < nm; i++) c71_irq(m[i], 0x10 | 0x20); }
bool ss22_dsp_active(void) { return m[0] && running; }
bool ss22_dsp_slave_active(void) { return slave_on; }
bool ss22_dsp_faulted(void) { return faulted; }
uint32_t ss22_dsp_pdp_begins(void) { return m[0] ? m[0]->pdp_begins : 0; }

void ss22_dsp_debug(char *buf, int n)
{
    if (!m[0]) { snprintf(buf, n, "dsp: none"); return; }
    snprintf(buf, n, "dsp: ctrl %02X run %d irq %d slave %d (%ld words uploaded) fault %d pc %04X idle %d imr %X ifr %X intm %d pdp %u steps %llu%s",
             ctrl, running, irq_on, slave_on, slave_words, faulted, m[0]->pc, m[0]->idle, m[0]->imr, m[0]->ifr, m[0]->intm,
             m[0]->pdp_begins, (unsigned long long)m[0]->steps, lockstep ? " lockstep" : "");
}

/* at exit in a lockstep run: the verdict the gate script reads */
#ifdef SS22_ORACLE
__attribute__((destructor)) static void lockstep_report(void)
{
    if (lockstep) fprintf(stderr, "[C25-LOCKSTEP] END: %ld slices, %ld differing -> %s\n", slices, bad_slices, bad_slices ? "FAIL" : "PASS");
}
#endif
