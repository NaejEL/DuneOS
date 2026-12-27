/*
 * AXP202 power chip: the panel's supply and the power key.
 *
 * It registers no node. The key is an input source of /dev/input/event0, the battery is
 * read by battery_daemon over /dev/i2c-0, and every register write goes through
 * axp202_write_check().
 */
#include "drv_axp202.h"

#include "axp202_regs.h"
#include "../i2c_bus.h"
#include "../input/drv_input_priv.h"
#include "../input/input_work.h"
#include "board_config.h"
#include "duneos/driver_init.h"
#include "duneos/hal_gpio.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

#include <errno.h>

#define AXP202_I2C_ADDR     0x35u
#define AXP202_POWER_UP_MS  10u    /* before the panel takes its first command */
#define AXP202_KEY_CODE     KEY_ESC
#define AXP202_IRQ_ROUNDS   4
#define AXP202_RETRY_MS     1000u  /* the line is still low: no edge will come */

static const char *TAG = "duneos/axp202";

static bool s_ready;
static bool s_key_held;

static int reg_read(uint8_t reg, uint8_t *val)
{
    struct i2c_msg m[2] = {
        { .addr = AXP202_I2C_ADDR, .flags = 0,        .len = 1, .buf = &reg },
        { .addr = AXP202_I2C_ADDR, .flags = I2C_M_RD, .len = 1, .buf = val },
    };
    return i2c_transfer(m, 2) == 2 ? 0 : -EIO;
}

static int reg_write(uint8_t reg, uint8_t old, uint8_t val)
{
    int rc = axp202_write_check(reg, old, val);
    if (rc != 0) {
        klog_e(TAG, "write of 0x%02x to register 0x%02x refused (%d)", val, reg, rc);
        return rc;
    }
    uint8_t buf[2] = { reg, val };
    struct i2c_msg m = { .addr = AXP202_I2C_ADDR, .flags = 0, .len = 2, .buf = buf };
    return i2c_transfer(&m, 1) == 1 ? 0 : -EIO;
}

static int reg_update(uint8_t reg, uint8_t mask, uint8_t bits)
{
    uint8_t old;
    int rc = reg_read(reg, &old);
    if (rc != 0) return rc;
    uint8_t val = (uint8_t)((old & ~mask) | bits);
    return val == old ? 0 : reg_write(reg, old, val);
}

bool drv_axp202_owns(unsigned i2c_addr)
{
    return i2c_addr == AXP202_I2C_ADDR;
}

int drv_axp202_panel_power(bool on)
{
    if (!s_ready) return -ENODEV;
    int rc = reg_update(AXP202_REG_OUT_CTL, AXP202_OUT_LDO2, on ? AXP202_OUT_LDO2 : 0);
    if (rc != 0) {
        klog_e(TAG, "panel supply %s failed (%d)", on ? "on" : "off", rc);
        return rc;
    }
    if (on) osal_delay_ms(AXP202_POWER_UP_MS);
    return 0;
}

/* The line stays low until every latched interrupt is cleared, so it tells when to stop. */
static uint32_t key_work(void)
{
    for (int i = 0; i < AXP202_IRQ_ROUNDS && duneos_hal_gpio_get_level(DUNEOS_PMIC_IRQ_PIN) == 0; i++) {
        uint8_t sts;
        bool    down[2];
        if (reg_read(AXP202_REG_IRQ_STS5, &sts) != 0) return AXP202_RETRY_MS;
        (void)reg_write(AXP202_REG_IRQ_STS5, sts, sts);
        int n = axp202_key_events(sts, &s_key_held, down);
        for (int k = 0; k < n; k++) {
            input_event_t ev = {
                .type  = INPUT_EV_KEY,
                .code  = AXP202_KEY_CODE,
                .value = down[k] ? INPUT_VAL_PRESS : INPUT_VAL_RELEASE,
            };
            drv_input_push_event(&ev);
        }
    }
    return INPUT_WORK_IDLE;
}

static void key_start(void)
{
    for (uint8_t i = 0; i < 5; i++) {
        uint8_t en = AXP202_REG_IRQ_EN1 + i == AXP202_REG_IRQ_EN5
                   ? AXP202_IRQ5_KEY_DOWN | AXP202_IRQ5_KEY_UP : 0;
        if (reg_write(AXP202_REG_IRQ_EN1 + i, 0, en) != 0 ||
            reg_write(AXP202_REG_IRQ_STS1 + i, 0, 0xFF) != 0) {
            klog_e(TAG, "interrupts not set, the power key is not read");
            return;
        }
    }
    if (input_work_add(key_work, DUNEOS_PMIC_IRQ_PIN) != 0)
        klog_e(TAG, "no interrupt, the power key is not read");
}

void drv_axp202_register(void)
{
    uint8_t id = 0, ctl = 0;
    if (reg_read(AXP202_REG_IC_TYPE, &id) != 0 || id != AXP202_CHIP_ID) {
        klog_e(TAG, "no AXP202 at 0x%02x (id 0x%02x), nothing written", AXP202_I2C_ADDR, id);
        return;
    }
    s_ready = true;
    int rc = reg_update(AXP202_REG_LDO24_VOL, 0xF0, AXP202_LDO2_3V3);
    if (rc == 0) rc = drv_axp202_panel_power(true);
    (void)reg_read(AXP202_REG_OUT_CTL, &ctl);
    klog_i(TAG, "AXP202 ready, outputs 0x%02x (%d)", ctl, rc);
    key_start();
}

/* Before the panel's driver (5), after the I2C bus (1). */
DUNEOS_DRIVER_REGISTER(2, drv_axp202_register);
