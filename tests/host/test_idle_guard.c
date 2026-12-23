/*
 * kernel/duneos_kernel/src/idle_guard.c — when an I/O boundary must block so that
 * IDLE0 runs, compiled from the shipped source with a fake clock.
 */

#include <stdint.h>

#include "duneos/idle_guard.h"
#include "tassert.h"

#define WDT_MS 5000u

/* A task doing work every step_ms; a block it is asked for lets IDLE0 run when
 * idle_runs_on_block is set. */
static void run_chain(uint32_t span_ms, uint32_t step_ms, int idle_runs_on_block,
                      uint32_t *longest_gap_ms, int *asks, uint32_t *shortest_block)
{
    duneos_idle_guard_t g;
    duneos_idle_guard_init(&g, 0);
    uint32_t last_idle = 0, gap = 0;
    *asks = 0;
    *shortest_block = UINT32_MAX;
    for (uint32_t now = 0; now <= span_ms; now += step_ms) {
        uint32_t block = duneos_idle_guard_ask(&g, now);
        if (now - last_idle > gap) gap = now - last_idle;
        if (block) {
            (*asks)++;
            if (block < *shortest_block) *shortest_block = block;
            if (idle_runs_on_block) {
                duneos_idle_guard_note_idle(&g, now + block);
                last_idle = now + block;
            }
        }
    }
    *longest_gap_ms = gap;
}

static void test_work_without_a_block_is_asked_to_block_within_the_bound(void)
{
    uint32_t gap = 0, shortest = 0;
    int asks = 0;
    run_chain(60000, 7, 1, &gap, &asks, &shortest);
    CHECK(gap <= DUNEOS_IDLE_GUARD_BOUND_MS + 7 + DUNEOS_IDLE_GUARD_BLOCK_MS);
    CHECK(gap < WDT_MS);
    CHECK(asks >= 59);
    CHECK(shortest >= 1);
}

static void test_the_ask_is_at_least_one_tick(void)
{
    duneos_idle_guard_t g;
    duneos_idle_guard_init(&g, 0);
    CHECK_INT(duneos_idle_guard_ask(&g, DUNEOS_IDLE_GUARD_BOUND_MS - 1), 0);
    CHECK(duneos_idle_guard_ask(&g, DUNEOS_IDLE_GUARD_BOUND_MS) >= 1);
}

static void test_a_system_that_idles_within_the_bound_is_never_asked(void)
{
    duneos_idle_guard_t g;
    duneos_idle_guard_init(&g, 0);
    int asks = 0;
    for (uint32_t now = 0; now < 120000; now += 3) {
        if (now % (DUNEOS_IDLE_GUARD_BOUND_MS - 100) == 0) duneos_idle_guard_note_idle(&g, now);
        if (duneos_idle_guard_ask(&g, now)) asks++;
    }
    CHECK_INT(asks, 0);
}

static void test_no_idle_at_all_asks_once_per_bound_not_on_every_call(void)
{
    uint32_t gap = 0, shortest = 0;
    int asks = 0;
    run_chain(10000, 1, 0, &gap, &asks, &shortest);
    CHECK_INT(asks, 10);
}

static void test_the_clock_wrapping_does_not_ask_early(void)
{
    duneos_idle_guard_t g;
    duneos_idle_guard_init(&g, 0xFFFFFF00u);
    CHECK_INT(duneos_idle_guard_ask(&g, 0xFFFFFF00u + 500u), 0);
    CHECK(duneos_idle_guard_ask(&g, 0xFFFFFF00u + DUNEOS_IDLE_GUARD_BOUND_MS) >= 1);
}

int main(void)
{
    test_work_without_a_block_is_asked_to_block_within_the_bound();
    test_the_ask_is_at_least_one_tick();
    test_a_system_that_idles_within_the_bound_is_never_asked();
    test_no_idle_at_all_asks_once_per_bound_not_on_every_call();
    test_the_clock_wrapping_does_not_ask_early();
    return t_report("test_idle_guard");
}
