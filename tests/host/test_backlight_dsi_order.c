/*
 * drv_backlight.c on a MIPI-DSI board, compiled from the shipped source against the
 * pthread OSAL and fake HAL seams. The panel driver (priority 5) asks for light before
 * this driver (priority 8) exists; the PWM must come up lit, not at duty 0.
 */

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "duneos/backlight_ioctl.h"
#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/hal_gpio.h"
#include "duneos/klog.h"
#include "tassert.h"

#include "backlight.h"

static const duneos_dev_driver_t *s_drv;
static uint32_t s_duty;
static int      s_duty_writes;
static int      s_pwm_pin, s_gpio_level = -1;
static uint32_t s_pwm_freq;
static char     s_log[512];

int duneos_dev_register(const duneos_dev_driver_t *d) { s_drv = d; return 0; }
void _duneos_driver_record(int prio, duneos_driver_init_fn fn, const char *name) { (void)prio; (void)fn; (void)name; }

int duneos_hal_gpio_set_dir(int pin, duneos_gpio_dir_t dir) { (void)pin; (void)dir; return 0; }
int duneos_hal_gpio_set_level(int pin, int v) { (void)pin; s_gpio_level = v; return 0; }

int duneos_hal_pwm_init(int pin, uint32_t freq_hz, uint32_t *max_duty)
{
    s_pwm_pin = pin;
    s_pwm_freq = freq_hz;
    *max_duty = 1023u;
    return 0;
}

int duneos_hal_pwm_set_duty(uint32_t duty)
{
    s_duty = duty;
    s_duty_writes++;
    return 0;
}

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    char line[160];
    va_list ap;
    (void)level; (void)tag;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    strncat(s_log, line, sizeof s_log - strlen(s_log) - 1);
    strncat(s_log, "\n", sizeof s_log - strlen(s_log) - 1);
}

void drv_backlight_register(void);

static void reset(void)
{
    s_duty = 7777; s_duty_writes = 0; s_log[0] = '\0'; s_gpio_level = -1;
}

static int set_level(uint32_t pct)
{
    return s_drv->ioctl(NULL, BACKLIGHT_SET, &pct);
}

int main(void)
{
    drv_backlight_register();
    CHECK(s_drv != NULL);

    /* What drv_fb_dsi.c does at priority 5, before the PWM exists. */
    reset();
    backlight_lit(true);
    CHECK_INT(s_gpio_level, 1);
    CHECK_INT(s_drv->init(), 0);

    CHECK_INT(s_pwm_pin, 23);
    CHECK_INT(s_pwm_freq, 1000);
    CHECK_INT(s_duty, 1023);                       /* lit at the default 100% */
    CHECK(strstr(s_log, "pin 23, pwm, 1000 Hz") != NULL);
    CHECK(strstr(s_log, "active high") != NULL);
    CHECK(strstr(s_log, "lit 1 at 100%") != NULL);
    CHECK(strstr(s_log, "100% applied") != NULL);

    CHECK_INT(set_level(50), 0);
    CHECK_INT(s_duty, 511);
    CHECK_INT(set_level(0), 0);
    CHECK_INT(s_duty, 0);
    CHECK_INT(set_level(100), 0);
    CHECK_INT(s_duty, 1023);

    backlight_screen_off();
    CHECK_INT(s_duty, 0);
    backlight_screen_on();
    CHECK_INT(s_duty, 1023);

    backlight_lit(false);
    CHECK_INT(s_duty, 0);
    backlight_lit(true);
    CHECK_INT(s_duty, 1023);

    return t_report("test_backlight_dsi_order");
}
