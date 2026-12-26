#include "boot_record.h"

#include "bare_report.h"
#include "rp2350_hal.h"

#define MAGIC 0x44424F54u

__attribute__((section(".kept"))) static volatile struct {
    uint32_t magic;
    uint32_t failures;
    uint32_t expected;
    uint32_t check;
} s_kept;

static boot_cause_t s_cause;

static uint32_t checksum(void)
{
    return s_kept.magic ^ (s_kept.failures * 0x9E3779B9u) ^ (s_kept.expected << 16) ^ 0xA5A5u;
}

static void store(uint32_t failures, uint32_t expected)
{
    s_kept.magic = MAGIC;
    s_kept.failures = failures;
    s_kept.expected = expected;
    s_kept.check = checksum();
}

uint32_t boot_record_next(boot_cause_t cause, uint32_t failures)
{
    return cause == BOOT_AFTER_FAULT || cause == BOOT_AFTER_HANG ? failures + 1u : 0u;
}

void boot_record_begin(void)
{
    rp2350_info_t info;
    rp2350_info_read(&info);
    bool valid = s_kept.magic == MAGIC && s_kept.check == checksum();
    /* The watchdog's reason register is cleared by a power-up and by the RESET key. */
    if (!valid || !info.wdt_reason) s_cause = BOOT_AFTER_POWER;
    else if (s_kept.expected) s_cause = BOOT_AFTER_REBOOT;
    else s_cause = bare_report_pending() ? BOOT_AFTER_FAULT : BOOT_AFTER_HANG;

    uint32_t failures = boot_record_next(s_cause, valid ? s_kept.failures : 0u);
    if (failures >= BOOT_FAILURES_MAX) {
        store(0u, 1u);
        rp2350_rom_reboot(RP2350_REBOOT_BOOTSEL | RP2350_REBOOT_NO_RETURN, 1, 0, 0);
    }
    store(failures, 0u);
}

boot_cause_t boot_record_cause(void)
{
    return s_cause;
}

void boot_record_steady(void)
{
    store(0u, s_kept.expected);
}

void boot_record_expect_reset(void)
{
    store(s_kept.failures, 1u);
}
