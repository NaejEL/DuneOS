#include "rp2350_park.h"

#include <stdbool.h>
#include <stdint.h>

#include "dsched_rp2350.h"
#include "duneos/dsched.h"

#define ASK_US       200u          /* interrupts are masked meanwhile: it stays short */
#define ASK_TOTAL_US 3000000u

enum { RUN, ASKED, PARKED };

static volatile uint32_t s_state;
static volatile bool     s_two;

void rp2350_park_join(void)
{
    s_two = true;
}

/* From the doorbell interrupt of the asked core, interrupts masked. Nothing here is in flash. */
RP2350_IN_RAM void dsched_rp2350_bell_park(void)
{
    uint32_t asked = ASKED;
    if (!__atomic_compare_exchange_n(&s_state, &asked, PARKED, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return;
    while (__atomic_load_n(&s_state, __ATOMIC_ACQUIRE) == PARKED) {
    }
}

/* The other core may be spinning, masked, for this one to take an interrupt: a request it does not answer soon is
 * withdrawn and made again with interrupts open in between. After three seconds of asking that core is lost: to go on
 * would make the flash unreadable under it. */
dsched_irq_t rp2350_park_other_core(void)
{
    for (uint32_t asked_us = ASK_US; ; asked_us += ASK_US) {
        dsched_irq_t irq = dsched_port_irq_off();
        if (!s_two) return irq;
        __atomic_store_n(&s_state, ASKED, __ATOMIC_RELEASE);
        dsched_rp2350_ring_park();
        uint64_t end = dsched_port_now_us() + ASK_US;
        while (dsched_port_now_us() < end)
            if (__atomic_load_n(&s_state, __ATOMIC_ACQUIRE) == PARKED) return irq;
        uint32_t asked = ASKED;
        if (!__atomic_compare_exchange_n(&s_state, &asked, RUN, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return irq;
        dsched_port_irq_restore(irq);
        if (asked_us >= ASK_TOTAL_US) dsched_port_panic("flash: the other core does not answer");
        dsched_yield();
    }
}

void rp2350_release_other_core(dsched_irq_t irq)
{
    __atomic_store_n(&s_state, RUN, __ATOMIC_RELEASE);
    dsched_port_irq_restore(irq);
}
