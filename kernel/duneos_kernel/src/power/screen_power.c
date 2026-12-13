#include "screen_power.h"

#if DUNEOS_SCREEN_POWER

#include "../drivers/input/drv_input_priv.h"
#include "duneos/hal_gpio.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "duneos/screen_idle.h"

#include <errno.h>

#ifdef CONFIG_DUNEOS_DRV_FB
#include "../drivers/display/drv_fb_st7789.h"
#endif

#define SCREEN_POWER_TICK_MS      250u
/* The task's deepest paths are klog_i (256 B line + vsnprintf) after the panel
 * call. The BL-only panel call is one GPIO write; the fb path adds the full
 * repaint through the SPI driver, hence the larger stack there. */
#ifdef CONFIG_DUNEOS_DRV_FB
#define SCREEN_POWER_STACK_BYTES  3072u
#else
#define SCREEN_POWER_STACK_BYTES  2560u
#endif
#define SCREEN_POWER_PRIORITY     3u

static const char *TAG = "duneos/power";

static screen_idle_t s_idle;
static osal_sem_t    s_wake_sem;
static bool          s_wake_pending;
static int           s_bl_requested = 1;

static uint32_t now_ms(void)
{
    return (uint32_t)(duneos_hal_monotonic_us() / 1000);
}

static void panel_off(void)
{
#ifdef CONFIG_DUNEOS_DRV_FB
    drv_fb_st7789_set_sleep(true, false);
#elif DUNEOS_DISPLAY_BL_PIN >= 0
    duneos_hal_gpio_set_dir(DUNEOS_DISPLAY_BL_PIN, DUNEOS_GPIO_DIR_OUTPUT);
    duneos_hal_gpio_set_level(DUNEOS_DISPLAY_BL_PIN, 0);
#endif
}

static void panel_on(void)
{
#if defined(CONFIG_DUNEOS_DRV_FB) || DUNEOS_DISPLAY_BL_PIN >= 0
    drv_input_state_lock();
    int level = s_bl_requested;
    drv_input_state_unlock();
#endif
#ifdef CONFIG_DUNEOS_DRV_FB
    drv_fb_st7789_set_sleep(false, level != 0);
#elif DUNEOS_DISPLAY_BL_PIN >= 0
    duneos_hal_gpio_set_level(DUNEOS_DISPLAY_BL_PIN, level);
#endif
}

static void screen_power_task(void *arg)
{
    (void)arg;
    for (;;) {
        osal_sem_take(s_wake_sem, SCREEN_POWER_TICK_MS);

        drv_input_state_lock();
        screen_idle_transition_t tr = SCREEN_IDLE_NO_CHANGE;
        if (s_wake_pending) {
            s_wake_pending = false;
            tr = SCREEN_IDLE_TO_ON;
        } else {
            tr = screen_idle_tick(&s_idle, now_ms());
        }
        drv_input_state_unlock();

        if (tr == SCREEN_IDLE_TO_OFF) {
            panel_off();
            klog_i(TAG, "screen off");
        } else if (tr == SCREEN_IDLE_TO_ON) {
            panel_on();
            klog_i(TAG, "screen on");
        }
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

bool screen_power_bl_write_allowed(int pin, int level)
{
#if DUNEOS_DISPLAY_BL_PIN >= 0
    if (pin != DUNEOS_DISPLAY_BL_PIN)
        return true;
    drv_input_state_lock();
    s_bl_requested = level ? 1 : 0;
    bool off = (s_idle.state == SCREEN_IDLE_OFF);
    drv_input_state_unlock();
    return !off;
#else
    (void)pin; (void)level;
    return true;
#endif
}

#endif
