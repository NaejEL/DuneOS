/* platform/pico_sdk/kernel/boot_record.c on a model of the kept memory: when a start goes to the USB drive. */
#include <setjmp.h>
#include <stdint.h>

#include "bare_report.h"
#include "boot_record.h"
#include "rp2350_hal.h"
#include "tassert.h"

static uint32_t s_reason;
static int      s_fault, s_drive;
static jmp_buf  s_gone;

void rp2350_info_read(rp2350_info_t *out) { *out = (rp2350_info_t){ .wdt_reason = s_reason }; }
int  bare_report_pending(void)            { return s_fault; }

int rp2350_rom_reboot(uint32_t flags, uint32_t delay_ms, uint32_t p0, uint32_t p1)
{
    (void)delay_ms; (void)p0; (void)p1;
    CHECK(flags & RP2350_REBOOT_BOOTSEL);
    s_drive++;
    longjmp(s_gone, 1);
}

/* 1 when the start went to the drive. */
static int start(uint32_t reason, int fault)
{
    s_reason = reason;
    s_fault = fault;
    if (setjmp(s_gone)) return 1;
    boot_record_begin();
    return 0;
}

#define WATCHDOG 1u

static void test_power_and_reboots_never_count(void)
{
    CHECK_INT(start(0, 0), 0);
    CHECK_INT(boot_record_cause(), BOOT_AFTER_POWER);
    for (int i = 0; i < 10; i++) {
        boot_record_expect_reset();
        CHECK_INT(start(WATCHDOG, 0), 0);
        CHECK_INT(boot_record_cause(), BOOT_AFTER_REBOOT);
        CHECK_INT(start(0, 0), 0);
        CHECK_INT(boot_record_cause(), BOOT_AFTER_POWER);
    }
}

static void test_the_fourth_failure_in_a_row_goes_to_the_drive(void)
{
    CHECK_INT(start(0, 0), 0);
    CHECK_INT(start(WATCHDOG, 1), 0);
    CHECK_INT(boot_record_cause(), BOOT_AFTER_FAULT);
    CHECK_INT(start(WATCHDOG, 0), 0);
    CHECK_INT(boot_record_cause(), BOOT_AFTER_HANG);
    CHECK_INT(start(WATCHDOG, 1), 0);
    CHECK_INT(start(WATCHDOG, 1), 1);
    /* What starts after the drive begins a new count. */
    CHECK_INT(start(WATCHDOG, 0), 0);
    CHECK_INT(boot_record_cause(), BOOT_AFTER_REBOOT);
    CHECK_INT(start(WATCHDOG, 1), 0);
}

static void test_a_run_that_lasts_a_reboot_or_the_power_ends_the_count(void)
{
    for (int how = 0; how < 3; how++) {
        start(0, 0);
        for (int i = 0; i < 3; i++) CHECK_INT(start(WATCHDOG, 1), 0);
        if (how == 0) boot_record_steady();
        if (how == 1) {
            boot_record_expect_reset();
            CHECK_INT(start(WATCHDOG, 0), 0);
        }
        if (how == 2) CHECK_INT(start(0, 0), 0);
        for (int i = 0; i < 3; i++) CHECK_INT(start(WATCHDOG, 1), 0);
        CHECK_INT(start(WATCHDOG, 1), 1);
    }
}

int main(void)
{
    test_power_and_reboots_never_count();
    test_the_fourth_failure_in_a_row_goes_to_the_drive();
    test_a_run_that_lasts_a_reboot_or_the_power_ends_the_count();
    CHECK_INT(s_drive, 4);
    return t_report("test_boot_record");
}
