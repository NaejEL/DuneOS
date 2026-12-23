/*
 * kernel/duneos_kernel/src/power/pm_lock.c and pm_suspend.c, compiled from the
 * shipped sources: the wake-lock accounting and the deep-sleep decisions of
 * ADR 067.
 */

#include <errno.h>
#include <stdint.h>
#include <string.h>

#include "duneos/pm_lock.h"
#include "duneos/pm_suspend.h"
#include "power_msg.h"
#include "tassert.h"

static void case_acquire_twice_counts_once(void)
{
    pm_lock_t l;
    pm_lock_init(&l);
    int h = pm_lock_open(&l, "a");
    CHECK(h >= 0);
    CHECK_INT(pm_lock_acquire(&l, h, PM_LOCK_CPU), 0);
    CHECK_INT(pm_lock_acquire(&l, h, PM_LOCK_CPU), 0);
    CHECK_INT(pm_lock_count(&l, PM_LOCK_CPU), 1);
    CHECK_INT(pm_lock_release(&l, h, PM_LOCK_CPU), 0);
    CHECK_INT(pm_lock_count(&l, PM_LOCK_CPU), 0);
}

static void case_release_of_a_type_not_held_is_a_noop(void)
{
    pm_lock_t l;
    pm_lock_init(&l);
    int a = pm_lock_open(&l, "a");
    int b = pm_lock_open(&l, "b");
    pm_lock_acquire(&l, b, PM_LOCK_DISPLAY);
    CHECK_INT(pm_lock_release(&l, a, PM_LOCK_DISPLAY), 0);
    CHECK_INT(pm_lock_release(&l, a, PM_LOCK_CPU), 0);
    CHECK_INT(pm_lock_count(&l, PM_LOCK_DISPLAY), 1);
    CHECK_INT(pm_lock_count(&l, PM_LOCK_CPU), 0);
    CHECK_INT(pm_lock_release(&l, a, PM_LOCK_CPU | PM_LOCK_DISPLAY), 0);
    CHECK_INT(pm_lock_count(&l, PM_LOCK_DISPLAY), 1);
}

static void case_counts_never_go_negative(void)
{
    pm_lock_t l;
    pm_lock_init(&l);
    int h = pm_lock_open(&l, "a");
    for (int i = 0; i < 5; i++) {
        pm_lock_release(&l, h, PM_LOCK_CPU | PM_LOCK_DISPLAY);
        CHECK_INT(pm_lock_count(&l, PM_LOCK_CPU), 0);
        CHECK_INT(pm_lock_count(&l, PM_LOCK_DISPLAY), 0);
    }
    CHECK_INT(pm_lock_close(&l, h), 0);
    CHECK_INT(pm_lock_close(&l, h), -EBADF);
    CHECK_INT(pm_lock_count(&l, PM_LOCK_CPU), 0);
}

static void case_close_releases_every_type(void)
{
    pm_lock_t l;
    pm_lock_init(&l);
    int a = pm_lock_open(&l, "a");
    int b = pm_lock_open(&l, "b");
    pm_lock_acquire(&l, a, PM_LOCK_CPU | PM_LOCK_DISPLAY);
    pm_lock_acquire(&l, b, PM_LOCK_CPU);
    CHECK_INT(pm_lock_count(&l, PM_LOCK_CPU), 2);
    CHECK_INT(pm_lock_count(&l, PM_LOCK_DISPLAY), 1);
    CHECK_INT(pm_lock_close(&l, a), 0);
    CHECK_INT(pm_lock_count(&l, PM_LOCK_CPU), 1);
    CHECK_INT(pm_lock_count(&l, PM_LOCK_DISPLAY), 0);
    int c = pm_lock_open(&l, "c");
    CHECK_INT(c, a);
    CHECK_INT(pm_lock_release(&l, c, PM_LOCK_CPU), 0);
    CHECK_INT(pm_lock_count(&l, PM_LOCK_CPU), 1);
}

static void case_bad_masks_and_handles(void)
{
    pm_lock_t l;
    pm_lock_init(&l);
    int h = pm_lock_open(&l, "a");
    CHECK_INT(pm_lock_acquire(&l, h, 0), -EINVAL);
    CHECK_INT(pm_lock_acquire(&l, h, 1u << 2), -EINVAL);
    CHECK_INT(pm_lock_acquire(&l, h, PM_LOCK_CPU | (1u << 31)), -EINVAL);
    CHECK_INT(pm_lock_release(&l, h, 1u << 5), -EINVAL);
    CHECK_INT(pm_lock_count(&l, PM_LOCK_CPU), 0);
    CHECK_INT(pm_lock_acquire(&l, -1, PM_LOCK_CPU), -EBADF);
    CHECK_INT(pm_lock_acquire(&l, PM_HOLDERS_MAX, PM_LOCK_CPU), -EBADF);
    CHECK_INT(pm_lock_acquire(&l, h + 1, PM_LOCK_CPU), -EBADF);
    CHECK_INT(pm_lock_count(&l, 1u << 4), 0);
}

static void case_table_full_and_reuse(void)
{
    pm_lock_t l;
    pm_lock_init(&l);
    for (int i = 0; i < PM_HOLDERS_MAX; i++)
        CHECK_INT(pm_lock_open(&l, "x"), i);
    CHECK_INT(pm_lock_open(&l, "x"), -EMFILE);
    pm_lock_close(&l, 3);
    CHECK_INT(pm_lock_open(&l, "y"), 3);
}

static void case_report_names_the_holders(void)
{
    pm_lock_t l;
    pm_lock_init(&l);
    int a = pm_lock_open(&l, "dsp");
    int idle = pm_lock_open(&l, "idle");
    int b = pm_lock_open(&l, "a-very-long-holder-name-indeed");
    pm_lock_acquire(&l, a, PM_LOCK_CPU);
    pm_lock_acquire(&l, b, PM_LOCK_DISPLAY);
    (void)idle;
    pm_holder_t out[4];
    CHECK_INT(pm_lock_report(&l, out, 4), 2);
    CHECK_STR(out[0].name, "dsp");
    CHECK_INT(out[0].mask, PM_LOCK_CPU);
    CHECK_INT(strlen(out[1].name), PM_HOLDER_NAME_MAX - 1);
    CHECK_INT(out[1].mask, PM_LOCK_DISPLAY);
    CHECK_INT(pm_lock_report(&l, out, 1), 2);
    CHECK_INT(pm_lock_report(&l, out, 0), 2);
}

static void case_thousand_cycles_from_eight_holders_end_at_zero(void)
{
    pm_lock_t l;
    pm_lock_init(&l);
    int h[8];
    for (int i = 0; i < 8; i++)
        h[i] = pm_lock_open(&l, "h");
    uint32_t seed = 12345;
    for (int n = 0; n < 1000; n++) {
        seed = seed * 1664525u + 1013904223u;
        int who = (int)((seed >> 16) % 8);
        uint32_t mask = 1u + ((seed >> 8) % 3u);
        CHECK_INT(pm_lock_acquire(&l, h[who], mask), 0);
        CHECK(pm_lock_count(&l, PM_LOCK_CPU) <= 8);
        CHECK(pm_lock_count(&l, PM_LOCK_DISPLAY) <= 8);
        CHECK_INT(pm_lock_release(&l, h[who], mask), 0);
    }
    CHECK_INT(pm_lock_count(&l, PM_LOCK_CPU), 0);
    CHECK_INT(pm_lock_count(&l, PM_LOCK_DISPLAY), 0);
    for (int i = 0; i < 8; i++)
        pm_lock_close(&l, h[i]);
    CHECK_INT(pm_lock_count(&l, PM_LOCK_CPU), 0);
}

static void case_suspend_decision(void)
{
    CHECK_INT(pm_suspend_decide(false, 0, 0, 0), -ENOTSUP);
    CHECK_INT(pm_suspend_decide(false, 3, PM_SUSPEND_FORCE, 30), -ENOTSUP);
    CHECK_INT(pm_suspend_decide(true, 0, 0, 0), 0);
    CHECK_INT(pm_suspend_decide(true, 1, 0, 0), -EBUSY);
    CHECK_INT(pm_suspend_decide(true, 2, 0, 60), -EBUSY);
    CHECK_INT(pm_suspend_decide(true, 1, PM_SUSPEND_FORCE, 0), 0);
    CHECK_INT(pm_suspend_decide(true, 0, 0, PM_SUSPEND_TIMER_MAX_S), 0);
    CHECK_INT(pm_suspend_decide(true, 0, 0, PM_SUSPEND_TIMER_MAX_S + 1), -EINVAL);
    CHECK_INT(pm_suspend_decide(true, 1, PM_SUSPEND_FORCE, PM_SUSPEND_TIMER_MAX_S + 1), -EINVAL);
    CHECK_INT(pm_suspend_decide(true, 0, 0x2, 0), -EINVAL);
    CHECK_INT(pm_suspend_decide(true, 0, PM_SUSPEND_FORCE | 0x80, 0), -EINVAL);
}

static void case_the_recovery_check_is_skipped_for_a_deep_sleep_wake_only(void)
{
    CHECK(pm_recovery_check_skipped(DUNEOS_RESET_DEEP_SLEEP));
    CHECK(!pm_recovery_check_skipped(DUNEOS_RESET_OTHER));
    CHECK(!pm_recovery_check_skipped(DUNEOS_RESET_TASK_WDT));
    CHECK(!pm_recovery_check_skipped(DUNEOS_RESET_INT_WDT));
    CHECK(!pm_recovery_check_skipped(DUNEOS_RESET_PANIC));
}

static void case_boot_wake_status(void)
{
    CHECK_INT(pm_boot_wake(DUNEOS_RESET_OTHER, DUNEOS_SLEEP_WAKE_PIN), PM_WAKE_NONE);
    CHECK_INT(pm_boot_wake(DUNEOS_RESET_PANIC, DUNEOS_SLEEP_WAKE_NONE), PM_WAKE_NONE);
    CHECK_INT(pm_boot_wake(DUNEOS_RESET_DEEP_SLEEP, DUNEOS_SLEEP_WAKE_PIN), PM_WAKE_PIN);
    CHECK_INT(pm_boot_wake(DUNEOS_RESET_DEEP_SLEEP, DUNEOS_SLEEP_WAKE_TIMER), PM_WAKE_TIMER);
    CHECK_INT(pm_boot_wake(DUNEOS_RESET_DEEP_SLEEP, DUNEOS_SLEEP_WAKE_OTHER), PM_WAKE_OTHER);
    CHECK_INT(pm_boot_wake(DUNEOS_RESET_DEEP_SLEEP, DUNEOS_SLEEP_WAKE_NONE), PM_WAKE_OTHER);
}

static void case_a_lock_taken_during_the_wait_refuses_the_second_look(void)
{
    pm_lock_t l;
    pm_lock_init(&l);
    CHECK_INT(pm_suspend_decide(true, pm_lock_count(&l, PM_LOCK_CPU), 0, 0), 0);
    int h = pm_lock_open(&l, "dsp");
    CHECK_INT(pm_lock_acquire(&l, h, PM_LOCK_CPU), 0);
    CHECK_INT(pm_suspend_decide(true, pm_lock_count(&l, PM_LOCK_CPU), 0, 0), -EBUSY);
    CHECK_INT(pm_suspend_decide(true, pm_lock_count(&l, PM_LOCK_CPU), PM_SUSPEND_FORCE, 0), 0);
}

static void case_power_sleep_message_tells_the_causes_apart(void)
{
    char m[160];
    power_sleep_msg(EBUSY, 0, 2, "x", m, sizeof m);
    CHECK(strstr(m, "2 CPU lock") != NULL);
    CHECK(strstr(m, "-f overrides") != NULL);
    power_sleep_msg(EBUSY, 0, 0, "x", m, sizeof m);
    CHECK(strstr(m, "wake pin") != NULL);
    CHECK(strstr(m, "-f") == NULL);
    power_sleep_msg(EBUSY, PM_SUSPEND_FORCE, 2, "x", m, sizeof m);
    CHECK(strstr(m, "wake pin") != NULL);
    CHECK(strstr(m, "-f") == NULL);
    power_sleep_msg(EAGAIN, 0, 0, "x", m, sizeof m);
    CHECK(strstr(m, "SD card") != NULL);
    CHECK(strstr(m, "wake pin") == NULL);
    CHECK(strstr(m, "-f overrides") != NULL);
    power_sleep_msg(EAGAIN, PM_SUSPEND_FORCE, 0, "x", m, sizeof m);
    CHECK(strstr(m, "-f") == NULL);
    power_sleep_msg(ENOTSUP, 0, 0, "x", m, sizeof m);
    CHECK(strstr(m, "no wake pin") != NULL);
    power_sleep_msg(EIO, 0, 0, "I/O error", m, sizeof m);
    CHECK_STR(m, "sleep refused: I/O error");
}

int main(void)
{
    case_acquire_twice_counts_once();
    case_release_of_a_type_not_held_is_a_noop();
    case_counts_never_go_negative();
    case_close_releases_every_type();
    case_bad_masks_and_handles();
    case_table_full_and_reuse();
    case_report_names_the_holders();
    case_thousand_cycles_from_eight_holders_end_at_zero();
    case_suspend_decision();
    case_the_recovery_check_is_skipped_for_a_deep_sleep_wake_only();
    case_boot_wake_status();
    case_a_lock_taken_during_the_wait_refuses_the_second_look();
    case_power_sleep_message_tells_the_causes_apart();
    return t_report("test_pm_lock");
}
