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
    boot_guard_settle(&r);
    CHECK(r.failures == 0u);
    CHECK(!boot_guard_begin(&r, true) && r.failures == 0u);   /* a crash after an hour is no failed start */
    CHECK(!boot_guard_begin(&r, true) && r.failures == 1u);
}

/* No PC: settle() takes no word about USB, so a run of 60 s is good and nothing resets it. */
static void a_board_with_no_pc_that_ran_a_minute_is_a_good_start(void)
{
    boot_guard_record_t r = { 0 };
    for (unsigned i = 0; i < 2u * BOOT_GUARD_MAX; i++) {
        CHECK(!boot_guard_begin(&r, false));          /* each start comes after a power-up or a RESET */
        boot_guard_settle(&r);
        CHECK(r.failures == 0u && r.steady == 1u);
    }
}

static void quick_power_cycles_never_give_up(void)
{
    boot_guard_record_t r = { 0 };
    for (unsigned i = 0; i < 3u * BOOT_GUARD_MAX; i++) {
        CHECK(!boot_guard_begin(&r, false) && r.failures == 0u);   /* a power cut or RESET is no panic or watchdog */
    }
    uint32_t word = 0xA7A7A7A7u;
    CHECK(boot_guard_first_attempts(&word, true) == 0u);
    for (unsigned i = 0; i < 3u * BOOT_GUARD_MAX; i++) {
        CHECK(boot_guard_first_attempts(&word, true) == 0u);       /* RESET inside the first lines forgets them */
    }
}

static void first_lines_that_hang_give_up_but_not_a_power_up(void)
{
    uint32_t word = 0;
    CHECK(boot_guard_first_attempts(&word, true) == 0u);
    CHECK(boot_guard_first_attempts(&word, false) == 1u);          /* the watchdog ended the attempt */
    CHECK(boot_guard_first_attempts(&word, false) == 2u);
    CHECK(boot_guard_first_attempts(&word, false) >= BOOT_GUARD_MAX - 1u);
    CHECK(boot_guard_first_attempts(&word, true) == 0u);
}

int main(void)
{
    three_failed_starts_give_up_once();
    a_wanted_reset_ends_the_count();
    a_run_that_lasted_does_not_count();
    a_board_with_no_pc_that_ran_a_minute_is_a_good_start();
    quick_power_cycles_never_give_up();
    first_lines_that_hang_give_up_but_not_a_power_up();
    return t_report("test_boot_guard");
}
