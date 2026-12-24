#include "backlight.h"

#ifdef CONFIG_DUNEOS_DRV_BACKLIGHT

#include "backlight_level.h"
#include "board_config.h"
#include "../../vfs/vfs_sysfs.h"
#include "duneos/driver_init.h"
#include "duneos/hal_gpio.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

#if defined(DUNEOS_DISPLAY_BL_MODE_PWM)
#include "duneos/hal_pwm.h"
#elif defined(DUNEOS_DISPLAY_BL_MODE_PULSE)
#include "duneos/hal_time.h"
#endif

#include <errno.h>

#define BL_APPLIED_NONE       UINT32_MAX
#define AW9364_PULSE_HALF_US  5u
#define AW9364_SETTLE_US      100u
#define AW9364_OFF_HOLD_MS    4u

static const char *TAG = "duneos/drv_backlight";

static osal_mutex_t s_lock;
static bool         s_ready;
static uint32_t     s_level = BACKLIGHT_PERCENT_MAX;
static bool         s_lit;
static bool         s_screen_off;
static uint32_t     s_applied = BL_APPLIED_NONE;

#ifdef DUNEOS_DISPLAY_BUS_MIPI_DSI
/* The panel driver (priority 5) lights the screen before this driver (priority 8) is up:
 * that request is kept here and applied when the PWM exists, or the first duty written
 * is 0 and nothing ever lights the panel again. */
static bool         s_lit_early;
#endif

#ifdef DUNEOS_DISPLAY_BL_MODE_PWM
static uint32_t        s_max_duty;
#endif

#ifdef DUNEOS_DISPLAY_BL_MODE_PULSE
static unsigned        s_step;
static osal_spinlock_t s_pulse_mux = OSAL_SPINLOCK_INIT;
#endif

static void line_set(bool on)
{
    duneos_hal_gpio_set_level(DUNEOS_DISPLAY_BL_PIN, on != (DUNEOS_DISPLAY_BL_ACTIVE_LOW != 0));
}

#if defined(DUNEOS_DISPLAY_BL_MODE_PWM)

static int hw_init(void)
{
    return duneos_hal_pwm_init(DUNEOS_DISPLAY_BL_PIN, DUNEOS_DISPLAY_BL_PWM_FREQ_HZ,
                               &s_max_duty);
}

static void hw_apply(uint32_t pct)
{
    duneos_hal_pwm_set_duty(
        backlight_duty(pct, s_max_duty, DUNEOS_DISPLAY_BL_ACTIVE_LOW != 0));
}

#define BL_HW_STEPS()  (s_max_duty + 1u)
#define BL_DIMMABLE    1u
#define BL_MODE_NAME   "pwm"
#define BL_FREQ_HZ()   ((unsigned)DUNEOS_DISPLAY_BL_PWM_FREQ_HZ)

#elif defined(DUNEOS_DISPLAY_BL_MODE_PULSE)

static int hw_init(void)
{
    int rc = duneos_hal_gpio_set_dir(DUNEOS_DISPLAY_BL_PIN, DUNEOS_GPIO_DIR_OUTPUT);
    if (rc != 0)
        return -EIO;
    line_set(false);
    osal_delay_ms(AW9364_OFF_HOLD_MS);
    s_step = 0;
    return 0;
}

static void hw_apply(uint32_t pct)
{
    unsigned target = backlight_pulse_step(pct);
    if (target == 0) {
        if (s_step != 0) {
            line_set(false);
            osal_delay_ms(AW9364_OFF_HOLD_MS);
            s_step = 0;
        }
        return;
    }
    if (s_step == 0) {
        line_set(true);
        duneos_hal_delay_us(AW9364_SETTLE_US);
        s_step = BACKLIGHT_PULSE_STEPS;
    }
    unsigned n = backlight_pulse_count(s_step, target);
    osal_critical_enter(&s_pulse_mux);
    for (unsigned i = 0; i < n; i++) {
        line_set(false);
        duneos_hal_delay_us(AW9364_PULSE_HALF_US);
        line_set(true);
        duneos_hal_delay_us(AW9364_PULSE_HALF_US);
    }
    osal_critical_exit(&s_pulse_mux);
    s_step = target;
}

#define BL_HW_STEPS()  BACKLIGHT_PULSE_STEPS
#define BL_DIMMABLE    1u
#define BL_MODE_NAME   "pulse"
#define BL_FREQ_HZ()   0u

#else

static int hw_init(void)
{
    if (duneos_hal_gpio_set_dir(DUNEOS_DISPLAY_BL_PIN, DUNEOS_GPIO_DIR_OUTPUT) != 0)
        return -EIO;
    line_set(false);
    return 0;
}

static void hw_apply(uint32_t pct)
{
    line_set(pct != 0);
}

#define BL_HW_STEPS()  1u
#define BL_DIMMABLE    0u
#define BL_MODE_NAME   "switch"
#define BL_FREQ_HZ()   0u

#endif

static void refresh_locked(void)
{
    uint32_t want = (s_lit && !s_screen_off) ? s_level : 0;
    if (want == s_applied)
        return;
    hw_apply(want);
    s_applied = want;
#ifdef DUNEOS_DISPLAY_BUS_MIPI_DSI
    klog_i(TAG, "backlight: %u%% applied (lit %d, screen %s)", (unsigned)want, (int)s_lit,
           s_screen_off ? "off" : "on");
#endif
}

static void with_lock(bool lit_set, bool lit, int screen_off)
{
    if (!s_ready) {
        /* Failed init: the idle policy must still darken and relight the panel. */
        if (screen_off >= 0) {
            duneos_hal_gpio_set_dir(DUNEOS_DISPLAY_BL_PIN, DUNEOS_GPIO_DIR_OUTPUT);
            line_set(screen_off == 0);
        }
        return;
    }
    osal_mutex_lock(s_lock);
    if (lit_set)
        s_lit = lit;
    if (screen_off >= 0)
        s_screen_off = screen_off != 0;
    refresh_locked();
    osal_mutex_unlock(s_lock);
}

void backlight_lit(bool on)
{
    if (!s_ready) {
        /* A failed driver init must not leave the panel dark: plain on/off. */
#ifdef DUNEOS_DISPLAY_BUS_MIPI_DSI
        s_lit_early = on;
#endif
        duneos_hal_gpio_set_dir(DUNEOS_DISPLAY_BL_PIN, DUNEOS_GPIO_DIR_OUTPUT);
        line_set(on);
        return;
    }
    with_lock(true, on, -1);
}
void backlight_screen_off(void)    { with_lock(false, false, 1); }
void backlight_screen_on(void)     { with_lock(false, false, 0); }

bool backlight_owns_pin(int pin)
{
    return s_ready && pin == DUNEOS_DISPLAY_BL_PIN;
}

static int backlight_init(void)
{
    s_lock = osal_mutex_create();
    if (!s_lock) {
        klog_e(TAG, "no mutex, backlight left to /dev/gpiochip0");
        return -1;
    }
    int rc = hw_init();
    if (rc != 0) {
        klog_e(TAG, "backlight init failed (%d), left to /dev/gpiochip0", rc);
        return -1;
    }
#ifdef DUNEOS_DISPLAY_BUS_MIPI_DSI
    s_lit = s_lit_early;
    s_ready = true;
    klog_i(TAG, "backlight: pin %d, %s, %u Hz, %u steps, active %s, lit %d at %u%%",
           DUNEOS_DISPLAY_BL_PIN, BL_MODE_NAME, BL_FREQ_HZ(), (unsigned)BL_HW_STEPS(),
           DUNEOS_DISPLAY_BL_ACTIVE_LOW ? "low" : "high", (int)s_lit, (unsigned)s_level);
    osal_mutex_lock(s_lock);
    refresh_locked();
    osal_mutex_unlock(s_lock);
    return 0;
#else
    hw_apply(0);
    s_applied = 0;
    s_ready = true;
    return 0;
#endif
}

/* A switch-only backlight reports max_brightness 1, as a Linux driver of one level does. */
#define BL_MAX_BRIGHTNESS  (BL_DIMMABLE ? BACKLIGHT_PERCENT_MAX : 1u)

static int sys_get(uint32_t *level)
{
    osal_mutex_lock(s_lock);
    *level = BL_DIMMABLE ? s_level : (s_level != 0);
    osal_mutex_unlock(s_lock);
    return 0;
}

static int sys_get_actual(uint32_t *level)
{
    osal_mutex_lock(s_lock);
    uint32_t want = (s_lit && !s_screen_off) ? s_level : 0;
    *level = BL_DIMMABLE ? want : (want != 0);
    osal_mutex_unlock(s_lock);
    return 0;
}

static int sys_set(uint32_t level)
{
    if (level > BL_MAX_BRIGHTNESS)
        return -EINVAL;
    uint32_t pct = BL_DIMMABLE ? level : (level ? BACKLIGHT_PERCENT_MAX : 0);
    osal_mutex_lock(s_lock);
    s_level = pct;
    refresh_locked();
    osal_mutex_unlock(s_lock);
    return 0;
}

static const duneos_backlight_ops_t s_sys_ops = {
    .max        = BL_MAX_BRIGHTNESS,
    .get        = sys_get,
    .get_actual = sys_get_actual,
    .set        = sys_set,
};

void drv_backlight_register(void)
{
    if (backlight_init() == 0)
        duneos_sysfs_backlight_register(&s_sys_ops);
}

/* A MIPI-DSI panel is powered, reset and scanning only once /dev/fb0 is up (priority
 * 5): /sys/class/backlight/backlight0 then appears after the panel, never before it. */
#ifdef DUNEOS_DISPLAY_BUS_MIPI_DSI
#define BACKLIGHT_DRIVER_PRIO 8
#else
#define BACKLIGHT_DRIVER_PRIO 2
#endif
DUNEOS_DRIVER_REGISTER(BACKLIGHT_DRIVER_PRIO, drv_backlight_register);

#endif
