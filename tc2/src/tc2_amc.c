/*
 * tc2_amc.c -- the Motocross Go! AMC board (MAME namco_amc, "V183 AMC PCB": the handlebar / seat force-feedback board) on the System 23 host:
 * a Fujitsu MB90611A (F2MC-16, 4.9152 MHz crystal, PLL x3 = 14.7456 MHz machine clock) running mg1prog0a.3a, a SECOND JVS board chained
 * behind the ASCA-3. The game will not take a coin, a switch or a control without it (motoxgo/PLAN.md T4).
 *
 * Its program is TRANSLATED (tools/f2mc16/f2mc_translate.py -> the game's gen/, tc2_game.amc_run); this file is the chip's on-board
 * peripherals and the board around them, as MAME's mb90610a.cpp / f2mc16_*.cpp (smf) and namcoio.cpp namco_amc_device wire them -- our own
 * code reproducing their behaviour, in machine cycles:
 *   0x000000-0x0000FF  the peripherals (ports 1-A, UART0-2, the interrupt controller + EI2OS, A/D, PPG, reload timers 0/1, clock / time-base /
 *                      watchdog, ICR0-15); 0x0000C8 the board's analog output 1 (write)
 *   0x000100-0x0004FF  the internal RAM (the register banks at 0x180)          0xFC0000-0xFCFFFF  the board's RAM
 *   0xFE0000-0xFFFFFF  the program ROM (data reads: the ID string, tables)
 *   port 2 in   bit 7 "clear output" (1), bit 6 = the board BEHIND it not initialised (nothing behind: 1), bit 5 = something behind (0), bit 4 1
 *   port 2 out  bit 4 low = our JVS sense goes Uninitialized; bits 0-3 the four digital outputs
 *   port 3 in   the switches (MAME player<0>, none on this cabinet: 0xFF)        port 7 in  the DIP switch (JVS, output test off, timeout continue)
 *   port 8 out  bits 0-1 the PPG (motor) flags          port 9 out  any write after port 2 bit 4 went high: sense Initialized; bit 2 the RS-485 driver
 *   UART1       the JVS link, 115200 baud from reload timer 0 (here byte-level: 10 bit times a byte)
 * The UARTs are modelled per BYTE, not per bit: a received byte sets RDRF when its stop bit ends; a written byte starts at once if the shifter
 * is free (TDRE set again at once, as MAME's) and reaches the bus 10 bit times later. Time is the I/O board's (both crystals give 14.7456 MHz).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "f2mc_cpu.h"
#include "tc2_amc.h"
#include "tc2_game.h"

static int amc_dbg(const char *n) { return getenv(n) != NULL; }
#define DBG(n) ({ static int v_ = -1; if (v_ < 0) v_ = amc_dbg(n); v_; })

typedef struct {               /* a UART, byte-level */
    uint8_t smr, scr, ssr, sidr, sodr, cdcr;
    int tx_busy; int64_t tx_end; uint8_t tx_byte; int tx_pending;
    uint8_t rx_q[64]; int64_t rx_at[64]; int rx_n;
    uint8_t rx_vec, tx_vec;
} amc_uart;
typedef struct {               /* a 16-bit reload timer */
    uint16_t tmcsr, tmrlr, tmr;
    int64_t start;             /* <0: stopped */
    int uf;                    /* the underflow flag (MAME: underflow_time <= now) */
    uint8_t vec;
} amc_timer;

static struct {
    f2mc_cpu cpu;
    uint8_t rom[0x20000], iram[0x400], xram[0x10000];
    int ok;
    FILE *trace; unsigned long trace_n;
    int64_t slice_start, slice_len;
    /* ports 1-A (index 1..10) */
    uint8_t pdr[11], ddr[11], ader;
    /* the interrupt controller */
    uint8_t icr[16], ics[16], enir, eirr, dirr; uint16_t elvr;
    uint32_t irq_state;        /* bit = vector - 0x0B */
    int active_irq;
    /* A/D */
    uint16_t adcs, adcr; int adc_ch; int64_t adc_done;     /* adc_done < 0: no conversion running */
    /* PPG */
    uint16_t ppgc, prl[2];
    amc_timer tm[2];
    amc_uart ua[3];
    uint8_t cscr[8];
    /* the clock generator */
    uint8_t lpmcr, ckscr, wdtc, tbtc;
    int64_t tb_base_cycle; uint32_t tb_base_count;          /* time-base counter (main-clock ticks = 3 machine cycles) */
    int tb_flag; int64_t tb_next;                           /* TBOF and the next overflow (machine cycles; <0 none) */
    int wd_armed, wd_count, wt; int64_t wd_next;
    /* the board */
    uint8_t aout[2], out4, sense_latch, ppg_flags, unknown_out, rts;
    int sense;                 /* what the ASCA sees: TC2_AMC_SENSE_* */
    uint8_t dsw;
    void (*tx)(uint8_t byte, int64_t at);
    int reset_pending;
    double motor_now; int64_t motor_t, motor_t0; double motor_sum;     /* the motor's force averaged over each host frame */
    unsigned long n_irq[64], n_ei2os, tx_count, rx_count, n_soft_reset;
} A;

static inline int64_t now(void) { return A.slice_start + (A.slice_len - A.cpu.budget); }
static void cut_slice(void) { A.slice_len -= A.cpu.budget; A.cpu.budget = 0; }   /* end the slice after the current instruction (time stays continuous) */

/* ---------------------------------------------------------------- the interrupt controller (f2mc16_intc.cpp) */
static void intc_update(void)
{
    int level = 7;
    if (A.irq_state)
        for (int i = 0; i < 32; i++)
            if (A.irq_state >> i & 1) { const int il = A.icr[i / 2] & 7; if (level > il) { A.active_irq = i; level = il; } }
    A.cpu.irq_level = (uint8_t)level;
}
static void set_irq(uint8_t vec, int on)
{
    const int i = vec - 0x0B;
    if (((A.irq_state >> i) & 1) != (uint32_t)(on != 0)) { if (on) A.irq_state |= 1u << i; else A.irq_state &= ~(1u << i); intc_update(); }
}
static void adc_i2osclr(void);
static void tm_i2osclr(int k);
static uint8_t bus_r8(void *u, uint32_t a);
static void bus_w8(void *u, uint32_t a, uint8_t v);
static uint16_t bus_r16(void *u, uint32_t a);
static void bus_w16(void *u, uint32_t a, uint16_t v);
static int irq_ack(void *u)            /* MAME irq_acknowledge_callback: EI2OS, or the vector */
{
    (void)u;
    const int irq = A.active_irq, icr = irq / 2;
    if (A.icr[icr] & 0x08) {           /* ISE: the EI2OS moves one datum instead */
        const uint32_t isd = 0x100u + A.ics[icr] * 8u;
        const uint8_t iscs = bus_r8(NULL, isd + 3); A.cpu.budget -= 1;
        A.icr[icr] &= (uint8_t)~0x30;
        if ((iscs & 1) && 0 /* completion requests: UART errors only, never raised here */) { }
        else {
            const uint32_t bap = bus_r16(NULL, isd) | (uint32_t)bus_r8(NULL, isd + 2) << 16; A.cpu.budget -= 1;
            const uint16_t ioa = bus_r16(NULL, isd + 4); A.cpu.budget -= 1;
            uint16_t dc = bus_r16(NULL, isd + 6); A.cpu.budget -= 1;
            const int bw = iscs & 0x08, dir = iscs & 0x02;
            uint16_t d;
            if (dir) d = bw ? f2_r16(&A.cpu, bap) : bus_r8(NULL, bap);
            else d = bw ? f2_r16(&A.cpu, ioa) : bus_r8(NULL, ioa);
            A.cpu.budget -= 1;
            if (dir) { if (bw) f2_w16(&A.cpu, ioa, d); else bus_w8(NULL, ioa, (uint8_t)d); }
            else { if (bw) f2_w16(&A.cpu, bap, d); else bus_w8(NULL, bap, (uint8_t)d); }
            A.cpu.budget -= 1;
            if (!(iscs & 0x04)) { bus_w16(NULL, isd, (uint16_t)(bap + (bw ? 2 : 1))); A.cpu.budget -= 1; }
            if (!(iscs & 0x10)) { bus_w16(NULL, isd + 4, (uint16_t)(ioa + (bw ? 2 : 1))); A.cpu.budget -= 1; }
            dc--; bus_w16(NULL, isd + 6, dc); A.cpu.budget -= 1;
            A.n_ei2os++;
            if (irq + 0x0B == 0x1F) adc_i2osclr();             /* the peripherals EI2OS clears (mb90610a: the A/D and both reload timers) */
            if (irq + 0x0B == 0x1D) tm_i2osclr(0);
            if (irq + 0x0B == 0x1E) tm_i2osclr(1);
            if (dc == 0) { A.icr[icr] &= (uint8_t)~0x08; A.icr[icr] |= 0x10; }
            else return 0;
        }
    }
    A.n_irq[(irq + 0x0B) & 63]++;
    return irq + 0x0B;
}

/* ---------------------------------------------------------------- the clock generator: time-base and watchdog (f2mc16_clock.cpp) */
static const uint32_t tb_bits[4] = { 12, 14, 16, 19 };
static uint32_t tb_count(int64_t t) { return (uint32_t)(A.tb_base_count + (uint32_t)((t - A.tb_base_cycle) / 3)) & 0x3FFFF; }
static void tb_rebase(int64_t t)        /* fold the elapsed main ticks into the counter (keeps the 3-cycle phase) */
{
    const int64_t ticks = (t - A.tb_base_cycle) / 3;
    A.tb_base_count = (uint32_t)(A.tb_base_count + (uint32_t)ticks) & 0x3FFFF; A.tb_base_cycle += ticks * 3;
}
static int64_t tb_time_of_next(uint32_t bits, int64_t t)   /* the first cycle >= t (strictly after the counter value at t) the counter crosses a 2^bits boundary */
{
    const uint32_t c = tb_count(t), period = 1u << bits;
    const uint32_t to = period - (c & (period - 1));
    const int64_t at_count = (int64_t)((A.tb_base_count + (uint32_t)((t - A.tb_base_cycle) / 3)) & 0x3FFFF);   /* = c */
    (void)at_count;
    /* the counter is c at the cycle A.tb_base_cycle + 3*k; it reaches c + to at the cycle base + 3*(k + to) */
    const int64_t k = (t - A.tb_base_cycle) / 3;
    return A.tb_base_cycle + 3 * (k + to);
}
static void tb_schedule(void)
{
    const int64_t t = now();
    A.tb_next = (A.tbtc & 0x10) && !A.tb_flag ? tb_time_of_next(tb_bits[A.tbtc & 3], t) : -1;
    A.wd_next = A.wd_armed ? tb_time_of_next(tb_bits[A.wt], t) : -1;
    set_irq(0x22, (A.tbtc & 0x10) && A.tb_flag);
}
static void amc_reset_cpu(void);
static void tb_event(int64_t t)
{
    if (A.tb_next >= 0 && t >= A.tb_next) { A.tb_flag = 1; }
    if (A.wd_next >= 0 && t >= A.wd_next) {
        if (++A.wd_count >= 4) { fprintf(stderr, "[AMC] the watchdog reset the board\n"); A.wdtc |= 0x20; amc_reset_cpu(); return; }
    }
    tb_schedule();
}

/* ---------------------------------------------------------------- reload timers (f2mc16_reload.cpp), internal clock only */
static uint32_t tm_div(const amc_timer *m) { static const uint32_t d[4] = { 2, 8, 32, 0 }; return d[m->tmcsr >> 10 & 3]; }
static uint16_t tm_count(const amc_timer *m, int64_t t)
{
    const uint32_t div = tm_div(m);
    if (m->start < 0 || !div || !(m->tmcsr & 2)) return m->tmr;
    const uint64_t ticks = (uint64_t)(t - m->start) / div;
    if (m->tmr >= ticks) return (uint16_t)(m->tmr - ticks);
    if (m->tmcsr & 0x10) return (uint16_t)(m->tmrlr - ((ticks - m->tmr - 1) % ((uint64_t)m->tmrlr + 1)));
    return 0xFFFF;
}
static int64_t tm_next(const amc_timer *m)
{
    const uint32_t div = tm_div(m);
    if (m->start < 0 || !div || !(m->tmcsr & 2)) return -1;
    return m->start + ((int64_t)m->tmr + 1) * div;
}
static void tm_update_irq(int k) { amc_timer *m = &A.tm[k]; set_irq(m->vec, (m->tmcsr & 0x08) && m->uf); }
static void tm_event(int k, int64_t t)
{
    amc_timer *m = &A.tm[k];
    const int64_t at = tm_next(m);
    if (at < 0 || t < at) return;
    m->uf = 1;
    if (m->tmcsr & 0x10) { m->tmr = m->tmrlr; m->start = at; } else { m->tmr = 0xFFFF; m->start = -1; }
    tm_update_irq(k);
}
static void tm_i2osclr(int k) { A.tm[k].uf = 0; tm_update_irq(k); }
static uint16_t tm_csr_r(int k)
{
    const amc_timer *m = &A.tm[k];
    { const int64_t t = now(); int guard = 0; while (tm_next(m) >= 0 && tm_next(m) <= t && guard++ < 4) tm_event(k, t); }   /* a due underflow shows */
    return (uint16_t)((m->tmcsr & ~4) | ((m->uf || A.cpu.rmw) ? 4 : 0)); }
static void tm_csr_w(int k, uint16_t data, uint16_t mask)
{
    amc_timer *m = &A.tm[k]; const int64_t t = now();
    m->tmr = tm_count(m, t); if (m->start >= 0) m->start = t;
    uint16_t v = (uint16_t)((m->tmcsr & ~mask) | (data & mask)) & 0x0FFF;
    if (mask & 0x00FF) {
        if (!(v & 4)) m->uf = 0;                   /* UF written 0 clears the flag */
        v |= 4;
        if ((v & 1) && (v & 2)) { m->tmr = m->tmrlr; m->start = t; }
        v &= (uint16_t)~1;
    }
    m->tmcsr = v;
    if (!(v & 2)) m->start = -1;
    tm_update_irq(k);
}
static void tm_rlr_w(int k, uint16_t data, uint16_t mask)
{
    amc_timer *m = &A.tm[k]; const int64_t t = now();
    if (m->tmcsr & 0x10) { m->tmr = tm_count(m, t); if (m->start >= 0) m->start = t; }
    m->tmrlr = (uint16_t)((m->tmrlr & ~mask) | (data & mask));
}

/* ---------------------------------------------------------------- UARTs (f2mc16_uart.cpp), per byte */
static int64_t uart_bit(int k)          /* machine cycles per bit: internal clock = reload timer 0's toggle rate, 16 clocks a bit */
{
    const amc_uart *u = &A.ua[k];
    if (((u->smr >> 3) & 7) == 6) { const uint32_t div = tm_div(&A.tm[0]); return div ? (int64_t)16 * 2 * div * ((int64_t)A.tm[0].tmrlr + 1) : 0; }
    return 0;                           /* the baud-rate generator / external clock modes are not used by this program */
}
static void uart_update_irq(int k)
{
    amc_uart *u = &A.ua[k];
    set_irq(u->tx_vec, (u->ssr & 0x01) && (u->ssr & 0x08));
    set_irq(u->rx_vec, (u->ssr & 0x02) && (u->ssr & 0x10));
}
static void uart_tx_start(int k, int64_t t)
{
    amc_uart *u = &A.ua[k];
    const int64_t bit = uart_bit(k);
    u->tx_busy = 1; u->tx_byte = u->sodr; u->tx_end = t + 10 * (bit ? bit : 128);
    u->ssr |= 0x08;                                    /* TDRE: the data register is free again */
    uart_update_irq(k);
}
static void uart_event(int k, int64_t t)
{
    amc_uart *u = &A.ua[k];
    while (u->rx_n && u->rx_at[0] <= t) {
        if (u->ssr & 0x10) u->ssr |= 0x40;             /* ORE */
        else { u->ssr |= 0x10; u->sidr = u->rx_q[0]; }
        A.rx_count++;
        memmove(u->rx_q, u->rx_q + 1, (size_t)(u->rx_n - 1)); memmove(u->rx_at, u->rx_at + 1, (size_t)(u->rx_n - 1) * sizeof u->rx_at[0]);
        u->rx_n--;
    }
    if (u->tx_busy && u->tx_end <= t) {
        u->tx_busy = 0;
        if (k == 1) {
            A.tx_count++;
            if (DBG("TC2_JVSLOG")) fprintf(stderr, "[JVS] amc->bus %02X%s\n", u->tx_byte, A.rts ? "" : " (driver off: not sent)");
            if (A.rts && A.tx) A.tx(u->tx_byte, u->tx_end);
        }
        if (!(u->ssr & 0x08)) uart_tx_start(k, u->tx_end);
    }
    uart_update_irq(k);
}
static int64_t uart_next(int k)
{
    const amc_uart *u = &A.ua[k]; int64_t n = -1;
    if (u->rx_n) n = u->rx_at[0];
    if (u->tx_busy && (n < 0 || u->tx_end < n)) n = u->tx_end;
    return n;
}
static uint8_t uart_r(int k, int reg)
{
    amc_uart *u = &A.ua[k];
    switch (reg) {
    case 0: return u->smr;
    case 1: return (uint8_t)(u->scr | 0x38);           /* MAME scr_r returns | SMR::CS */
    case 2: if (u->ssr & 0x10) { u->ssr &= (uint8_t)~0x10; uart_update_irq(k); } return u->sidr;
    default: return u->ssr;
    }
}
static void uart_w(int k, int reg, uint8_t v)
{
    amc_uart *u = &A.ua[k];
    switch (reg) {
    case 0: u->smr = v & 0xFB; break;
    case 1: if (!(v & 0x04)) { u->ssr &= (uint8_t)~0xE0; v |= 0x04; } u->scr = v; break;
    case 2: u->sodr = v; u->ssr &= (uint8_t)~0x08; if (!u->tx_busy) uart_tx_start(k, now()); break;
    default: u->ssr = (uint8_t)((u->ssr & ~0x03) | (v & 0x03)); break;
    }
    uart_update_irq(k);
}

/* ---------------------------------------------------------------- A/D (f2mc16_adc.cpp) */
/* the AMC's analogue inputs AD0-3, 10-bit: on the cabinet, the handlebar / bike potentiometers. MAME wires none for motoxgo (0); here they
 * rest at CENTRE: the game keeps a centre calibration of its controls in backup RAM (0x060000CC-0x060000DB, four words, 0x00800000 when
 * initialised) and a player's backup with them zero read every control as pushed hard right -- the bike leaned right with nothing pressed
 * and every menu cursor went to its last entry (measured 2026-11-29). $TC2_AMC_AD="v0,v1,v2,v3" (hex) overrides */
uint16_t tc2_amc_ad[4] = { 0x200, 0x200, 0x200, 0x200 };
static uint16_t adc_input(int ch)
{
    static int init;
    if (!init) { init = 1; const char *e = getenv("TC2_AMC_AD"); unsigned v[4] = { 0x200, 0x200, 0x200, 0x200 };
                 if (e) { sscanf(e, "%x,%x,%x,%x", &v[0], &v[1], &v[2], &v[3]); for (int k = 0; k < 4; k++) tc2_amc_ad[k] = (uint16_t)(v[k] & 0x3FF); } }
    return ch >= 0 && ch < 4 ? tc2_amc_ad[ch] : 0;
}
static void adc_update_irq(void) { set_irq(0x1F, (A.adcs & 0x2000) && (A.adcs & 0x4000)); }
static void adc_start(int64_t t) { A.adc_done = t + 1 + 98; }
static void adc_trigger(int64_t t)
{
    if (!(A.adcs & 0x8000) || (A.adcs & 0xC0) == 0x00) { A.adc_ch = (A.adcs >> 3) & 7; A.adcs |= 0x8000; adc_start(t); }
    else if ((A.adcs & 0xC0) == 0xC0) adc_start(t);
}
static void adc_event(int64_t t)
{
    if (A.adc_done < 0 || t < A.adc_done) return;
    const uint16_t d = adc_input(A.adc_ch);
    A.adcr = (A.adcr & 0x8000) ? (uint16_t)(0x8000 | d >> 2) : d;
    A.adcs |= 0x1000 | 0x4000;                          /* PAUS | INT */
    if (A.adc_ch == (A.adcs & 7)) {
        if ((A.adcs & 0xC0) == 0x80 || (A.adcs & 0xC0) == 0xC0) A.adc_ch = (A.adcs >> 3) & 7; else A.adcs &= (uint16_t)~0x8000;
    } else A.adc_ch = (A.adc_ch + 1) & 7;
    A.adc_done = -1;
    if (!(A.adcs & 0x8000)) A.adc_ch = -1;
    adc_update_irq();
}
static void adc_i2osclr(void) { A.adcs &= (uint16_t)~0x4000; adc_update_irq(); }
static void adcs_w(uint16_t data, uint16_t mask)
{
    const uint16_t prev = A.adcs;
    A.adcs = (uint16_t)((A.adcs & ~mask) | (data & mask));
    if (mask & 0xFF00) {
        A.adcs = A.adcs & (prev | (uint16_t)~(0x8000 | 0x4000 | 0x1000));
        if (A.adcs != prev) { if (A.adcs & 0x0200) { A.adcs &= (uint16_t)~0x0200; adc_trigger(now()); } }
    }
    adc_update_irq();
}
static uint16_t adcr_r(void)
{
    A.adcs &= (uint16_t)~0x1000;
    if ((A.adcs & 0x8000) && (A.adcs & 0xC0) != 0xC0) adc_start(now());
    adc_update_irq();
    return A.adcr;
}

/* $TC2_AMCMOTOR=1: every change of the handlebar motor (the PPG duty, port 8's off / direction bits) */
int tc2_amc_motor_duty(void);
double tc2_amc_force_now(void);
static void motor_log(void)
{
    { const int64_t t = now(); A.motor_sum += A.motor_now * (double)(t - A.motor_t); A.motor_t = t; A.motor_now = tc2_amc_force_now(); }
    if (!DBG("TC2_AMCMOTOR")) return;
    static int last = -1; extern uint32_t rr_frame;
    const int m = (A.ppg_flags & 3) << 8 | tc2_amc_motor_duty();
    if (m != last) { last = m; fprintf(stderr, "[AMCMOTOR] frame %u duty %2d%s%s (PRL1 %04X)\n", rr_frame, m & 63, (m & 0x100) ? " OFF" : "", (m & 0x200) ? " dir1" : " dir0", A.prl[1]); }
}

/* ---------------------------------------------------------------- the board's ports (namcoio.cpp namco_amc_device) */
static const uint8_t port_mask[11] = { 0, 0xFF, 0xFF, 0xFF, 0xFF, 0x3F, 0xFF, 0x7F, 0x7F, 0x3F, 0xFE };
static void set_sense(int s)
{
    if (A.sense != s) { A.sense = s; if (DBG("TC2_JVSLOG")) fprintf(stderr, "[JVS] amc sense %s\n", s == TC2_AMC_SENSE_INIT ? "Initialized" : "Uninitialized"); }
}
static void port_out(int p)
{
    const uint8_t o = (uint8_t)(A.pdr[p] | (~A.ddr[p] & port_mask[p]));
    switch (p) {
    case 2:
        A.sense_latch = (o >> 4) & 1;
        if (!A.sense_latch) set_sense(TC2_AMC_SENSE_UNINIT);
        A.out4 = (uint8_t)(((o >> 3) & 1) | ((o >> 1) & 2) | ((o << 1) & 4) | ((o << 3) & 8));   /* bitswap<4>(data, 0, 1, 2, 3) */
        break;
    case 8: A.ppg_flags = o & 3; A.unknown_out = (o >> 2) & 1; motor_log(); break;
    case 9: if (A.sense_latch) set_sense(TC2_AMC_SENSE_INIT); A.rts = (o >> 2) & 1; break;
    default: break;
    }
}
static uint8_t port_in(int p)
{
    switch (p) {
    case 2: return (uint8_t)(1 << 7 | 1 << 6 | 0 << 5 | 1 << 4 | 15);   /* clear output high; nothing behind us (sense None); sense; outputs */
    case 3: return 0xFF;                                                    /* ~bitswap(player 0 = 0) */
    case 7: return A.dsw;
    default: return 0xFF;
    }
}
static uint8_t pdr_r(int p)
{
    if (p == 6) {                                                             /* port 6 = the analogue inputs (pdr_adc_r) */
        if (A.cpu.rmw) return A.pdr[6];
        return 0x00;
    }
    const uint8_t mask = (uint8_t)(~A.ddr[p] & port_mask[p]);
    if (!mask) return A.pdr[p];
    if (p == 2 || p == 3 || p == 7) return (uint8_t)((port_in(p) & mask) | (A.pdr[p] & A.ddr[p]));
    return (uint8_t)(A.pdr[p] | mask);
}

/* ---------------------------------------------------------------- the bus */
static uint8_t io_r8(uint32_t a)
{
    if (a >= 0x01 && a <= 0x0A) return pdr_r((int)a);
    if (a >= 0x11 && a <= 0x1A) return a == 0x16 ? A.ader : A.ddr[a - 0x10];
    if (a >= 0x20 && a <= 0x27) return uart_r((int)(a - 0x20) >> 2, (int)(a & 3));
    if (a >= 0x44 && a <= 0x47) return uart_r(2, (int)(a & 3));
    switch (a) {
    case 0x28: return A.enir;
    case 0x29: return A.cpu.rmw ? 0xFF : A.eirr;
    case 0x2A: return (uint8_t)A.elvr; case 0x2B: return (uint8_t)(A.elvr >> 8);
    case 0x2C: return (uint8_t)A.adcs; case 0x2D: return (uint8_t)(A.adcs >> 8);
    case 0x2E: return (uint8_t)adcr_r(); case 0x2F: return (uint8_t)(adcr_r() >> 8);   /* MAME's 16-bit handler runs for either byte */
    case 0x30: return (uint8_t)A.ppgc; case 0x31: return (uint8_t)(A.ppgc >> 8);
    case 0x34: return (uint8_t)A.prl[0]; case 0x35: return (uint8_t)(A.prl[0] >> 8);
    case 0x36: return (uint8_t)A.prl[1]; case 0x37: return (uint8_t)(A.prl[1] >> 8);
    case 0x38: return (uint8_t)tm_csr_r(0); case 0x39: return (uint8_t)(tm_csr_r(0) >> 8);
    case 0x3A: return (uint8_t)tm_count(&A.tm[0], now()); case 0x3B: return (uint8_t)(tm_count(&A.tm[0], now()) >> 8);
    case 0x3C: return (uint8_t)tm_csr_r(1); case 0x3D: return (uint8_t)(tm_csr_r(1) >> 8);
    case 0x3E: return (uint8_t)tm_count(&A.tm[1], now()); case 0x3F: return (uint8_t)(tm_count(&A.tm[1], now()) >> 8);
    case 0x9F: return A.dirr;
    case 0xA0: return A.lpmcr & 0x26;
    case 0xA1: return A.ckscr;
    case 0xA8: { const uint8_t d = A.wdtc; A.wdtc &= (uint8_t)~(0x80 | 0x40 | 0x20 | 0x08); return (uint8_t)(d | 0x07); }
    case 0xA9: return (!A.cpu.rmw && !A.tb_flag) ? (uint8_t)(A.tbtc & ~0x08) : A.tbtc;
    default: break;
    }
    if (a >= 0x48 && a <= 0x4F) return A.cscr[a - 0x48];
    if (a >= 0xB0 && a <= 0xBF) return A.icr[a - 0xB0];
    return 0;
}
static void io_w16(uint32_t a, uint16_t v, uint16_t mask);
static int is16(uint32_t a) { return a == 0x2A || a == 0x2C || a == 0x2E || a == 0x30 || a == 0x34 || a == 0x36 || (a >= 0x38 && a <= 0x3E && !(a & 1)); }
static void io_w8(uint32_t a, uint8_t v)
{
    if (a >= 0x01 && a <= 0x0A) { A.pdr[a] = v & port_mask[a]; port_out((int)a); return; }
    if (a >= 0x11 && a <= 0x1A) { if (a == 0x16) A.ader = v; else { A.ddr[a - 0x10] = v & port_mask[a - 0x10]; port_out((int)a - 0x10); } return; }
    if (a >= 0x20 && a <= 0x27) { uart_w((int)(a - 0x20) >> 2, (int)(a & 3), v); return; }
    if (a >= 0x44 && a <= 0x47) { uart_w(2, (int)(a & 3), v); return; }
    if (is16(a & ~1u)) { io_w16(a & ~1u, (uint16_t)(v << ((a & 1) * 8)), (uint16_t)(0xFF << ((a & 1) * 8))); return; }
    switch (a) {
    case 0x28: A.enir = v; return;
    case 0x29: A.eirr &= v; return;
    case 0x51: A.ua[0].cdcr = v & 15; return;
    case 0x53: A.ua[1].cdcr = v & 15; return;
    case 0x55: A.ua[2].cdcr = v & 15; return;
    case 0x9F: A.dirr = v & 1; return;          /* the delayed interrupt (vector 0x2A) is never raised by this program */
    case 0xA0:                                   /* LPMCR: RST written 0 = a software reset, after this instruction (MAME: a synchronize, then cpu->reset()) */
        v |= 0x09;
        if (A.lpmcr != v) { A.lpmcr = v; if (!(v & 0x10)) { A.lpmcr |= 0x10; A.reset_pending = 1; cut_slice(); } }
        return;
    case 0xA1: A.ckscr = (uint8_t)((A.ckscr & ~0x37) | (v & 0x37)); return;    /* the clock: the host runs the board at 14.7456 MHz throughout */
    case 0xA4: case 0xA5: case 0xA6: case 0xA7: return;
    case 0xA8: {
        const uint8_t prev = A.wdtc;
        A.wdtc = v & (uint8_t)(A.wdtc | ~0x04);
        if (!(v & 0x04)) { A.wd_count = 0; if (prev & 0x04) { A.wt = A.wdtc & 3; } A.wd_armed = 1; tb_schedule(); }
        return; }
    case 0xA9:
        if (A.tbtc != v) {
            const int64_t t = now(); tb_rebase(t);
            A.tbtc = v;
            if (!(v & 0x04)) { A.tb_base_count = 0; A.tb_flag = 0; A.tbtc |= 0x04; }
            if (!(v & 0x08)) { A.tb_flag = 0; A.tbtc |= 0x08; }
            tb_schedule();
        }
        return;
    case 0xC8: A.aout[1] = v; return;
    default: break;
    }
    if (a >= 0x48 && a <= 0x4F) { A.cscr[a - 0x48] = v; return; }
    if (a >= 0xB0 && a <= 0xBF) { const int k = (int)a - 0xB0; A.ics[k] = (uint8_t)((v & 0xF0) >> 4); A.icr[k] = (uint8_t)((A.icr[k] & 0xF0) | (v & 0x0F)); intc_update(); return; }
}
static uint16_t io_r16(uint32_t a)
{
    switch (a) {
    case 0x2A: return A.elvr;
    case 0x2C: return A.adcs;
    case 0x2E: return adcr_r();
    case 0x30: return A.ppgc;
    case 0x34: return A.prl[0];
    case 0x36: return A.prl[1];
    case 0x38: return tm_csr_r(0);
    case 0x3A: return tm_count(&A.tm[0], now());
    case 0x3C: return tm_csr_r(1);
    case 0x3E: return tm_count(&A.tm[1], now());
    default: return (uint16_t)(io_r8(a) | io_r8(a + 1) << 8);
    }
}
static void io_w16(uint32_t a, uint16_t v, uint16_t mask)
{
    switch (a) {
    case 0x2A: A.elvr = (uint16_t)((A.elvr & ~mask) | (v & mask)); return;
    case 0x2C: adcs_w(v, mask); return;
    case 0x2E: if (mask & 0xFF00) A.adcr = (uint16_t)((A.adcr & ~0x8000) | (v & 0x8000)); return;
    case 0x30: A.ppgc = (uint16_t)((A.ppgc & ~mask) | (v & mask)); return;
    case 0x34: A.prl[0] = (uint16_t)((A.prl[0] & ~mask) | (v & mask)); return;
    case 0x36: A.prl[1] = (uint16_t)((A.prl[1] & ~mask) | (v & mask)); motor_log(); return;
    case 0x38: tm_csr_w(0, v, mask); return;
    case 0x3A: tm_rlr_w(0, v, mask); return;
    case 0x3C: tm_csr_w(1, v, mask); return;
    case 0x3E: tm_rlr_w(1, v, mask); return;
    default:
        if (is16(a)) return;
        if (mask & 0x00FF) io_w8(a, (uint8_t)v);
        if (mask & 0xFF00) io_w8(a + 1, (uint8_t)(v >> 8));
        return;
    }
}
static uint8_t bus_r8(void *u, uint32_t a)
{
    (void)u;
    if (a < 0x100) return io_r8(a);
    if (a < 0x500) return A.iram[a - 0x100];
    if (a >= 0xFC0000 && a <= 0xFCFFFF) return A.xram[a - 0xFC0000];
    if (a >= 0xFE0000) return A.rom[a - 0xFE0000];
    return 0;
}
static void bus_w8(void *u, uint32_t a, uint8_t v)
{
    (void)u;
    if (a < 0x100) { io_w8(a, v); return; }
    if (a < 0x500) { A.iram[a - 0x100] = v; return; }
    if (a >= 0xFC0000 && a <= 0xFCFFFF) { A.xram[a - 0xFC0000] = v; return; }
}
static uint16_t bus_r16(void *u, uint32_t a)
{
    (void)u;
    if (a < 0x100) return io_r16(a);
    return (uint16_t)(bus_r8(u, a) | bus_r8(u, a + 1) << 8);
}
static void bus_w16(void *u, uint32_t a, uint16_t v)
{
    (void)u;
    if (a < 0x100) { io_w16(a, v, 0xFFFF); return; }
    bus_w8(u, a, (uint8_t)v); bus_w8(u, a + 1, (uint8_t)(v >> 8));
}

/* ---------------------------------------------------------------- reset, running */
static void periph_reset(void)
{
    const int64_t t = A.cpu.cycles;
    memset(A.icr, 7, sizeof A.icr); memset(A.ics, 0, sizeof A.ics); A.enir = A.eirr = 0; A.elvr = 0; A.dirr = 0; A.irq_state = 0;
    for (int p = 1; p <= 10; p++) { const uint8_t def = p == 6 ? 0xFF : 0; if (def) A.pdr[p] = def; else if (!A.ok) A.pdr[p] = 0xFF; A.ddr[p] = def; }
    A.ader = 0xFF;
    A.adcs = 0; A.adcr &= 0x7FFF; A.adc_ch = -1; A.adc_done = -1;
    A.ppgc = 0; A.prl[0] = A.prl[1] = 0;
    for (int k = 0; k < 2; k++) { A.tm[k].tmcsr = 4; A.tm[k].start = -1; A.tm[k].uf = 0; A.tm[k].vec = (uint8_t)(0x1D + k); }
    static const uint8_t rxv[3] = { 0x27, 0x25, 0x23 }, txv[3] = { 0x18, 0x1A, 0x21 };
    for (int k = 0; k < 3; k++) { amc_uart *u = &A.ua[k]; memset(u, 0, sizeof *u); u->scr = 0x04; u->ssr = 0x08; u->cdcr = 15; u->rx_vec = rxv[k]; u->tx_vec = txv[k]; }
    A.ckscr = (uint8_t)~0x04; A.lpmcr = 0x19; A.wdtc |= 0x80 | 0x07; A.tbtc = 0x84;
    A.tb_base_cycle = t; A.tb_base_count = 0; A.tb_flag = 0; A.tb_next = -1; A.wd_armed = 0; A.wd_count = 0; A.wd_next = -1;
    A.cpu.irq_level = 7;
    for (int p = 1; p <= 10; p++) port_out(p);
}
static void amc_reset_cpu(void) { periph_reset(); f2_reset(&A.cpu); }

static int64_t next_event(void)
{
    int64_t n = -1;
#define EV(x) do { const int64_t e_ = (x); if (e_ >= 0 && (n < 0 || e_ < n)) n = e_; } while (0)
    for (int k = 0; k < 3; k++) EV(uart_next(k));
    EV(tm_next(&A.tm[0]) >= 0 && (A.tm[0].tmcsr & 0x08) ? tm_next(&A.tm[0]) : -1);
    EV(tm_next(&A.tm[1]) >= 0 && (A.tm[1].tmcsr & 0x08) ? tm_next(&A.tm[1]) : -1);
    EV(A.adc_done);
    EV(A.tb_next); EV(A.wd_next);
#undef EV
    return n;
}
static void sync_events(int64_t t)
{
    for (int k = 0; k < 2; k++) {                       /* a timer without INTE just reloads (the baud clock): keep its phase, no event */
        amc_timer *m = &A.tm[k];
        if (!(m->tmcsr & 0x08)) { if (m->start >= 0 && (m->tmcsr & 0x10) && tm_div(m)) { m->tmr = tm_count(m, t); m->start = t; } }
        else while (tm_next(m) >= 0 && tm_next(m) <= t) tm_event(k, t);
    }
    for (int k = 0; k < 3; k++) uart_event(k, t);
    adc_event(t);
    if ((A.tb_next >= 0 && A.tb_next <= t) || (A.wd_next >= 0 && A.wd_next <= t)) tb_event(t);
}

/* $TC2_AMC_TRACE=file: the CPU state at the end of every slice (24 bytes) and, every 4096 slices, a hash of both RAMs -- the translation and
 * the oracle (dev builds, $TC2_AMC=oracle) must write identical files over the same run (motoxgo/PLAN.md T4's gate) */
static void trace_slice(void)
{
    const f2mc_cpu *c = &A.cpu;
    uint8_t r[24]; memset(r, 0, sizeof r);
    memcpy(r, &c->cycles, 8);
    const uint32_t pc = (uint32_t)c->pcb << 16 | c->pc; memcpy(r + 8, &pc, 4);
    memcpy(r + 12, &c->ps, 2); memcpy(r + 14, &c->acc, 4); memcpy(r + 18, &c->ssp, 2); r[20] = c->dtb; r[21] = c->adb; r[22] = c->dpr; r[23] = c->trapped;
    fwrite(r, 1, sizeof r, A.trace);
    if ((++A.trace_n & 4095) == 0) {
        uint64_t h = 0xcbf29ce484222325ull;
        for (size_t k = 0; k < sizeof A.iram; k++) h = (h ^ A.iram[k]) * 0x100000001b3ull;
        for (size_t k = 0; k < sizeof A.xram; k++) h = (h ^ A.xram[k]) * 0x100000001b3ull;
        fwrite(&h, 1, 8, A.trace);
    }
}
void tc2_amc_run(int64_t target)
{
    if (!A.ok) return;
    while (A.cpu.cycles < target) {
        A.slice_start = A.cpu.cycles; A.slice_len = 0; A.cpu.budget = 0;
        sync_events(A.cpu.cycles);
        int64_t n = next_event();
        int64_t len = (n < 0 ? target : (n < target ? n : target)) - A.cpu.cycles;
        if (len < 1) len = 1;
        if (len > 1 << 20) len = 1 << 20;
        A.slice_start = A.cpu.cycles; A.slice_len = len; A.cpu.budget = (int32_t)len;
        if (A.cpu.trapped) A.cpu.budget = 0;
        else tc2_amc_exec(&A.cpu);
        A.cpu.cycles = A.slice_start + (A.slice_len - A.cpu.budget);
        if (A.trace) trace_slice();
        if (A.reset_pending) {                          /* the software reset (the JVS reset command does it): the CPU and its peripherals */
            A.reset_pending = 0; A.n_soft_reset++;
            if (DBG("TC2_JVSLOG")) fprintf(stderr, "[JVS] amc software reset\n");
            amc_reset_cpu(); A.wdtc |= 0x08;
        }
    }
    sync_events(A.cpu.cycles);
}

/* the JVS bus: a byte that ends at `at` (I/O board cycles) reaches UART1 */
void tc2_amc_rx(uint8_t byte, int64_t at)
{
    if (!A.ok) return;
    amc_uart *u = &A.ua[1];
    if (u->rx_n == (int)(sizeof u->rx_q)) { fprintf(stderr, "[AMC] UART1 receive queue full\n"); return; }
    if (at < A.cpu.cycles) at = A.cpu.cycles;
    int i = u->rx_n;
    while (i > 0 && u->rx_at[i - 1] > at) i--;
    memmove(u->rx_q + i + 1, u->rx_q + i, (size_t)(u->rx_n - i)); memmove(u->rx_at + i + 1, u->rx_at + i, (size_t)(u->rx_n - i) * sizeof u->rx_at[0]);
    u->rx_q[i] = byte; u->rx_at[i] = at; u->rx_n++;
}
int tc2_amc_sense(void) { return A.ok ? A.sense : TC2_AMC_SENSE_NONE; }
int tc2_amc_present(void) { return A.ok; }
/* THE HANDLEBAR MOTOR (MAME namco_amc analog output 0 = (port 8 bit 0 ? 0 : the PPG duty) | !port 8 bit 1 << 6): PPG channel 1's high time
 * as a fraction of its period, 6 bits (the PPG runs single-channel with an 8-bit prescaler: PPGC 0xA3A3, so ch1's period is
 * (low + 1 + high + 1) prescaled counts and its high time (high + 1) of them -- MAME f2mc16_ppg update(), duty >> 26), the direction port 8
 * bit 1, port 8 bit 0 = off. Analog output 1 (0x0000C8) is the board's second drive (unidentified: the seat?) and is not played */
int tc2_amc_motor_duty(void)
{
    if (!A.ok || !(A.ppgc & 0x8080) || !(A.ppgc & 0x2000)) return 0;         /* PEN / ch1 POE */
    const uint32_t lo = (A.prl[1] & 0xFF) + 1u, hi = (A.prl[1] >> 8) + 1u;
    return (int)(((uint64_t)hi << 32) / (lo + hi) >> 26);
}
uint8_t tc2_amc_output(int k) { return k == 0 ? (uint8_t)(((A.ppg_flags & 1) ? 0 : tc2_amc_motor_duty()) | !(A.ppg_flags & 2) << 6) : A.aout[1]; }
double tc2_amc_force_now(void)        /* -1..1: the duty with port 8 bit 1's sign. Measured: the bars turned to the higher A-D side give a positive
                                        * force (mean +28 of 63), the other side negative -- a pull back to centre in eng_ffb's sense */
{
    if (!A.ok || (A.ppg_flags & 1)) return 0;
    const double d = tc2_amc_motor_duty() / 63.0;
    return (A.ppg_flags & 2) ? -d : d;
}
double tc2_amc_force(void)            /* for the wheel, once a host frame: the force averaged over the time since the last call (the program
                                        * rewrites the duty and the direction several times a frame) */
{
    if (!A.ok) return 0;
    const int64_t t = A.cpu.cycles;
    A.motor_sum += A.motor_now * (double)(t - A.motor_t); A.motor_t = t;
    const double f = t > A.motor_t0 ? A.motor_sum / (double)(t - A.motor_t0) : A.motor_now;
    A.motor_sum = 0; A.motor_t0 = t;
    return f;
}

/* the program: the game's translation (tc2_game.amc_run), or -- dev builds only, $TC2_AMC=oracle -- MAME's interpreter
 * (tools/f2mc16/oracle: tc2_amc_oracle_run is linked into the dev target motoxgo_amcoracle, never into the game) */
#ifndef _WIN32
__attribute__((weak)) void tc2_amc_oracle_run(f2mc_cpu *c);
#define AMC_ORACLE tc2_amc_oracle_run
#else
#define AMC_ORACLE ((void (*)(f2mc_cpu *))0)
#endif
void (*tc2_amc_exec_hook)(f2mc_cpu *c);
void tc2_amc_exec(f2mc_cpu *c) { if (tc2_amc_exec_hook) tc2_amc_exec_hook(c); else tc2_game.amc_run(c); }
int tc2_amc_check(const uint8_t *rom, uint32_t n) { return tc2_game.amc_check && tc2_game.amc_check(rom, n); }
f2mc_cpu *tc2_amc_cpu(void) { return &A.cpu; }

void tc2_amc_trap(f2mc_cpu *c)
{
    static int said;
    if (!said++) fprintf(stderr, "[AMC] TRANSLATED PROGRAM: no translation for %02X%04X -- the AMC board stops\n", c->pcb, c->pc);
    c->trapped = 1; c->budget = 0;
}
void tc2_amc_report(void)
{
    if (!A.ok) return;
    if (A.trace) { fflush(A.trace); fprintf(stderr, "[AMC] trace: %lu slices\n", A.trace_n); }
    fprintf(stderr, "[AMC] PC %02X%04X%s, %lld cycles, sense %s, %lu bytes in, %lu out, %lu EI2OS, %lu software resets; interrupts:", A.cpu.pcb, A.cpu.pc,
            A.cpu.trapped ? " (TRAPPED)" : "", (long long)A.cpu.cycles, A.sense == TC2_AMC_SENSE_INIT ? "Initialized" : "Uninitialized", A.rx_count, A.tx_count,
            A.n_ei2os, A.n_soft_reset);
    for (int v = 0; v < 64; v++) if (A.n_irq[v]) fprintf(stderr, " %02X:%lu", v, A.n_irq[v]);
    fprintf(stderr, "\n");
}

int tc2_amc_init(const uint8_t *rom, size_t n, int64_t start_cycle, void (*tx)(uint8_t, int64_t))
{
    memset(&A, 0, sizeof A);
    if (n != sizeof A.rom) return 0;
    memcpy(A.rom, rom, n);
    if (!tc2_amc_check(A.rom, (uint32_t)n)) { fprintf(stderr, "[AMC] the AMC program ROM is not the one that was translated: no AMC board\n"); return 0; }
    A.cpu.rd8 = bus_r8; A.cpu.wr8 = bus_w8; A.cpu.rd16 = bus_r16; A.cpu.wr16 = bus_w16; A.cpu.irq_ack = irq_ack; A.cpu.u = NULL;
    A.cpu.cycles = start_cycle;
    A.tx = tx;
    A.dsw = 0x08 | 0x04 | 0x00 | 0x01;                  /* SW1: JVS interface, output test off, JVS timeout "Continue" (MAME's default), SW1:1 off */
    A.sense = TC2_AMC_SENSE_UNINIT;                     /* MAME device_jvs_interface start: Uninitialized */
    memset(A.pdr, 0xFF, sizeof A.pdr);
    amc_reset_cpu();
    A.ok = 1;
    { const char *e = getenv("TC2_AMC");
      if (e && !strcmp(e, "oracle")) {
          if (AMC_ORACLE) { tc2_amc_exec_hook = AMC_ORACLE; fprintf(stderr, "[AMC] running the ORACLE (MAME's F2MC-16 interpreter), not the translation\n"); }
          else fprintf(stderr, "[AMC] TC2_AMC=oracle: this build has no oracle (the dev target motoxgo_amcoracle has)\n");
      } }
    { const char *e = getenv("TC2_AMC_TRACE"); if (e && *e) { A.trace = fopen(e, "wb"); if (A.trace) setvbuf(A.trace, NULL, _IOFBF, 1 << 20); } }
    return 1;
}
