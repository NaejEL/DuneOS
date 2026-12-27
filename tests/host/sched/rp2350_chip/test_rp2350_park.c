/*
 * test_rp2350_park.c — arch/rp2350/kernel/rp2350_park.c on the PC: whatever the other core does, the wait for it ends,
 * with this core's interrupts masked for one short request at a time.
 */
#include <setjmp.h>
#include <stdbool.h>
#include <string.h>

#include "tassert.h"

#include "../../../../arch/rp2350/kernel/rp2350_park.c"

#define NEVER UINT64_MAX

static uint64_t    s_now, s_masked_since, s_longest_mask, s_rung;
static uint64_t    s_answers_after;      /* microseconds after a request, NEVER for a lost core */
static unsigned    s_ignored;            /* requests it does not answer first: it waits, masked, for this core */
static unsigned    s_yields;
static const char *s_panic;
static jmp_buf     s_end;

unsigned fake_irq_off_depth;           /* this core's interrupts, in the stand-in of duneos/dsched_port_arch.h */
unsigned fake_sio_core;

uint64_t dsched_port_now_us(void)
{
    s_now++;
    CHECK(fake_irq_off_depth == 1u);
    s_longest_mask = s_now - s_masked_since > s_longest_mask ? s_now - s_masked_since : s_longest_mask;
    if (s_state == ASKED && s_answers_after != NEVER && s_ignored == 0u && s_now >= s_rung + s_answers_after) {
        s_state = PARKED;
    }
    return s_now;
}

void dsched_rp2350_ring_park(void)
{
    s_rung = s_now;
}

void dsched_yield(void)
{
    CHECK(fake_irq_off_depth == 0u);
    CHECK(s_state == RUN);               /* the request is withdrawn before this core switches */
    s_yields++;
    s_masked_since = s_now;
    if (s_ignored != 0u) {
        s_ignored--;
    }
}

void dsched_port_panic(const char *text)
{
    CHECK(fake_irq_off_depth == 0u);
    CHECK(s_state == RUN);
    s_panic = text;
    longjmp(s_end, 1);
}

static bool park(uint64_t answers_after, unsigned ignored)
{
    s_now = s_longest_mask = s_masked_since = 0;
    s_yields = 0;
    s_panic = NULL;
    s_answers_after = answers_after;
    s_ignored = ignored;
    if (setjmp(s_end) != 0) {
        return false;
    }
    const dsched_irq_t irq = rp2350_park_other_core();
    CHECK(fake_irq_off_depth == 1u);
    rp2350_release_other_core(irq);
    CHECK(fake_irq_off_depth == 0u && s_state == RUN);
    return true;
}

int main(void)
{
    CHECK(park(NEVER, 0) && s_now == 0);                    /* core 1 has not started: nobody to wait for */

    rp2350_park_join();
    CHECK(park(5, 0) && s_yields == 0);
    CHECK(park(5, 3) && s_yields == 3);

    CHECK(!park(NEVER, 0));
    CHECK(s_panic != NULL && strcmp(s_panic, "flash: the other core does not answer") == 0);
    CHECK(s_now >= ASK_TOTAL_US && s_now < ASK_TOTAL_US + ASK_TOTAL_US / 10u);
    CHECK(s_longest_mask <= ASK_US + 5u);
    return t_report("test_rp2350_park");
}
