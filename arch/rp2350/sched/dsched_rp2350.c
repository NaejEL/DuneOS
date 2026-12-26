/*
 * dsched_rp2350.c — the RP2350's half of the scheduler port that does not depend on the instruction set
 * (SPEC-SCHED-02, ADR 088): the clock, the one-shot timer of each core, the directed interrupt, and the start of
 * core 1. Pure C over the SIO registers of rp2350_sio.h; the interrupt priorities and the vector tables are the
 * instruction set's (dsched_arch_irq_enable, below).
 *
 *   clock      MTIME at 1 microsecond, 64 bits, read high-low-high so a carry between the halves cannot tear it
 *   timer      this core's MTIMECMP; past deadline = interrupt at once; UINT64_MAX = disarmed (all ones)
 *   directed   DOORBELL_OUT_SET raises the opposite core's SIO_IRQ_BELL; the handler clears the flags first, then
 *   interrupt  calls the core, so a ring that arrives during the handler is answered by another call
 */
#include <stdint.h>

#include "duneos/dsched.h"
#include "rp2350_sio.h"
#include "dsched_rp2350.h"

/* Provided by the instruction set: enables IRQ `irq` of this core at the one priority of the port. */
void dsched_arch_irq_enable(unsigned irq);
/* Provided by the instruction set: wakes a core that waits for an event (Arm SEV). */
void dsched_arch_send_event(void);

uint64_t dsched_port_now_us(void)
{
    uint32_t hi = RP2350_SIO(SIO_MTIMEH);
    for (;;) {
        uint32_t lo = RP2350_SIO(SIO_MTIME);
        uint32_t hi2 = RP2350_SIO(SIO_MTIMEH);
        if (hi2 == hi) {
            return ((uint64_t)hi << 32) | lo;
        }
        hi = hi2;
    }
}

/* The compare register may only be written so that the combined value never falls below both the old and the new
 * one for an instant, or a spurious interrupt fires: all ones to the low half, then the high half, then the low
 * half (datasheet 3.1.8). */
static void cmp_write(uint64_t value)
{
    RP2350_SIO(SIO_MTIMECMP) = 0xFFFFFFFFu;
    RP2350_SIO(SIO_MTIMECMPH) = (uint32_t)(value >> 32);
    RP2350_SIO(SIO_MTIMECMP) = (uint32_t)value;
}

static volatile uint64_t g_deadline[DSCHED_NUM_CORES];

void dsched_port_timer_arm(uint64_t deadline_us)
{
    dsched_irq_t s = dsched_port_irq_off();
    g_deadline[dsched_port_core_id()] = deadline_us;
    cmp_write(deadline_us);
    dsched_port_irq_restore(s);
}

void dsched_rp2350_timer_irq(void)
{
    unsigned c = dsched_port_core_id();
    uint64_t deadline = g_deadline[c];
    /* The interrupt is latched when MTIME reaches the compare value: one that was re-armed further away, or disarmed,
     * before it was taken arrives here with nothing due. */
    if (deadline == UINT64_MAX || dsched_port_now_us() < deadline) {
        return;
    }
    g_deadline[c] = UINT64_MAX;
    cmp_write(UINT64_MAX);
    dsched_irq_t s = dsched_port_irq_off();
    dsched_on_timer();
    dsched_port_irq_restore(s);
}

void dsched_port_ipi(unsigned core)
{
    /* What the caller wrote before ringing is visible to the other core before its interrupt can arrive. */
    RP2350_SIO_FENCE();
    if (core == dsched_port_core_id()) {
        RP2350_SIO(SIO_DOORBELL_IN_SET) = 1u;
    } else {
        RP2350_SIO(SIO_DOORBELL_OUT_SET) = 1u;
    }
}

/* The second doorbell flag is the kernel's, to hold this core still during a flash write (arch/rp2350/kernel). */
#define BELL_PARK 2u

__attribute__((weak)) void dsched_rp2350_bell_park(void)
{
}

void dsched_rp2350_ring_park(void)
{
    RP2350_SIO_FENCE();
    RP2350_SIO(SIO_DOORBELL_OUT_SET) = BELL_PARK;
}

void dsched_rp2350_bell_irq(void)
{
    uint32_t flags = RP2350_SIO(SIO_DOORBELL_IN_CLR);
    RP2350_SIO(SIO_DOORBELL_IN_CLR) = flags;
    RP2350_SIO_FENCE();
    if (flags & BELL_PARK) {
        dsched_rp2350_bell_park();
    }
    dsched_irq_t s = dsched_port_irq_off();
    dsched_on_ipi();
    dsched_port_irq_restore(s);
}

void dsched_rp2350_clock_init(void)
{
    RP2350_SIO(SIO_MTIME_CTRL) = (RP2350_SIO(SIO_MTIME_CTRL) | SIO_MTIME_CTRL_EN);
}

void dsched_rp2350_core_irqs(void)
{
    cmp_write(UINT64_MAX);
    dsched_arch_irq_enable(RP2350_IRQ_SIO_MTIMECMP);
    dsched_arch_irq_enable(RP2350_IRQ_SIO_BELL);
}

/* Datasheet 5.3: core 0 and core 1 walk a state machine over the FIFOs; every value is echoed, and a wrong echo starts
 * the sequence again. Each wait is bounded in time (MTIME, 1 us) so that a core that never answers is an error the
 * image can print before the watchdog fires. */
#define CORE1_WAIT_US 100000u

static int fifo_wait(uint32_t mask)
{
    uint64_t end = dsched_port_now_us() + CORE1_WAIT_US;
    while (!(RP2350_SIO(SIO_FIFO_ST) & mask)) {
        if (dsched_port_now_us() > end) {
            return -1;
        }
    }
    return 0;
}

int dsched_rp2350_start_core1(uint32_t vector_table, uint32_t sp, uint32_t entry_thumb)
{
    const uint32_t seq[6] = { 0u, 0u, 1u, vector_table, sp, entry_thumb };
    unsigned i = 0u;
    unsigned restarts = 0u;
    while (i < 6u) {
        uint32_t cmd = seq[i];
        if (cmd == 0u) {
            while (RP2350_SIO(SIO_FIFO_ST) & SIO_FIFO_VLD) {
                (void)RP2350_SIO(SIO_FIFO_RD);
            }
            dsched_arch_send_event();
        }
        if (fifo_wait(SIO_FIFO_RDY) != 0) {
            return -1;
        }
        RP2350_SIO(SIO_FIFO_WR) = cmd;
        dsched_arch_send_event();
        if (fifo_wait(SIO_FIFO_VLD) != 0) {
            return -1;
        }
        uint32_t reply = RP2350_SIO(SIO_FIFO_RD);
        if (reply == cmd) {
            i++;
        } else {
            i = 0u;
            if (++restarts > 16u) {
                return -1;
            }
        }
    }
    return 0;
}
