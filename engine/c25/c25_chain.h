/*
 * c25_chain.h -- the RUNNING form of a translated C25 program (tools/gen/c25_translate.py --chain): each instruction runs straight into the next
 * instead of returning to c71_step. The semantics are c25_sem.h's, the same source as the step form and the oracle; what this adds is what
 * c71_step does around an instruction, arranged so that none of it is needed inside a run. The caller (chain_run in cybsled/src/dsp/s21_dsp.c) starts a
 * run only when no interrupt can be taken, the chip is not halted or mid-RPT and program memory holds the translated words, and limits
 * it to end before the next timer event. Inside, whatever could change that sets d->brk, and the run ends after that instruction:
 * a write to TIM / PRD / IMR or program memory, a port access with consequences (the bus), LST / EINT / IDLE (the translator).
 *
 * TIM ticks once an instruction. It is kept as d->ch_base + the instructions left and only written where it can be seen: before a bus access that leaves
 * the fast path, and at the end of the run.
 */
#ifndef ENG_C25_CHAIN_H
#define ENG_C25_CHAIN_H
#include "c25.h"

static inline void chain_tim(c71_t *d) { d->tim = (uint16_t)(d->ch_base + d->ch_n); }
/* data space: the chip's own RAM inline (blocks B2 0x60, B1 0x300, B0 0x200 while it is data), the rest through the bus */
static inline uint16_t chain_dr(c71_t *d, uint32_t a)
{
    a &= 0xFFFF;
    if (__builtin_expect(a - 0x200u < 0x200u, 1) && !(d->cnf && a < 0x300)) return d->ram[a];
    if (a - 0x60u < 0x20u) return d->ram[a];
    chain_tim(d);
    return c25_dr(d, a);
}
static inline void chain_dw(c71_t *d, uint32_t a, uint32_t v)
{
    a &= 0xFFFF;
    if (a - 0x300u < 0x100u || a - 0x60u < 0x20u) { d->ram[a] = (uint16_t)v; return; }
    if (a - 0x200u < 0x100u) { if (!d->cnf) { d->ram[a] = (uint16_t)v; d->prog[0xFF00 + (a - 0x200)] = (uint16_t)v; } return; }   /* B0, mirrored where CNFP puts it */
    chain_tim(d);
    c25_dw(d, a, v);
    d->ch_base = (uint16_t)(d->tim - d->ch_n);             /* it may have been a write to TIM */
}
#define c25_dr chain_dr
#define c25_dw chain_dw
#include "c25_sem.h"

#define CHAIN_BEGIN long n = *left; bool ok = true;
#define CHAIN_HEAD(PC) if (n <= 0) { d->pc = (PC); goto out; } d->ch_n = (uint32_t)--n; d->cur_pc = (PC);
#define CHAIN_EXEC(PC, OP) if (!c25_exec(d, (PC), (OP), 0)) { ok = false; goto out; }
#define CHAIN_RPT(PC, OP) const int n_ = d->rpt + 1; d->rpt = 0; \
    for (int it_ = 0; it_ < n_; it_++) if (!c25_exec(d, (PC), (OP), it_)) { ok = false; goto out; }
/* a branch at most 8 words back may close a polling loop: the caller looks, unless it has given up on that address */
#define CHAIN_NEAR(T) if (d->ff_fail[(T)] < 16) { d->brk = 2; d->pc = (T); goto out; }
#define CHAIN_END out: *left = n; d->ops = NULL; return ok;
#endif
