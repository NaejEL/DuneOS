#include "rp2350_hal.h"

typedef void *(*rom_lookup_fn)(uint32_t code, uint32_t mask);
typedef int (*rom_reboot_fn)(uint32_t flags, uint32_t delay_ms, uint32_t p0, uint32_t p1);

void *rp2350_rom_lookup(uint16_t code, uint16_t flags)
{
    volatile uintptr_t addr = RP2350_ROM_LOOKUP_ADDR;
    rom_lookup_fn lookup = (rom_lookup_fn)(uintptr_t) * (volatile uint16_t *)addr;
    return lookup(code, flags);
}

int rp2350_rom_reboot(uint32_t flags, uint32_t delay_ms, uint32_t p0, uint32_t p1)
{
    rom_reboot_fn reboot = (rom_reboot_fn)rp2350_rom_lookup((uint16_t)('R' | ('B' << 8)),
                                                           RP2350_ROM_FUNC_FLAG);
    if (!reboot)
        return -1;
    /* Erratum E30: a delay of 0 does not reboot reliably; 1 ms does. */
    return reboot(flags, delay_ms ? delay_ms : 1u, p0, p1);
}
