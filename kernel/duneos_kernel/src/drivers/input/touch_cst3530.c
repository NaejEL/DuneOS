/*
 * Hynitron CST3530 touch controller, into /dev/input/event0.
 *
 * Its line pulses once per report, the last one when the finger leaves. A report is read once and then acknowledged;
 * what a second read gives is not documented, so a finger is gone when its reports stop, not at the first empty one.
 */
#include "input_work.h"
#include "touch_bus.h"

#include "board_config.h"
#include "duneos/driver_init.h"
#include "duneos/hal_gpio.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"

#define CST_I2C_ADDR     0x58u
#define CST_OLD_ADDR     0x1Au     /* a CST328, which the first version of a board may carry */
#define CST_REPORT       { 0xD0, 0x07, 0x00, 0x00 }
#define CST_ACKNOWLEDGE  { 0xD0, 0x00, 0x02, 0xAB }

#define RESET_LOW_MS     10u
#define START_MS         50u
#define START_TRIES      10
#define GONE_MS          40u       /* reports come every 10 ms or so while a finger is down */

static const char *TAG = "duneos/touch";

static enum { RESET, RELEASE, LOOK, READY, ABSENT } s_state;
static int      s_tries;
static uint32_t s_seen_ms;

static uint32_t now_ms(void)
{
    return (uint32_t)(duneos_hal_monotonic_us() / 1000);
}

static bool read_report(touch_point_t *p)
{
    uint8_t ask[] = CST_REPORT, done[] = CST_ACKNOWLEDGE, r[CST3530_REPORT_BYTES];
    if (touch_transfer(CST_I2C_ADDR, ask, sizeof(ask), r, sizeof(r)) != 0) return false;
    (void)touch_transfer(CST_I2C_ADDR, done, sizeof(done), NULL, 0);
    *p = cst3530_parse(r);
    return true;
}

static void reset_line(int level)
{
#ifdef DUNEOS_TOUCH_RST_PIN
    duneos_hal_gpio_set_level(DUNEOS_TOUCH_RST_PIN, level);
    duneos_hal_gpio_set_dir(DUNEOS_TOUCH_RST_PIN, DUNEOS_GPIO_DIR_OUTPUT);
#else
    (void)level;
#endif
}

static uint32_t start_up(void)
{
    touch_point_t p;
    switch (s_state) {
    case RESET:
        reset_line(0);
        s_state = RELEASE;
        return RESET_LOW_MS;
    case RELEASE:
        reset_line(1);
        s_state = LOOK;
        return START_MS;
    case LOOK:
        if (read_report(&p)) {
            s_state = READY;
            klog_i(TAG, "touch ready: CST3530 at 0x%02x", CST_I2C_ADDR);
            return INPUT_WORK_IDLE;
        }
        if (++s_tries < START_TRIES) return START_MS;
        s_state = ABSENT;
        uint8_t byte;
        if (touch_transfer(CST_OLD_ADDR, NULL, 0, &byte, 1) == 0)
            klog_e(TAG, "a chip answers at 0x%02x, a CST328: no driver, no touch", CST_OLD_ADDR);
        else
            klog_e(TAG, "no answer at 0x%02x on i2c %d, no touch", CST_I2C_ADDR, DUNEOS_TOUCH_I2C_ID);
        return INPUT_WORK_IDLE;
    default:
        return INPUT_WORK_IDLE;
    }
}

static uint32_t touch_work(void)
{
    if (s_state != READY) return start_up();

    touch_point_t p = { 0 };
    (void)read_report(&p);
    if (p.down) {
        s_seen_ms = now_ms();
        touch_report(p);
        return GONE_MS;
    }
    if (!touch_is_down()) return INPUT_WORK_IDLE;
    uint32_t quiet = now_ms() - s_seen_ms;
    if (quiet < GONE_MS) return GONE_MS - quiet;
    touch_report(p);
    return INPUT_WORK_IDLE;
}

void drv_touch_register(void)
{
    duneos_hal_gpio_set_pull(DUNEOS_TOUCH_INT_PIN, DUNEOS_GPIO_PULL_UP);
    if (touch_bus_init() != 0 || input_work_add(touch_work, DUNEOS_TOUCH_INT_PIN) != 0)
        klog_e(TAG, "no bus or no interrupt, no touch");
}

DUNEOS_DRIVER_REGISTER(8, drv_touch_register);
