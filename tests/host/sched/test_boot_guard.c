/* test_boot_guard.c — the rule that sends a kernel that does not start to the ROM's download mode. */
#include <string.h>

#include "boot_guard.h"
#include "tassert.h"

static void three_failed_starts_give_up_once(void)
{
    boot_guard_record_t r;
    memset(&r, 0xA7, sizeof r);                      /* after a power-up: noise */
    CHECK(!boot_guard_begin(&r, true) && r.failures == 0u);
    CHECK(!boot_guard_begin(&r, true) && r.failures == 1u);
    CHECK(!boot_guard_begin(&r, true) && r.failures == 2u);
    CHECK(boot_guard_begin(&r, true));
    CHECK(!boot_guard_begin(&r, true) && r.failures == 1u);   /* the image flashed meanwhile starts afresh */
}

static void a_wanted_reset_ends_the_count(void)
{
    boot_guard_record_t r = { 0 };
    boot_guard_begin(&r, false);
    boot_guard_begin(&r, true);
    boot_guard_begin(&r, true);
    CHECK(r.failures == 2u);
    CHECK(!boot_guard_begin(&r, false) && r.failures == 0u);
}

static void a_run_that_lasted_does_not_count(void)
{
    boot_guard_record_t r = { 0 };
    boot_guard_begin(&r, false);
    boot_guard_begin(&r, true);
    boot_guard_begin(&r, true);
    CHECK(boot_guard_settle(&r, true) && r.failures == 0u);
    CHECK(!boot_guard_begin(&r, true) && r.failures == 0u);   /* a crash after an hour is no failed start */
    CHECK(!boot_guard_begin(&r, true) && r.failures == 1u);
}

static void a_run_nobody_can_reach_counts(void)
{
    boot_guard_record_t r = { 0 };
    boot_guard_begin(&r, false);
    for (unsigned i = 1; i < BOOT_GUARD_MAX; i++) {
        CHECK(!boot_guard_settle(&r, false));
        CHECK(!boot_guard_begin(&r, true));
    }
    CHECK(!boot_guard_settle(&r, false) && boot_guard_begin(&r, true));
}

int main(void)
{
    three_failed_starts_give_up_once();
    a_wanted_reset_ends_the_count();
    a_run_that_lasted_does_not_count();
    a_run_nobody_can_reach_counts();
    return t_report("test_boot_guard");
}
