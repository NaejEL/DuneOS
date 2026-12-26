/*
 * FocalTech FT6x36 touch controller, into /dev/input/event0.
 *
 * Its line stays low while a finger is down: the falling edge starts the reading, which then
 * goes on at a fixed pace until the finger leaves.
 */
#include "drv_input_priv.h"
#include "input_work.h"
#include "touch_point.h"

#include "board_config.h"
#include "duneos/driver_init.h"
#include "duneos/hal_gpio.h"
#include "duneos/klog.h"

#if DUNEOS_TOUCH_I2C_ID == 0
#include "../i2c_bus.h"
#else
#include "duneos/hal_i2c.h"
#endif

#include <errno.h>

#define FT_I2C_ADDR       0x38u
#define FT_REG_FINGERS    0x02
#define FT_REG_CHIP_ID    0xA3
#define FT_REG_INT_MODE   0xA4
#define FT_REG_FIRMWARE   0xA6
#define FT_REG_VENDOR     0xA8
#define FT_INT_WHILE_DOWN 0

#define TOUCH_READ_MS     15u
#define TOUCH_SETTLE_MS   50u
#define TOUCH_SILENT_MS   1000u
#define TOUCH_MAX_ERRORS  5
#define TOUCH_START_MS    100u    /* the chip answers up to 300 ms after its supply */
#define TOUCH_START_TRIES 10

static const char *TAG = "duneos/touch";

static bool          s_found;
static int           s_failures;
static touch_point_t s_last;

#if DUNEOS_TOUCH_I2C_ID == 0
static int bus_init(void) { return 0; }

static int transfer(uint8_t *tx, uint16_t tx_len, uint8_t *rx, uint16_t rx_len)
{
    struct i2c_msg m[2] = {
        { .addr = FT_I2C_ADDR, .flags = 0,        .len = tx_len, .buf = tx },
        { .addr = FT_I2C_ADDR, .flags = I2C_M_RD, .len = rx_len, .buf = rx },
    };
    int n = rx_len ? 2 : 1;
    return i2c_transfer(m, n) == n ? 0 : -EIO;
}
#else
static duneos_hal_i2c_t *s_bus;

static int bus_init(void)
{
    duneos_hal_i2c_config_t cfg = {
        .port    = DUNEOS_TOUCH_I2C_ID,
        .sda_pin = DUNEOS_TOUCH_SDA_PIN,
        .scl_pin = DUNEOS_TOUCH_SCL_PIN,
        .freq_hz = DUNEOS_TOUCH_I2C_FREQ_HZ,
    };
    s_bus = duneos_hal_i2c_init(&cfg);
    return s_bus ? 0 : -EIO;
}

static int transfer(uint8_t *tx, uint16_t tx_len, uint8_t *rx, uint16_t rx_len)
{
    return duneos_hal_i2c_write_read(s_bus, FT_I2C_ADDR, tx, tx_len, rx, rx_len) == 0 ? 0 : -EIO;
}
#endif

static int reg_read(uint8_t reg, uint8_t *buf, uint16_t len)
{
    return transfer(&reg, 1, buf, len);
}

static void emit(uint8_t type, uint16_t code, int32_t value)
{
    input_event_t ev = { .type = type, .code = code, .value = value };
    drv_input_push_event(&ev);
}

static void report(touch_point_t p)
{
    bool press = p.down && !s_last.down;
    if (press)
        emit(INPUT_EV_KEY, BTN_TOUCH, INPUT_VAL_PRESS);
    if (p.down) {
        if (press || p.x != s_last.x) emit(INPUT_EV_ABS, ABS_X, p.x);
        if (press || p.y != s_last.y) emit(INPUT_EV_ABS, ABS_Y, p.y);
    } else if (s_last.down) {
        emit(INPUT_EV_KEY, BTN_TOUCH, INPUT_VAL_RELEASE);
    }
    s_last = p;
}

static uint32_t find_chip(void)
{
    uint8_t chip, vendor = 0, fw = 0;
    if (reg_read(FT_REG_CHIP_ID, &chip, 1) != 0) {
        if (++s_failures < TOUCH_START_TRIES) return TOUCH_START_MS;
        if (s_failures == TOUCH_START_TRIES)
            klog_e(TAG, "no answer at 0x%02x on i2c %d, no touch", FT_I2C_ADDR, DUNEOS_TOUCH_I2C_ID);
        return INPUT_WORK_IDLE;
    }
    (void)reg_read(FT_REG_VENDOR, &vendor, 1);
    (void)reg_read(FT_REG_FIRMWARE, &fw, 1);
    uint8_t mode[2] = { FT_REG_INT_MODE, FT_INT_WHILE_DOWN };
    (void)transfer(mode, 2, NULL, 0);
    s_failures = 0;
    s_found = true;
    klog_i(TAG, "touch ready: chip 0x%02x, vendor 0x%02x, firmware 0x%02x", chip, vendor, fw);
    return 0;
}

static uint32_t touch_work(void)
{
    if (!s_found) return find_chip();

    uint8_t r[5];
    touch_point_t p = { 0 };
    bool ok = reg_read(FT_REG_FINGERS, r, sizeof(r)) == 0;
    if (ok) {
        s_failures = 0;
        p = ft6x36_parse(r);
    } else if (s_last.down && ++s_failures < TOUCH_MAX_ERRORS) {
        return TOUCH_READ_MS;
    }
    if (p.down)
        p = touch_to_screen(p, DUNEOS_DISPLAY_WIDTH, DUNEOS_DISPLAY_HEIGHT, DUNEOS_TOUCH_TURNS);
    report(p);
    if (p.down) return TOUCH_READ_MS;
    /* A finger back before the line rose gives no edge. A chip whose supply is cut holds the line
     * low and does not answer. */
    if (duneos_hal_gpio_get_level(DUNEOS_TOUCH_INT_PIN) != 0) return INPUT_WORK_IDLE;
    return ok ? TOUCH_SETTLE_MS : TOUCH_SILENT_MS;
}

void drv_touch_register(void)
{
    if (bus_init() != 0 || input_work_add(touch_work, DUNEOS_TOUCH_INT_PIN) != 0)
        klog_e(TAG, "no bus or no interrupt, no touch");
}

DUNEOS_DRIVER_REGISTER(8, drv_touch_register);
