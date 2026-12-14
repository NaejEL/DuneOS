/*
 * kernel/duneos_kernel/src/liveness.c — BRICK-01 liveness sections, compiled from
 * the shipped source with an injected clock and an injected reboot action.
 */

#include <errno.h>
#include <stdint.h>

#include "duneos/liveness.h"
#include "tassert.h"

typedef struct {
    int         fired;
    const char *last;
} rec_t;

static void on_fire(const char *name, void *ctx)
{
    rec_t *r = ctx;
    r->fired++;
    r->last = name;
}

static void test_leave_before_deadline_never_fires(void)
{
    rec_t r = {0};
    duneos_liveness_t l;
    duneos_liveness_init(&l, on_fire, &r);

    int t = duneos_liveness_enter(&l, "sd/mount", 1000, 10000);
    CHECK(t >= 1);
    CHECK_INT(duneos_liveness_check(&l, 10999), 0);
    duneos_liveness_leave(&l, t);
    CHECK_INT(duneos_liveness_check(&l, 500000), 0);
    CHECK_INT(r.fired, 0);
}

static void test_expired_section_fires_once_and_names_itself(void)
{
    rec_t r = {0};
    duneos_liveness_t l;
    duneos_liveness_init(&l, on_fire, &r);

    duneos_liveness_enter(&l, "cdc/tx", 0, 10000);
    CHECK_INT(duneos_liveness_check(&l, 9999), 0);
    CHECK_INT(duneos_liveness_check(&l, 10000), 1);
    CHECK_STR(r.last, "cdc/tx");
    CHECK_INT(duneos_liveness_check(&l, 10500), 0);
    CHECK_INT(duneos_liveness_check(&l, 90000), 0);
    CHECK_INT(r.fired, 1);
}

static void test_concurrent_sections_are_independent(void)
{
    rec_t r = {0};
    duneos_liveness_t l;
    duneos_liveness_init(&l, on_fire, &r);

    int a = duneos_liveness_enter(&l, "sd/open", 0, 10000);
    int b = duneos_liveness_enter(&l, "msc/expose", 5000, 10000);
    CHECK(a != b);

    duneos_liveness_leave(&l, a);
    CHECK_INT(duneos_liveness_check(&l, 12000), 0);
    CHECK_INT(duneos_liveness_check(&l, 15000), 1);
    CHECK_STR(r.last, "msc/expose");
}

static void test_nested_sections_expire_on_their_own_budget(void)
{
    rec_t r = {0};
    duneos_liveness_t l;
    duneos_liveness_init(&l, on_fire, &r);

    int outer = duneos_liveness_enter(&l, "outer", 0, 20000);
    int inner = duneos_liveness_enter(&l, "inner", 1000, 2000);
    CHECK_INT(duneos_liveness_check(&l, 3000), 1);
    CHECK_STR(r.last, "inner");
    duneos_liveness_leave(&l, inner);
    CHECK_INT(duneos_liveness_check(&l, 19999), 0);
    CHECK_INT(duneos_liveness_check(&l, 20000), 1);
    CHECK_STR(r.last, "outer");
    duneos_liveness_leave(&l, outer);
    CHECK_INT(r.fired, 2);
}

static void test_two_expiring_at_once_each_fire_once(void)
{
    rec_t r = {0};
    duneos_liveness_t l;
    duneos_liveness_init(&l, on_fire, &r);

    duneos_liveness_enter(&l, "x", 0, 100);
    duneos_liveness_enter(&l, "y", 0, 100);
    CHECK_INT(duneos_liveness_check(&l, 100), 2);
    CHECK_INT(duneos_liveness_check(&l, 200), 0);
}

static void test_slot_is_reusable_and_stale_token_is_ignored(void)
{
    rec_t r = {0};
    duneos_liveness_t l;
    duneos_liveness_init(&l, on_fire, &r);

    int t = duneos_liveness_enter(&l, "first", 0, 100);
    CHECK_INT(duneos_liveness_check(&l, 100), 1);
    duneos_liveness_leave(&l, t);
    duneos_liveness_leave(&l, t);
    duneos_liveness_leave(&l, 0);
    duneos_liveness_leave(&l, -ENOSPC);
    duneos_liveness_leave(&l, DUNEOS_LIVENESS_SLOTS + 1);

    int u = duneos_liveness_enter(&l, "second", 500, 100);
    CHECK(u >= 1);
    CHECK_INT(duneos_liveness_check(&l, 599), 0);
    CHECK_INT(duneos_liveness_check(&l, 600), 1);
    CHECK_STR(r.last, "second");
}

static void test_full_table_refuses_without_blocking(void)
{
    duneos_liveness_t l;
    duneos_liveness_init(&l, NULL, NULL);

    for (int i = 0; i < DUNEOS_LIVENESS_SLOTS; i++)
        CHECK(duneos_liveness_enter(&l, "s", 0, 100) >= 1);
    CHECK_INT(duneos_liveness_enter(&l, "s", 0, 100), -ENOSPC);
    CHECK_INT(duneos_liveness_check(&l, 100), DUNEOS_LIVENESS_SLOTS);
}

static void test_clock_wrap_is_handled(void)
{
    rec_t r = {0};
    duneos_liveness_t l;
    duneos_liveness_init(&l, on_fire, &r);

    duneos_liveness_enter(&l, "wrap", UINT32_MAX - 1000u, 10000);
    CHECK_INT(duneos_liveness_check(&l, 5000), 0);
    CHECK_INT(duneos_liveness_check(&l, 9000), 1);
}

static void test_progress_rearms_past_the_initial_deadline(void)
{
    rec_t r = {0};
    duneos_liveness_t l;
    duneos_liveness_init(&l, on_fire, &r);

    int t = duneos_liveness_enter(&l, "sd/erase", 0, 1000);
    for (uint32_t now = 900; now <= 9000; now += 900) {
        CHECK_INT(duneos_liveness_check(&l, now), 0);
        duneos_liveness_progress(&l, t, now);
    }
    CHECK_INT(r.fired, 0);
    CHECK_INT(duneos_liveness_check(&l, 9000 + 999), 0);
    CHECK_INT(duneos_liveness_check(&l, 9000 + 1000), 1);
    CHECK_STR(r.last, "sd/erase");
}

static void test_progress_after_fire_does_not_rearm_or_refire(void)
{
    rec_t r = {0};
    duneos_liveness_t l;
    duneos_liveness_init(&l, on_fire, &r);

    int t = duneos_liveness_enter(&l, "late", 0, 100);
    CHECK_INT(duneos_liveness_check(&l, 100), 1);
    duneos_liveness_progress(&l, t, 150);
    CHECK_INT(duneos_liveness_check(&l, 5000), 0);
    CHECK_INT(r.fired, 1);
}

static void test_each_section_keeps_its_own_budget(void)
{
    rec_t r = {0};
    duneos_liveness_t l;
    duneos_liveness_init(&l, on_fire, &r);

    duneos_liveness_enter(&l, "short", 0, 500);
    duneos_liveness_enter(&l, "long", 0, 5000);
    CHECK_INT(duneos_liveness_check(&l, 500), 1);
    CHECK_STR(r.last, "short");
    CHECK_INT(duneos_liveness_check(&l, 4999), 0);
    CHECK_INT(duneos_liveness_check(&l, 5000), 1);
    CHECK_STR(r.last, "long");
}

static void test_leave_after_slot_reuse_leaves_the_new_section_open(void)
{
    rec_t r = {0};
    duneos_liveness_t l;
    duneos_liveness_init(&l, on_fire, &r);

    int old = duneos_liveness_enter(&l, "old", 0, 100);
    duneos_liveness_leave(&l, old);
    int fresh = duneos_liveness_enter(&l, "fresh", 0, 100);
    CHECK(fresh != old);

    duneos_liveness_leave(&l, old);
    duneos_liveness_progress(&l, old, 90);
    CHECK_INT(duneos_liveness_check(&l, 100), 1);
    CHECK_STR(r.last, "fresh");
    duneos_liveness_leave(&l, fresh);
}

int main(void)
{
    test_progress_rearms_past_the_initial_deadline();
    test_progress_after_fire_does_not_rearm_or_refire();
    test_each_section_keeps_its_own_budget();
    test_leave_after_slot_reuse_leaves_the_new_section_open();
    test_leave_before_deadline_never_fires();
    test_expired_section_fires_once_and_names_itself();
    test_concurrent_sections_are_independent();
    test_nested_sections_expire_on_their_own_budget();
    test_two_expiring_at_once_each_fire_once();
    test_slot_is_reusable_and_stale_token_is_ignored();
    test_full_table_refuses_without_blocking();
    test_clock_wrap_is_handled();
    return t_report("test_liveness");
}
