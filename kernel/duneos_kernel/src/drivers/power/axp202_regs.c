#include "axp202_regs.h"

#include <errno.h>

int axp202_write_check(uint8_t reg, uint8_t old, uint8_t val)
{
    uint8_t changed = old ^ val;

    if (reg == AXP202_REG_OUT_CTL) {
        /* DC-DC3 off cannot be true while this code runs: the read was wrong. */
        if (!(old & AXP202_OUT_DCDC3)) return -EIO;
        return (changed & (uint8_t)~AXP202_OUT_LDO2) ? -EPERM : 0;
    }
    if (reg == AXP202_REG_LDO24_VOL)
        return (changed & 0x0Fu) ? -EPERM : 0;
    if ((reg >= AXP202_REG_IRQ_EN1 && reg <= AXP202_REG_IRQ_EN5) ||
        (reg >= AXP202_REG_IRQ_STS1 && reg <= AXP202_REG_IRQ_STS5))
        return 0;
    return -EPERM;
}

int axp202_key_events(uint8_t sts5, bool *held, bool down[2])
{
    bool pressed  = sts5 & AXP202_IRQ5_KEY_DOWN;
    bool released = sts5 & AXP202_IRQ5_KEY_UP;
    int  n = 0;

    if (pressed && released) {
        down[n++] = !*held;
        down[n++] = *held;
    } else if (pressed || released) {
        if (*held == pressed) return 0;
        down[n++] = pressed;
    }
    if (n) *held = down[n - 1];
    return n;
}
