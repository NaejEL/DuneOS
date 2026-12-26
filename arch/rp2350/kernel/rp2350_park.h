#pragma once
/* The other core held still in RAM, interrupts masked, while this one makes the flash unreadable. */
#include "duneos/dsched_port.h"

/* Code and constants that must be reachable while the flash is not. */
#define RP2350_IN_RAM __attribute__((noinline, section(".ramtext")))

/* Task context, no scheduler lock and no spin lock held. Masks this core's interrupts and returns once the other core
 * waits (at once when it has not started). */
dsched_irq_t rp2350_park_other_core(void);
void         rp2350_release_other_core(dsched_irq_t irq);

/* The other core takes part from now on; called on it once its interrupts are set up. */
void rp2350_park_join(void);
