/* tc2_amc.h -- the Motocross Go! AMC board on the System 23 host (src/tc2_amc.c): a second JVS board behind the ASCA-3 */
#ifndef TC2_AMC_H
#define TC2_AMC_H
#include <stdint.h>
#include <stddef.h>
#include "f2mc_cpu.h"

enum { TC2_AMC_SENSE_NONE, TC2_AMC_SENSE_UNINIT, TC2_AMC_SENSE_INIT };   /* its JVS sense, as the ASCA-3 in front of it sees it */

/* rom: mg1prog0a.3a (128 KB); start_cycle: the I/O board clock now; tx: a byte the AMC puts on the JVS bus, ending at `at` (I/O cycles) */
int tc2_amc_init(const uint8_t *rom, size_t n, int64_t start_cycle, void (*tx)(uint8_t byte, int64_t at));
void tc2_amc_run(int64_t target);             /* run to that I/O-board cycle */
void tc2_amc_rx(uint8_t byte, int64_t at);    /* a byte on the JVS bus ending at `at` */
int tc2_amc_sense(void);
int tc2_amc_present(void);
uint8_t tc2_amc_output(int k);
double tc2_amc_force(void);                   /* the handlebar motor for a force-feedback wheel, -1..1 */
int tc2_amc_motor_duty(void);                /* 0: the motor (PPG duty / flags), 1: analog output 1 */
void tc2_amc_report(void);
void tc2_amc_trap(f2mc_cpu *c);
void tc2_amc_exec(f2mc_cpu *c);
int tc2_amc_check(const uint8_t *rom, uint32_t n);
f2mc_cpu *tc2_amc_cpu(void);
extern void (*tc2_amc_exec_hook)(f2mc_cpu *c);   /* dev builds: run an oracle instead of the translation */
#endif
