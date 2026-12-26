#include "rp2350_hal.h"

#include "hardware/regs/addressmap.h"
#include "hardware/regs/powman.h"
#include "hardware/regs/sysinfo.h"
#include "hardware/regs/watchdog.h"

#define BOOTROM_VERSION_ADDR 0x00000013u

void rp2350_info_read(rp2350_info_t *out)
{
    out->chip_id = RP2350_REG(SYSINFO_BASE + SYSINFO_CHIP_ID_OFFSET);
    out->revision = (out->chip_id & SYSINFO_CHIP_ID_REVISION_BITS) >> SYSINFO_CHIP_ID_REVISION_LSB;
    /* The address sits in ROM at the bottom of the map; kept in a variable so the compiler
     * does not take the dereference of a low constant for a null pointer. */
    volatile uintptr_t addr = BOOTROM_VERSION_ADDR;
    out->rom_version = *(volatile uint8_t *)addr;
    out->reset_bits = RP2350_REG(POWMAN_BASE + POWMAN_CHIP_RESET_OFFSET);
    out->wdt_reason = RP2350_REG(WATCHDOG_BASE + WATCHDOG_REASON_OFFSET);
}

const char *rp2350_reset_cause(const rp2350_info_t *info)
{
    if (info->wdt_reason & WATCHDOG_REASON_TIMER_BITS)
        return "watchdog timeout";
    if (info->wdt_reason & WATCHDOG_REASON_FORCE_BITS)
        return "watchdog forced";
    if (info->reset_bits & POWMAN_CHIP_RESET_HAD_WATCHDOG_RESET_PSM_BITS)
        return "watchdog (power state machine)";
    if (info->reset_bits & POWMAN_CHIP_RESET_HAD_POR_BITS)
        return "power on";
    if (info->reset_bits & POWMAN_CHIP_RESET_HAD_RUN_LOW_BITS)
        return "RUN pin (reset key)";
    if (info->reset_bits & POWMAN_CHIP_RESET_HAD_BOR_BITS)
        return "brown-out";
    if (info->reset_bits & POWMAN_CHIP_RESET_HAD_DP_RESET_REQ_BITS)
        return "debug port";
    return "other";
}
