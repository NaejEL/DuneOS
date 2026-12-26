/*
 * GPIO buttons, interrupt-driven (INPUT-ISR-01, ADR 069).
 *
 * Replaces the userspace btn_gpio daemon that polled every pin each 10 ms. An
 * edge interrupt starts the debounce (btn_debounce.c); a one-shot timer
 * confirms it once the window has passed and pushes the PRESS or RELEASE into
 * /dev/input/event0 with the edge's own timestamp, so long-press resolves from
 * the same intervals it always did.
 *
 * In the sleep-ready state the edge interrupt is replaced by a level wake line
 * on the active level; its handler masks the line before anything else, so a
 * button held down cannot storm the CPU.
 *
 * The button table (count, pins, key codes, polarity) is the one bspgen emits
 * into board_config.h from the board's `buttons:` section.
 */

#include "board_config.h"

#ifdef DUNEOS_BTN_GPIO_COUNT

#include "btn_debounce.h"
#include "drv_input_priv.h"
#include "duneos/hal_gpio.h"
#include "duneos/hal_time.h"
#include "duneos/input_ioctl.h"
#include "duneos/klog.h"

#include "duneos/osal.h"

#include <errno.h>
#include <stdint.h>
#include <string.h>

#define BTN_DEBOUNCE_MS  10u

static const char *TAG = "duneos/btn";

static const int     s_pins[DUNEOS_BTN_GPIO_COUNT]   = DUNEOS_BTN_GPIO_PINS;
static const uint8_t s_codes[DUNEOS_BTN_GPIO_COUNT]  = DUNEOS_BTN_GPIO_CODES;
static const uint8_t s_active_low[DUNEOS_BTN_GPIO_COUNT] = DUNEOS_BTN_GPIO_ACTIVE_LOW;
#ifdef DUNEOS_BTN_GPIO_PULLUP
static const uint8_t s_pullup[DUNEOS_BTN_GPIO_COUNT] = DUNEOS_BTN_GPIO_PULLUP;
#endif

static btn_deb_t         s_deb[DUNEOS_BTN_GPIO_COUNT];
static osal_spinlock_t   s_lock = OSAL_SPINLOCK_INIT;
static osal_static_timer_t s_timer_buf;
static osal_timer_t      s_timer;
static volatile bool     s_sleeping;

static uint32_t now_ms(void)
{
    return (uint32_t)(duneos_hal_monotonic_us() / 1000);
}

/* The level a button reads while pressed. */
static int active_level(int i)
{
    return s_active_low[i] ? 0 : 1;
}

static bool is_pressed(int i)
{
    return duneos_hal_gpio_get_level(s_pins[i]) == active_level(i);
}

/* One sample of button i; true while its debounce window is still open. */
static bool btn_service(int i)
{
    btn_deb_event_t ev;

    osal_critical_enter_safe(&s_lock);
    ev = btn_deb_sample(&s_deb[i], is_pressed(i), now_ms(), BTN_DEBOUNCE_MS);
    bool pending = btn_deb_pending(&s_deb[i]);
    osal_critical_exit_safe(&s_lock);

    if (ev.kind != BTN_DEB_NONE) {
        input_event_t out = {
            .time_ms = ev.time_ms,
            .type    = INPUT_EV_KEY,
            .code    = s_codes[i],
            .value   = ev.kind == BTN_DEB_PRESS ? INPUT_VAL_PRESS : INPUT_VAL_RELEASE,
        };
        drv_input_push_event(&out);
    }
    return pending;
}

static void btn_timer_cb(void *arg)
{
    (void)arg;
    bool again = false;
    for (int i = 0; i < DUNEOS_BTN_GPIO_COUNT; i++)
        again = btn_service(i) || again;
    if (again)
        osal_timer_start(s_timer);
}

static void btn_isr(void *arg)
{
    int i = (int)(intptr_t)arg;

    if (s_sleeping)
        duneos_hal_gpio_wake_mask(s_pins[i]);

    if (btn_service(i)) {
        bool woken = false;
        osal_timer_start_from_isr(s_timer, &woken);
        if (woken)
            osal_yield_from_isr(true);
    }
}

static void btn_arm_edge(int i)
{
    duneos_hal_gpio_set_dir(s_pins[i], DUNEOS_GPIO_DIR_INPUT);
    if (duneos_hal_gpio_set_intr(s_pins[i], DUNEOS_GPIO_INTR_ANYEDGE, btn_isr,
                                 (void *)(intptr_t)i) != 0)
        klog_w(TAG, "button %d: no interrupt, it is not read: %s", i, strerror(errno));
#ifdef DUNEOS_BTN_GPIO_PULLUP
    if (!s_pullup[i])
        return;
#endif
    duneos_hal_gpio_set_pull(s_pins[i], s_active_low[i] ? DUNEOS_GPIO_PULL_UP
                                                        : DUNEOS_GPIO_PULL_DOWN);
}

void btn_irq_start(void)
{
    s_timer = osal_timer_create_static("duneos_btn", BTN_DEBOUNCE_MS, false, btn_timer_cb,
                                       &s_timer_buf);
    if (!s_timer) {
        klog_e(TAG, "no debounce timer, buttons disabled");
        return;
    }
    for (int i = 0; i < DUNEOS_BTN_GPIO_COUNT; i++) {
        btn_deb_init(&s_deb[i]);
        btn_arm_edge(i);
    }
    klog_i(TAG, "%d buttons ready", DUNEOS_BTN_GPIO_COUNT);
}

void btn_irq_sleep_enter(void)
{
    if (!s_timer)
        return;
    s_sleeping = true;
    for (int i = 0; i < DUNEOS_BTN_GPIO_COUNT; i++) {
        if (duneos_hal_gpio_wake_arm(s_pins[i], active_level(i), btn_isr,
                                     (void *)(intptr_t)i) != 0)
            klog_w(TAG, "button %d: no wake line", i);
    }
}

void btn_irq_sleep_leave(void)
{
    if (!s_timer)
        return;
    s_sleeping = false;
    for (int i = 0; i < DUNEOS_BTN_GPIO_COUNT; i++) {
        duneos_hal_gpio_wake_disarm(s_pins[i]);
        btn_arm_edge(i);

        osal_critical_enter(&s_lock);
        btn_deb_adopt(&s_deb[i], is_pressed(i));
        osal_critical_exit(&s_lock);
    }
}

bool btn_irq_wake_active(void)
{
    if (!s_sleeping)
        return false;
    for (int i = 0; i < DUNEOS_BTN_GPIO_COUNT; i++) {
        if (is_pressed(i))
            return true;
    }
    return false;
}

#endif
