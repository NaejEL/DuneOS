#pragma once

#include <stdbool.h>
#include <stdint.h>

/* The AXP202 registers DuneOS uses. Pure, host-tested. */

#define AXP202_CHIP_ID        0x41

#define AXP202_REG_IC_TYPE    0x03
#define AXP202_REG_OUT_CTL    0x12
#define AXP202_REG_LDO24_VOL  0x28
#define AXP202_REG_IRQ_EN1    0x40
#define AXP202_REG_IRQ_EN5    0x44
#define AXP202_REG_IRQ_STS1   0x48
#define AXP202_REG_IRQ_STS5   0x4C

/* Bits of AXP202_REG_OUT_CTL. LDO1 has none: it is always on. */
#define AXP202_OUT_DCDC3      (1u << 1)
#define AXP202_OUT_LDO2       (1u << 2)
#define AXP202_OUT_LDO3       (1u << 6)

/* LDO2 is the high nibble: 1.8 V + 0.1 V a step. */
#define AXP202_LDO2_3V3       0xF0u

/* The power key, in the fifth IRQ register: its line falls when pressed. */
#define AXP202_IRQ5_KEY_DOWN  (1u << 5)
#define AXP202_IRQ5_KEY_UP    (1u << 6)

/* Every write to the chip passes here. `old` is the register as just read. -EPERM for
 * anything but LDO2 and the interrupt registers: DC-DC3 and LDO1 power the ESP32 itself. */
int axp202_write_check(uint8_t reg, uint8_t old, uint8_t val);

/* The key transitions in one IRQ status byte, oldest first. Both can be latched in one read.
 * Returns how many it wrote to `down`, and keeps `*held` up to date. */
int axp202_key_events(uint8_t sts5, bool *held, bool down[2]);
