/*
 * Where an app's pthread is placed, from the shipped source (kernel/duneos_kernel/src/thread_place.c).
 */
#include "duneos/thread_place.h"
#include "tassert.h"

#define WIFI_PRIO     23
#define CEILING       (WIFI_PRIO - 1)

static void test_no_request_changes_nothing(void)
{
    duneos_thread_place_t p = duneos_thread_place(0, CEILING, 2);
    CHECK_INT(p.prio, 0);
    CHECK_INT(p.core, -1);
}

static void test_priority_inside_the_band_is_kept(void)
{
    CHECK_INT(duneos_thread_place(10, CEILING, 2).prio, 10);
    CHECK_INT(duneos_thread_place(CEILING, CEILING, 2).prio, CEILING);
}

static void test_never_at_or_above_the_wifi_task(void)
{
    for (int req = 0; req <= 255; req++) {
        duneos_thread_place_t p = duneos_thread_place(req, CEILING, 2);
        CHECK(p.prio < WIFI_PRIO);
    }
    CHECK_INT(duneos_thread_place(WIFI_PRIO, CEILING, 2).prio, CEILING);
    CHECK_INT(duneos_thread_place(255, CEILING, 2).prio, CEILING);
}

static void test_core_hint_on_two_cores(void)
{
    duneos_thread_place_t p = duneos_thread_place(15 | DUNEOS_SCHED_CORE(1), CEILING, 2);
    CHECK_INT(p.prio, 15);
    CHECK_INT(p.core, 1);
    CHECK_INT(duneos_thread_place(DUNEOS_SCHED_CORE(0), CEILING, 2).core, 0);
    CHECK_INT(duneos_thread_place(DUNEOS_SCHED_CORE(0), CEILING, 2).prio, 0);
}

static void test_single_core_ignores_the_core_hint(void)
{
    duneos_thread_place_t p = duneos_thread_place(15 | DUNEOS_SCHED_CORE(1), CEILING, 1);
    CHECK_INT(p.prio, 15);
    CHECK_INT(p.core, -1);
    CHECK_INT(duneos_thread_place(DUNEOS_SCHED_CORE(0), CEILING, 1).core, -1);
}

static void test_core_out_of_range_is_dropped(void)
{
    CHECK_INT(duneos_thread_place(DUNEOS_SCHED_CORE(2), CEILING, 2).core, -1);
}

static void test_negative_request_is_the_default(void)
{
    duneos_thread_place_t p = duneos_thread_place(-1, CEILING, 2);
    CHECK_INT(p.prio, 0);
    CHECK_INT(p.core, -1);
}

int main(void)
{
    test_no_request_changes_nothing();
    test_priority_inside_the_band_is_kept();
    test_never_at_or_above_the_wifi_task();
    test_core_hint_on_two_cores();
    test_single_core_ignores_the_core_hint();
    test_core_out_of_range_is_dropped();
    test_negative_request_is_the_default();
    return t_report("test_thread_place");
}
