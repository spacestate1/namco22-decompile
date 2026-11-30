/*
 * f2mc_cpu.h -- the Fujitsu F2MC-16 CPU state and the semantics of the instructions a TRANSLATED F2MC-16 program uses (motoxgo/PLAN.md T4:
 * the Motocross Go! AMC board's MB90611A, tools/f2mc16/f2mc_translate.py). Ported from MAME's f2mc16.h / f2mc16.cpp (BSD-3-Clause,
 * R. Belmont), master after mame0289 -- 0.289's interrupt entry took the vector from the LEVEL (fixed upstream); this follows master.
 *
 * Nothing here fetches or decodes code: the translation passes every operand as a constant. The registers RW0-RW7 / R0-R7 live in the
 * internal RAM at 0x180 + RP * 16 (as on the chip), so every register access is a bus access, as in MAME.
 * Time is in machine cycles (14.7456 MHz on the AMC board); `budget` is MAME's m_icount.
 */
#ifndef F2MC_CPU_H
#define F2MC_CPU_H
#include <stdint.h>

enum { F2_I = 0x40, F2_S = 0x20, F2_T = 0x10, F2_N = 0x08, F2_Z = 0x04, F2_V = 0x02, F2_C = 0x01 };

typedef struct f2mc_cpu {
    uint16_t pc, usp, ssp, ps;
    uint8_t pcb, dtb, usb, ssb, adb, dpr;
    uint32_t acc;
    int32_t budget;                 /* cycles left in this slice (MAME m_icount) */
    int64_t cycles;                 /* the board's clock: cycles run since power-on (updated by the runner) */
    uint8_t irq_level;              /* the interrupt controller's pending level (7 = none) */
    uint8_t rmw;                    /* inside a read-modify-write instruction (MAME m_rmw: a few registers read differently) */
    uint8_t trapped;
    int16_t prefix;                 /* a bank prefix executed alone at the end of a slice (MAME m_prefix_valid / m_prefix): the bank, or -1 */
    uint8_t (*rd8)(void *u, uint32_t a);
    void (*wr8)(void *u, uint32_t a, uint8_t v);
    uint16_t (*rd16)(void *u, uint32_t a);          /* even addresses only (MAME read_word) */
    void (*wr16)(void *u, uint32_t a, uint16_t v);
    int (*irq_ack)(void *u);                        /* the interrupt controller's acknowledge: the vector, or 0 (EI2OS served it) */
    void *u;
} f2mc_cpu;

/* ---- the bus, as MAME's read_8 / read_16 (an odd address = two byte accesses) */
static inline uint8_t f2_r8(f2mc_cpu *c, uint32_t a) { return c->rd8(c->u, a & 0xFFFFFF); }
static inline void f2_w8(f2mc_cpu *c, uint32_t a, uint8_t v) { c->wr8(c->u, a & 0xFFFFFF, v); }
static inline uint16_t f2_r16(f2mc_cpu *c, uint32_t a)
{
    a &= 0xFFFFFF;
    if (a & 1) return (uint16_t)(c->rd8(c->u, a) | c->rd8(c->u, (a + 1) & 0xFFFFFF) << 8);
    return c->rd16(c->u, a);
}
static inline void f2_w16(f2mc_cpu *c, uint32_t a, uint16_t v)
{
    a &= 0xFFFFFF;
    if (a & 1) { c->wr8(c->u, a, (uint8_t)v); c->wr8(c->u, (a + 1) & 0xFFFFFF, (uint8_t)(v >> 8)); return; }
    c->wr16(c->u, a, v);
}

/* ---- the register banks */
static inline uint32_t f2_bank(const f2mc_cpu *c) { return 0x180u + ((c->ps >> 8) & 0x1F) * 0x10u; }
static inline uint8_t f2_rR(f2mc_cpu *c, int r) { return f2_r8(c, (uint32_t)(r & 7) + 8 + f2_bank(c)); }
static inline void f2_wR(f2mc_cpu *c, int r, uint8_t v) { f2_w8(c, (uint32_t)(r & 7) + 8 + f2_bank(c), v); }
static inline uint16_t f2_rRW(f2mc_cpu *c, int r) { return f2_r16(c, (uint32_t)((r & 7) << 1) + f2_bank(c)); }
static inline void f2_wRW(f2mc_cpu *c, int r, uint16_t v) { f2_w16(c, (uint32_t)((r & 7) << 1) + f2_bank(c), v); }

/* ---- @RWx: the bank a register indirection uses (MAME getRWbank); `prefix` = -1 none, else the bank a DTB/ADB/PCB prefix gave */
static inline uint32_t f2_rwbank(const f2mc_cpu *c, int r, uint16_t a, int prefix)
{
    if (prefix >= 0) return (uint32_t)prefix << 16 | a;
    switch (r & 7) {
    case 0: case 1: case 4: case 5: return (uint32_t)c->dtb << 16 | a;
    case 2: case 6: return (uint32_t)c->adb << 16 | a;
    default: return (uint32_t)((c->ps & F2_S) ? c->ssb : c->usb) << 16 | a;
    }
}

/* ---- flags and arithmetic (MAME's helpers, verbatim in effect) */
static inline void f2_nz8(f2mc_cpu *c, uint8_t v) { c->ps &= (uint16_t)~(F2_N | F2_Z); c->ps |= (uint16_t)((v == 0 ? F2_Z : 0) | (v & 0x80 ? F2_N : 0)); }
static inline void f2_nz16(f2mc_cpu *c, uint16_t v) { c->ps &= (uint16_t)~(F2_N | F2_Z); c->ps |= (uint16_t)((v == 0 ? F2_Z : 0) | (v & 0x8000 ? F2_N : 0)); }
static inline uint8_t f2_sub8(f2mc_cpu *c, uint8_t l, uint8_t r)
{
    const uint16_t t = (uint16_t)((uint16_t)l - (uint16_t)r);
    f2_nz8(c, (uint8_t)t); c->ps &= (uint16_t)~(F2_C | F2_V);
    if (t & 0x100) c->ps |= F2_C;
    if ((l ^ r) & (l ^ (t & 0xFF)) & 0x80) c->ps |= F2_V;
    return (uint8_t)t;
}
static inline uint16_t f2_sub16(f2mc_cpu *c, uint16_t l, uint16_t r)
{
    const uint32_t t = (uint32_t)l - (uint32_t)r;
    f2_nz16(c, (uint16_t)t); c->ps &= (uint16_t)~(F2_C | F2_V);
    if (t & 0x10000) c->ps |= F2_C;
    if ((l ^ r) & (l ^ (t & 0xFFFF)) & 0x8000) c->ps |= F2_V;
    return (uint16_t)t;
}
static inline uint8_t f2_add8(f2mc_cpu *c, uint8_t l, uint8_t r)
{
    const uint16_t t = (uint16_t)(l + r);
    c->ps &= (uint16_t)~(F2_C | F2_V);
    if ((t ^ l) & (t ^ r) & 0x80) c->ps |= F2_V;
    if (t > 0xFF) c->ps |= F2_C;
    f2_nz8(c, (uint8_t)t);
    return (uint8_t)t;
}
static inline uint16_t f2_add16(f2mc_cpu *c, uint16_t l, uint16_t r)
{
    const uint32_t t = (uint32_t)l + r;
    c->ps &= (uint16_t)~(F2_C | F2_V);
    if ((t ^ l) & (t ^ r) & 0x8000) c->ps |= F2_V;
    if (t > 0xFFFF) c->ps |= F2_C;
    f2_nz16(c, (uint16_t)t);
    return (uint16_t)t;
}
static inline uint8_t f2_inc8(f2mc_cpu *c, uint8_t v) { v++; f2_nz8(c, v); if (v == 0x80) c->ps |= F2_V; else c->ps &= (uint16_t)~F2_V; return v; }
static inline uint16_t f2_inc16(f2mc_cpu *c, uint16_t v) { v++; f2_nz16(c, v); if (v == 0x8000) c->ps |= F2_V; else c->ps &= (uint16_t)~F2_V; return v; }
static inline uint8_t f2_dec8(f2mc_cpu *c, uint8_t v) { v--; f2_nz8(c, v); if (v == 0x7F) c->ps |= F2_V; else c->ps &= (uint16_t)~F2_V; return v; }
static inline uint16_t f2_dec16(f2mc_cpu *c, uint16_t v) { v--; f2_nz16(c, v); if (v == 0x7FFF) c->ps |= F2_V; else c->ps &= (uint16_t)~F2_V; return v; }

/* ---- the stacks */
static inline void f2_push16(f2mc_cpu *c, uint16_t v)
{
    if (c->ps & F2_S) { c->ssp = (uint16_t)(c->ssp - 2); f2_w16(c, (uint32_t)c->ssb << 16 | c->ssp, v); }
    else { c->usp = (uint16_t)(c->usp - 2); f2_w16(c, (uint32_t)c->usb << 16 | c->usp, v); }
}
static inline uint16_t f2_pull16(f2mc_cpu *c)
{
    uint16_t v;
    if (c->ps & F2_S) { v = f2_r16(c, (uint32_t)c->ssb << 16 | c->ssp); c->ssp = (uint16_t)(c->ssp + 2); }
    else { v = f2_r16(c, (uint32_t)c->usb << 16 | c->usp); c->usp = (uint16_t)(c->usp + 2); }
    return v;
}
static inline void f2_push16_ssp(f2mc_cpu *c, uint16_t v) { c->ssp = (uint16_t)(c->ssp - 2); f2_w16(c, (uint32_t)c->ssb << 16 | c->ssp, v); }
static inline uint16_t f2_pull16_ssp(f2mc_cpu *c) { const uint16_t v = f2_r16(c, (uint32_t)c->ssb << 16 | c->ssp); c->ssp = (uint16_t)(c->ssp + 2); return v; }

/* ---- interrupts (MAME take_irq / take_irq_vector / RETI) */
static inline void f2_take_irq_vector(f2mc_cpu *c, uint8_t vec)
{
    f2_push16_ssp(c, (uint16_t)(c->acc >> 16));
    f2_push16_ssp(c, (uint16_t)c->acc);
    f2_push16_ssp(c, (uint16_t)(c->dpr << 8 | c->adb));
    f2_push16_ssp(c, (uint16_t)(c->dtb << 8 | c->pcb));
    f2_push16_ssp(c, c->pc);
    f2_push16_ssp(c, c->ps);
    c->ps |= F2_S;
    const uint32_t va = 0xFFFFFCu - (uint32_t)vec * 4u;
    c->pc = f2_r16(c, va);
    c->pcb = f2_r8(c, va + 2);
}
static inline void f2_reti(f2mc_cpu *c)
{
    c->ps = f2_pull16_ssp(c);
    c->pc = f2_pull16_ssp(c);
    uint16_t t = f2_pull16_ssp(c); c->pcb = (uint8_t)t; c->dtb = (uint8_t)(t >> 8);
    t = f2_pull16_ssp(c); c->adb = (uint8_t)t; c->dpr = (uint8_t)(t >> 8);
    c->acc = f2_pull16_ssp(c);
    c->acc |= (uint32_t)f2_pull16_ssp(c) << 16;
}
/* at an instruction boundary (MAME master execute_run): a pending level below the ILM, with I set, is acknowledged */
static inline void f2_check_irq(f2mc_cpu *c)
{
    if ((c->ps & F2_I) && c->irq_level < (c->ps >> 13)) {
        const uint8_t level = c->irq_level;
        const int vec = c->irq_ack(c->u);
        if (vec) { f2_take_irq_vector(c, (uint8_t)vec); c->ps = (uint16_t)((c->ps & 0x1FFF) | level << 13); }
    }
}
/* power-on (MAME device_reset) */
static inline void f2_reset(f2mc_cpu *c)
{
    c->usb = c->ssb = 0; c->usp = c->ssp = 0;
    c->ps &= 0x009F; c->ps |= F2_S;
    c->acc = 0; c->dpr = 0x01; c->dtb = 0;
    c->pc = f2_r16(c, 0xFFFFDC); c->pcb = f2_r8(c, 0xFFFFDE);
    c->rmw = 0; c->trapped = 0; c->prefix = -1;
}
#endif
