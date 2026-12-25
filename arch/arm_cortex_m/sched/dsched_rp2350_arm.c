/*
 * dsched_rp2350_arm.c — what the RP2350 half of the scheduler port needs of the Cortex-M33 (SPEC-SCHED-02): the
 * interrupt priority, the event instruction, and the vector-table entries of the port. The tables belong to
 * platform/pico_sdk (arm_vectors.c), which leaves PendSV and the interrupts to the port.
 */
#include <stdint.h>

#include "dsched_armv8m.h"
#include "dsched_rp2350.h"
#include "rp2350_sio.h"

typedef void (*dsched_vector_t)(void);

void dsched_arch_irq_enable(unsigned irq)
{
    dsched_arm_irq_enable(irq, DSCHED_ARM_PRIO_IRQ);
}

void dsched_arch_send_event(void)
{
    __asm__ volatile("sev");
}

/* Writes the entries of this port into a vector table of ARM_VECTOR_COUNT words (core 0's or core 1's). */
void dsched_rp2350_install_vectors(dsched_vector_t *table)
{
    table[14] = PendSV_Handler;
    table[16u + RP2350_IRQ_SIO_BELL] = dsched_rp2350_bell_irq;
    table[16u + RP2350_IRQ_SIO_MTIMECMP] = dsched_rp2350_timer_irq;
}
