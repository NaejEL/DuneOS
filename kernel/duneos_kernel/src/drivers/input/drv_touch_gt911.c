/*
 * GT911 capacitive touch controller -> /dev/input/event0 (ADR 073).
 *
 * The controller raises INT only while touched, so an idle board costs no bus
 * traffic. The ISR only signals; every I2C read happens in the task. A board
 * with no INT line polls every touch.poll_ms. The bring-up, the frame decode
 * and the rule "the only register written is the buffer status" live in
 * gt911_core.c and gt911_frame.c, which tests/host compiles as shipped.
 *
 * Board defines (board_config.h, from board.yaml `touch:`):
 *   DUNEOS_TOUCH_I2C_ADDR, DUNEOS_TOUCH_RST_PIN, DUNEOS_TOUCH_INT_PIN (-1 =
 *   absent), DUNEOS_TOUCH_POLL_MS, DUNEOS_TOUCH_SWAP_XY / MIRROR_X / MIRROR_Y,
 *   DUNEOS_TOUCH_X_MAX / Y_MAX (0 = read from the controller).
 */

#include "duneos/driver_init.h"
#include "duneos/hal_gpio.h"
#include "duneos/klog.h"
#include "duneos/liveness_guard.h"
#include "duneos/osal.h"
#include "drv_input_priv.h"
#include "gt911_core.h"
#include "../i2c_bus.h"
#include "board_config.h"

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static const char *TAG = "duneos/touch";

/* klog_w and vsnprintf are the deepest path, like screen_power's task. */
#define TOUCH_STACK_BYTES   3072u
#define TOUCH_PRIORITY      4u
#define ERR_WARN_AFTER      5u
#define STACK_LOG_STEP      128u

static osal_sem_t    s_sem;
static gt911_info_t  s_info;
static gt911_xform_t s_xf;
static gt911_track_t s_track;
static bool          s_ready;
static uint16_t      s_poll_ms;

static int bus_read(void *ctx, uint8_t addr, uint16_t reg, uint8_t *buf, uint16_t len)
{
    (void)ctx;
    uint8_t r[2] = { (uint8_t)(reg >> 8), (uint8_t)reg };
    struct i2c_msg m[2] = {
        { .addr = addr, .flags = 0,        .len = 2,   .buf = r   },
        { .addr = addr, .flags = I2C_M_RD, .len = len, .buf = buf },
    };
    int live = duneos_liveness_guard_enter("touch/i2c", DUNEOS_LIVENESS_TOUCH_I2C_MS);
    int rc = i2c_transfer(m, 2) == 2 ? 0 : -EIO;
    duneos_liveness_guard_leave(live);
    return rc;
}

static int bus_write(void *ctx, uint8_t addr, uint16_t reg, const uint8_t *buf, uint16_t len)
{
    (void)ctx;
    uint8_t t[2 + 4];
    if (len > 4) return -EINVAL;
    t[0] = (uint8_t)(reg >> 8);
    t[1] = (uint8_t)reg;
    memcpy(t + 2, buf, len);
    struct i2c_msg m = { .addr = addr, .flags = 0, .len = (uint16_t)(2 + len), .buf = t };
    int live = duneos_liveness_guard_enter("touch/i2c", DUNEOS_LIVENESS_TOUCH_I2C_MS);
    int rc = i2c_transfer(&m, 1) == 1 ? 0 : -EIO;
    duneos_liveness_guard_leave(live);
    return rc;
}

static int pin_drive(void *ctx, int pin, int level)
{
    (void)ctx;
    if (duneos_hal_gpio_set_dir(pin, DUNEOS_GPIO_DIR_OUTPUT) != 0) return -EIO;
    return duneos_hal_gpio_set_level(pin, level) == 0 ? 0 : -EIO;
}

static int pin_release(void *ctx, int pin)
{
    (void)ctx;
    return duneos_hal_gpio_set_dir(pin, DUNEOS_GPIO_DIR_INPUT) == 0 ? 0 : -EIO;
}

static void wait_ms(void *ctx, uint32_t ms)
{
    (void)ctx;
    osal_delay_ms(ms);
}

static void push(void *ctx, const input_event_t *ev)
{
    (void)ctx;
    drv_input_push_event(ev);
}

static void log_line(void *ctx, bool warn, const char *msg)
{
    (void)ctx;
    if (warn) klog_w(TAG, "%s", msg);
    else      klog_i(TAG, "%s", msg);
}

static void touch_isr(void *arg)
{
    (void)arg;
    bool woken = false;
    osal_sem_give_from_isr(s_sem, &woken);
    osal_yield_from_isr(woken);
}

static void touch_task(void *arg)
{
    (void)arg;
    extern const gt911_ops_t g_touch_ops;
    unsigned errs = 0;
    uint32_t backoff = 0;
    uint32_t hwm_logged = UINT32_MAX;

    for (;;) {
        if (errs > 0)
            osal_delay_ms(backoff);
        else if (s_info.int_mode)
            osal_sem_take(s_sem, OSAL_WAIT_FOREVER);
        else
            osal_delay_ms(s_poll_ms);

        if (gt911_service(&g_touch_ops, NULL, s_info.addr, &s_track, &s_xf) == 0) {
            if (errs >= ERR_WARN_AFTER)
                klog_i(TAG, "bus recovered after %u errors", errs);
            errs = 0;
            backoff = 0;
        } else {
            if (++errs == ERR_WARN_AFTER)
                klog_w(TAG, "GT911 bus errors, backing off to %u ms", (unsigned)GT911_BACKOFF_MAX_MS);
            backoff = gt911_backoff_next(backoff);
        }

        if (!s_track.contact) {
            uint32_t free_b = osal_task_stack_high_water(NULL);
            if (free_b + STACK_LOG_STEP <= hwm_logged) {
                hwm_logged = free_b;
                klog_i(TAG, "task stack free %u B of %u", (unsigned)free_b,
                       (unsigned)TOUCH_STACK_BYTES);
            }
        }
    }
}

static int touch_start(void *ctx, const gt911_info_t *info)
{
    (void)ctx;
    s_info = *info;
    s_xf = (gt911_xform_t){
        .raw_w = info->raw_w, .raw_h = info->raw_h,
        .swap_xy = DUNEOS_TOUCH_SWAP_XY, .mirror_x = DUNEOS_TOUCH_MIRROR_X,
        .mirror_y = DUNEOS_TOUCH_MIRROR_Y,
#ifdef DUNEOS_DISPLAY_ROTATION
        .rot = DUNEOS_DISPLAY_ROTATION,
#endif
    };

    if (info->int_mode) {
        s_sem = osal_sem_create_binary();
        if (!s_sem) return -ENOMEM;
    }

    /* Positional: name, func, arg, stack_size, priority, use_psram_stack, core_id,
     * static_tcb, static_stack. */
    osal_task_config_t cfg = {
        "duneos_touch", touch_task, NULL, TOUCH_STACK_BYTES, TOUCH_PRIORITY,
        false, OSAL_CORE_ANY, NULL, NULL,
    };
    if (osal_task_create(&cfg, NULL) != 0) return -ENOMEM;

    if (info->int_mode &&
        duneos_hal_gpio_set_intr(DUNEOS_TOUCH_INT_PIN, DUNEOS_GPIO_INTR_ANYEDGE,
                                 touch_isr, NULL) != 0) {
        klog_w(TAG, "INT edge not armed, polling every %u ms", (unsigned)s_poll_ms);
        s_info.int_mode = false;
    }
    s_ready = true;
    return 0;
}

const gt911_ops_t g_touch_ops = {
    .i2c_read = bus_read, .i2c_write = bus_write,
    .gpio_drive = pin_drive, .gpio_release = pin_release,
    .delay_ms = wait_ms, .start = touch_start, .push = push, .log = log_line,
};

int touch_gt911_absinfo(input_absinfo_t *out)
{
    if (!s_ready) return -ENODEV;
    uint16_t w, h;
    gt911_display_size(&s_xf, &w, &h);
    out->x_min = 0;
    out->x_max = (int32_t)w - 1;
    out->y_min = 0;
    out->y_max = (int32_t)h - 1;
    return 0;
}

void drv_touch_gt911_register(void)
{
    s_poll_ms = DUNEOS_TOUCH_POLL_MS;
    const gt911_cfg_t cfg = {
        .addr = DUNEOS_TOUCH_I2C_ADDR, .rst_pin = DUNEOS_TOUCH_RST_PIN,
        .int_pin = DUNEOS_TOUCH_INT_PIN, .poll_ms = DUNEOS_TOUCH_POLL_MS,
        .raw_w = DUNEOS_TOUCH_X_MAX, .raw_h = DUNEOS_TOUCH_Y_MAX,
    };
    gt911_info_t info;
    gt911_bringup(&g_touch_ops, NULL, &cfg, &info);
}

DUNEOS_DRIVER_REGISTER(8, drv_touch_gt911_register);
