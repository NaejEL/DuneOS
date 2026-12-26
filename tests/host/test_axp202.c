/*
 * The AXP202 driver and /dev/i2c-0 in front of it, from the shipped sources, on a register
 * model of the chip. DC-DC3 and LDO1 feed the ESP32: no write may reach them.
 */
#include <errno.h>
#include <stdarg.h>

#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/i2c_ioctl.h"
#include "tassert.h"

#define OUTPUTS_AT_BOOT  0x5Bu    /* everything on but LDO2 */

static uint8_t s_reg[256];
static int     s_writes, s_fail_reads;
static bool    s_present = true;
static const duneos_dev_driver_t *s_i2c;

int duneos_dev_register(const duneos_dev_driver_t *d) { s_i2c = d; return 0; }
void _duneos_driver_record(int p, duneos_driver_init_fn f, const char *n) { (void)p; (void)f; (void)n; }
void klog_write(char level, const char *tag, const char *fmt, ...) { (void)level; (void)tag; (void)fmt; }

int  i2c_bus_init(void)   { return 0; }
void i2c_bus_deinit(void) { }
int  i2c_bus_reinit(void) { return 0; }

int i2c_transfer(const struct i2c_msg *m, int num)
{
    static uint8_t ptr;
    for (int i = 0; i < num; i++) {
        if (!s_present || m[i].addr != 0x35) return i;
        if (m[i].flags & I2C_M_RD) {
            if (s_fail_reads) return i;
            for (int k = 0; k < m[i].len; k++) m[i].buf[k] = s_reg[(uint8_t)(ptr + k)];
            continue;
        }
        ptr = m[i].buf[0];
        for (int k = 1; k < m[i].len; k++) {
            uint8_t r = (uint8_t)(ptr + k - 1);
            s_writes++;
            /* The status registers clear the bits written as one. */
            if (r >= 0x48 && r <= 0x4C) s_reg[r] &= (uint8_t)~m[i].buf[k];
            else                        s_reg[r] = m[i].buf[k];
        }
    }
    return num;
}

int duneos_hal_gpio_get_level(int pin) { (void)pin; return (s_reg[0x4C] & s_reg[0x44]) ? 0 : 1; }
void osal_delay_ms(uint32_t ms) { (void)ms; }

#include "duneos/input_ioctl.h"
static input_event_t s_ev[8];
static int           s_nev;
void drv_input_push_event(const input_event_t *ev) { if (s_nev < 8) s_ev[s_nev++] = *ev; }

static uint32_t (*s_work)(void);
int input_work_add(uint32_t (*fn)(void), int pin) { (void)pin; s_work = fn; return 0; }

#define TAG TAG_axp202
#include "power/axp202_regs.c"
#include "power/drv_axp202.c"
#undef TAG
#include "drv_i2c.c"

static void test_no_write_reaches_the_cpu_supply(void)
{
    int bad = 0, allowed = 0;
    for (int reg = 0; reg < 256; reg++)
        for (int old = 0; old < 256; old++)
            for (int val = 0; val < 256; val++) {
                if (axp202_write_check((uint8_t)reg, (uint8_t)old, (uint8_t)val) != 0) continue;
                allowed++;
                int changed = old ^ val;
                if (reg == 0x12) bad += (changed & ~0x04) != 0 || !(val & 0x02);
                else if (reg == 0x28) bad += (changed & 0x0F) != 0;
                else bad += !(reg >= 0x40 && reg <= 0x4C);
            }
    CHECK_INT(bad, 0);
    CHECK(allowed > 0);
    CHECK_INT(axp202_write_check(0x12, 0x5F, 0x5D), -EPERM);  /* DC-DC3 off */
    CHECK_INT(axp202_write_check(0x27, 0x48, 0x00), -EPERM);  /* DC-DC3 voltage */
    CHECK_INT(axp202_write_check(0x12, 0x1F, 0x5F), -EPERM);  /* LDO3 on: the amplifier */
    CHECK_INT(axp202_write_check(0x32, 0x46, 0xC6), -EPERM);  /* power off */
    CHECK_INT(axp202_write_check(0x33, 0xC0, 0xC1), -EPERM);  /* charge current */
    CHECK_INT(axp202_write_check(0x12, 0x00, 0x04), -EIO);    /* a bad read */
}

static void test_boot_changes_ldo2_only(void)
{
    uint8_t before[256];
    s_reg[0x03] = 0x41;
    s_reg[0x12] = OUTPUTS_AT_BOOT;
    s_reg[0x27] = 0x68;
    s_reg[0x28] = 0x0A;
    s_reg[0x33] = 0xC1;
    memcpy(before, s_reg, sizeof(before));
    drv_axp202_register();
    CHECK_INT(s_reg[0x12], OUTPUTS_AT_BOOT | 0x04);
    CHECK_INT(s_reg[0x28], 0xFA);
    for (int r = 0; r < 256; r++)
        if (r != 0x12 && r != 0x28 && !(r >= 0x40 && r <= 0x4C))
            CHECK_INT(s_reg[r], before[r]);

    CHECK_INT(drv_axp202_panel_power(false), 0);
    CHECK_INT(s_reg[0x12], OUTPUTS_AT_BOOT);
    CHECK_INT(drv_axp202_panel_power(true), 0);
    CHECK_INT(s_reg[0x12], OUTPUTS_AT_BOOT | 0x04);

    s_fail_reads = 1;
    int n = s_writes;
    CHECK(drv_axp202_panel_power(false) != 0);
    CHECK_INT(s_writes, n);
    s_fail_reads = 0;
}

static void test_userspace_reads_and_never_writes(void)
{
    drv_i2c_register();
    duneos_devfd_t fd = { .open = true, .drv = s_i2c };
    uint8_t off[2] = { 0x12, 0x00 }, reg = 0x12, val = 0;
    int     n = s_writes;

    struct i2c_msg w = { .addr = 0x35, .flags = 0, .len = 2, .buf = off };
    struct i2c_rdwr_ioctl_data d = { .msgs = &w, .nmsgs = 1 };
    errno = 0;
    CHECK_INT(s_i2c->ioctl(&fd, I2C_RDWR, &d), -1);
    CHECK_INT(errno, EBUSY);

    CHECK_INT(s_i2c->ioctl(&fd, I2C_SLAVE, (void *)(uintptr_t)0x35), 0);
    errno = 0;
    CHECK_INT((int)s_i2c->write(&fd, off, 2), -1);
    CHECK_INT(errno, EBUSY);
    CHECK_INT(s_writes, n);

    struct i2c_msg r[2] = {
        { .addr = 0x35, .flags = 0,        .len = 1, .buf = &reg },
        { .addr = 0x35, .flags = I2C_M_RD, .len = 1, .buf = &val },
    };
    d = (struct i2c_rdwr_ioctl_data){ .msgs = r, .nmsgs = 2 };
    CHECK_INT(s_i2c->ioctl(&fd, I2C_RDWR, &d), 0);
    CHECK_INT(val, OUTPUTS_AT_BOOT | 0x04);
}

static void key(uint8_t sts, int want)
{
    s_nev = 0;
    s_reg[0x4C] = sts;
    CHECK_INT((long)s_work(), (long)INPUT_WORK_IDLE);
    CHECK_INT(s_nev, want);
    CHECK_INT(s_reg[0x4C] & 0x60, 0);
}

static void test_power_key(void)
{
    CHECK_INT(s_reg[0x44], 0x60);
    for (int r = 0x40; r < 0x44; r++) CHECK_INT(s_reg[r], 0);

    key(0x20, 1);
    CHECK_INT(s_ev[0].code, KEY_ESC);
    CHECK_INT(s_ev[0].value, INPUT_VAL_PRESS);
    key(0x40, 1);
    CHECK_INT(s_ev[0].value, INPUT_VAL_RELEASE);
    key(0x60, 2);                       /* a press and its release in one read */
    CHECK_INT(s_ev[0].value, INPUT_VAL_PRESS);
    CHECK_INT(s_ev[1].value, INPUT_VAL_RELEASE);
    key(0x40, 0);                       /* the release of the press that switched the watch on */
    key(0x20, 1);
    key(0x60, 2);                       /* held: released, then pressed again */
    CHECK_INT(s_ev[0].value, INPUT_VAL_RELEASE);
    CHECK_INT(s_ev[1].value, INPUT_VAL_PRESS);
}

static void test_another_chip_is_left_alone(void)
{
    int n = s_writes;
    s_ready = false;
    s_reg[0x03] = 0x03;
    drv_axp202_register();
    CHECK_INT(s_writes, n);
    CHECK_INT(drv_axp202_panel_power(true), -ENODEV);
}

int main(void)
{
    test_no_write_reaches_the_cpu_supply();
    test_boot_changes_ldo2_only();
    test_userspace_reads_and_never_writes();
    test_power_key();
    test_another_chip_is_left_alone();
    return t_report("test_axp202");
}
