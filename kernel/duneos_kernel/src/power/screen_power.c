#include "screen_power.h"

#if DUNEOS_SCREEN_POWER

#include "../drivers/input/drv_input_priv.h"
#include "../drivers/backlight/backlight.h"
#include "../drivers/input/input_sources.h"
#include "../drivers/led/ledtrig_input.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "duneos/screen_idle.h"

#include <errno.h>

/* The panel sleep command is the ST7789's; a MIPI-DSI panel is only darkened by its
 * backlight until a DSI sleep path exists. */
#if defined(CONFIG_DUNEOS_DRV_FB) && !defined(CONFIG_DUNEOS_DRV_FB_DSI)
#define SCREEN_POWER_FB_PANEL 1
#include "../drivers/display/drv_fb_st7789.h"
#endif

#define SCREEN_POWER_TICK_MS      250u
/* The task's deepest paths are klog_i (256 B line + vsnprintf) after the panel
 * call. The BL-only panel call is one backlight update (an LEDC write or a
 * pulse train); the fb path adds the full repaint through the SPI driver,
 * hence the larger stack there. */
#ifdef SCREEN_POWER_FB_PANEL
#define SCREEN_POWER_STACK_BYTES  3072u
#else
#define SCREEN_POWER_STACK_BYTES  2560u
#endif
#define SCREEN_POWER_PRIORITY     3u

static const char *TAG = "duneos/power";

static screen_idle_t s_idle;
static osal_sem_t    s_wake_sem;
static bool          s_wake_pending;

static uint32_t now_ms(void)
{
    return (uint32_t)(duneos_hal_monotonic_us() / 1000);
}

static void panel_off(void)
{
#ifdef SCREEN_POWER_FB_PANEL
    drv_fb_st7789_set_sleep(true);
#else
    backlight_screen_off();
#endif
}

static void panel_on(void)
{
#ifdef SCREEN_POWER_FB_PANEL
    drv_fb_st7789_set_sleep(false);
#else
    backlight_screen_on();
#endif
}

/* The held-key backstop (INPUT-ISR-01, ADR 069). While the input sources sleep,
 * a wake line found active is input even when no interrupt delivered it: this
 * tick is the one periodic kernel timer there is. The event is not delivered to
 * anyone; it only lets the policy light the screen and open its grace window,
 * which swallows the rest of a knob turn. */
static screen_idle_transition_t wake_from_line(void)
{
    input_event_t ev = {
        .time_ms = now_ms(),
        .type    = INPUT_EV_REL,
        .code    = REL_WHEEL,
        .value   = 0,
    };
    bool deliver;

    drv_input_state_lock();
    screen_idle_transition_t tr = screen_idle_event(&s_idle, &ev, &deliver);
    drv_input_state_unlock();
    return tr;
}

static void screen_power_task(void *arg)
{
    (void)arg;
    for (;;) {
        osal_sem_take(s_wake_sem, SCREEN_POWER_TICK_MS);
        ledtrig_input_kick_service();

        drv_input_state_lock();
        screen_idle_transition_t tr = SCREEN_IDLE_NO_CHANGE;
        if (s_wake_pending) {
            s_wake_pending = false;
            tr = SCREEN_IDLE_TO_ON;
        } else {
            tr = screen_idle_tick(&s_idle, now_ms());
        }
        drv_input_state_unlock();

        bool line_active = false;
        if (tr == SCREEN_IDLE_NO_CHANGE && input_sources_sleeping() &&
            input_sources_wake_active()) {
            tr = wake_from_line();
            line_active = true;
        }

        if (tr == SCREEN_IDLE_TO_OFF) {
            panel_off();
            ledtrig_input_screen_off();
            klog_i(TAG, "screen off");
        } else if (tr == SCREEN_IDLE_TO_ON) {
            panel_on();
            ledtrig_input_screen_on();
            klog_i(TAG, "screen on");
        }
        input_sources_step(tr, line_active);
    }
}

void screen_power_init(void)
{
    screen_idle_init(&s_idle, DUNEOS_POWER_SCREEN_OFF_S, now_ms());

    s_wake_sem = osal_sem_create_binary();
    if (!s_wake_sem) {
        klog_e(TAG, "no semaphore, screen policy disabled");
        return;
    }

    osal_task_config_t cfg = {
        .name            = "duneos_pwr",
        .func            = screen_power_task,
        .arg             = NULL,
        .stack_size      = SCREEN_POWER_STACK_BYTES,
        .priority        = SCREEN_POWER_PRIORITY,
        .use_psram_stack = false,
        .core_id         = 0,
        .static_tcb      = NULL,
        .static_stack    = NULL,
    };
    if (osal_task_create(&cfg, NULL) != 0)
        klog_e(TAG, "no task, screen policy disabled");
}

bool screen_power_decide(const input_event_t *ev, bool *wake)
{
    bool deliver = true;
    screen_idle_transition_t tr = screen_idle_event(&s_idle, ev, &deliver);
    *wake = (tr == SCREEN_IDLE_TO_ON);
    if (*wake)
        s_wake_pending = true;
    return deliver;
}

bool screen_power_kick(bool from_isr)
{
    if (!s_wake_sem)
        return false;
    if (from_isr) {
        bool woken = false;
        osal_sem_give_from_isr(s_wake_sem, &woken);
        return woken;
    }
    osal_sem_give(s_wake_sem);
    return false;
}

bool screen_power_is_off(void)
{
    return s_idle.state == SCREEN_IDLE_OFF;
}

int screen_power_get_timeout(uint32_t *seconds)
{
    drv_input_state_lock();
    *seconds = s_idle.timeout_s;
    drv_input_state_unlock();
    return 0;
}

int screen_power_set_timeout(uint32_t seconds)
{
    if (seconds > SCREEN_IDLE_MAX_TIMEOUT_S)
        return -EINVAL;
    drv_input_state_lock();
    screen_idle_set_timeout(&s_idle, seconds, now_ms());
    drv_input_state_unlock();
    return 0;
}

void screen_power_set_display_lock(bool held)
{
    drv_input_state_lock();
    screen_idle_set_display_lock(&s_idle, held, now_ms());
    drv_input_state_unlock();
}

bool screen_power_query_off(void)
{
    drv_input_state_lock();
    bool off = s_idle.state == SCREEN_IDLE_OFF;
    drv_input_state_unlock();
    return off;
}

void screen_power_panel_off(void)
{
    panel_off();
}

#endif
