/*
 * dsched_ticket_lock.c — the scheduler lock of the dual-core ports: a ticket lock written with C11 atomics, so
 * the compiler picks the architecture's own exclusive or atomic instructions (ADR 088). Fair between cores:
 * a core that waits is served in turn. It is called with interrupts masked, never nested, and never held
 * across a call that waits.
 *
 * The two counters sit alone in a 16-byte granule, which is the reservation granule of the RP2350's global
 * exclusive monitor (datasheet 2.1.6): a store by another bus master to the same granule would break a
 * core's exclusive sequence. The owner word, written by the holder only to catch a double take, sits in a
 * granule of its own.
 */
#include <stdatomic.h>
#include <stdint.h>

#include "duneos/dsched.h"

#if DSCHED_NUM_CORES > 1

typedef struct {
    _Atomic uint32_t next;
    _Atomic uint32_t serving;
    uint32_t         reserved[2];
} dsched_lock_t;

static dsched_lock_t g_lock __attribute__((aligned(16)));
static struct {
    volatile uint32_t owner_plus1;
    uint32_t          reserved[3];
} g_lock_owner __attribute__((aligned(16)));

_Static_assert(sizeof(dsched_lock_t) == 16u, "the lock fills one 16-byte granule");
_Static_assert(sizeof(g_lock_owner) == 16u, "the owner word fills one 16-byte granule");

void dsched_port_lock(void)
{
    uint32_t me = dsched_port_core_id() + 1u;
    if (g_lock_owner.owner_plus1 == me) {
        dsched_port_panic("scheduler lock taken twice by one core");
    }
    uint32_t ticket = atomic_fetch_add_explicit(&g_lock.next, 1u, memory_order_relaxed);
    while (atomic_load_explicit(&g_lock.serving, memory_order_acquire) != ticket) {
        atomic_signal_fence(memory_order_seq_cst);
    }
    g_lock_owner.owner_plus1 = me;
}

void dsched_port_unlock(void)
{
    if (g_lock_owner.owner_plus1 != dsched_port_core_id() + 1u) {
        dsched_port_panic("scheduler lock released by a core that does not hold it");
    }
    g_lock_owner.owner_plus1 = 0u;
    uint32_t next = atomic_load_explicit(&g_lock.serving, memory_order_relaxed) + 1u;
    atomic_store_explicit(&g_lock.serving, next, memory_order_release);
}

/* For a fault report: the next ticket, the one served, and the core that holds the lock plus one. */
void dsched_port_lock_state(uint32_t out[3])
{
    out[0] = atomic_load_explicit(&g_lock.next, memory_order_relaxed);
    out[1] = atomic_load_explicit(&g_lock.serving, memory_order_relaxed);
    out[2] = g_lock_owner.owner_plus1;
}

/* For the start-up print of an image: the lock must sit in main SRAM, 16-byte aligned (ADR 088). */
const void *dsched_rp2350_lock_address(void)
{
    return &g_lock;
}

#endif
