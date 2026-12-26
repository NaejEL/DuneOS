/* The RP2350 half of the scheduler port, as the boot code of an image uses it (SPEC-SCHED-02). */
#ifndef DUNEOS_DSCHED_RP2350_H
#define DUNEOS_DSCHED_RP2350_H

#include <stdint.h>

/* Core 0, once, before the scheduler starts: lets MTIME count. */
void dsched_rp2350_clock_init(void);
/* Each core, before its dsched_start(): disarms its compare register and enables the timer and doorbell interrupts. */
void dsched_rp2350_core_irqs(void);
/* The two interrupt handlers the vector tables of both cores point at. */
void dsched_rp2350_timer_irq(void);
void dsched_rp2350_bell_irq(void);
/* Rings the other core's second doorbell flag, whose handler is dsched_rp2350_bell_park() (default: nothing). */
void dsched_rp2350_ring_park(void);
void dsched_rp2350_bell_park(void);
/* Core 0: runs the ROM's hand-over sequence (datasheet 5.3); 0, or -1 when core 1 does not answer. */
int dsched_rp2350_start_core1(uint32_t vector_table, uint32_t sp, uint32_t entry_thumb);

/* Where the port's lock lives (printed at start, so a lock outside main SRAM shows before the first test). */
const void *dsched_rp2350_lock_address(void);

#endif
