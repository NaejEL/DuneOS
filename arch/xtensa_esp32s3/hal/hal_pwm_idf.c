/*
 * PWM HAL backend on ESP-IDF's LEDC driver, kept for the comparison build of HAL-LL-01 only
 * (DUNEOS_HAL_PWM_BACKEND=idf at configure time, arch.cmake). A shipped image never carries
 * it; the stage that follows deletes it.
 */
#include "duneos/hal_pwm.h"

#include "driver/ledc.h"
#include "esp_err.h"

#include <errno.h>
#include <stdbool.h>

#define PWM_SPEED_MODE   LEDC_LOW_SPEED_MODE
#define PWM_TIMER        LEDC_TIMER_0
#define PWM_CHANNEL      LEDC_CHANNEL_0
#define PWM_RESOLUTION   LEDC_TIMER_10_BIT
#define PWM_MAX_DUTY     ((1u << PWM_RESOLUTION) - 1u)

static bool s_ready;

int duneos_hal_pwm_init(int gpio_num, uint32_t freq_hz, uint32_t *max_duty)
{
    ledc_timer_config_t timer = {
        .speed_mode      = PWM_SPEED_MODE,
        .duty_resolution = PWM_RESOLUTION,
        .timer_num       = PWM_TIMER,
        .freq_hz         = freq_hz,
        .clk_cfg         = LEDC_AUTO_CLK,
    };
    if (ledc_timer_config(&timer) != ESP_OK)
        return -EINVAL;

    ledc_channel_config_t ch = {
        .gpio_num   = gpio_num,
        .speed_mode = PWM_SPEED_MODE,
        .channel    = PWM_CHANNEL,
        .intr_type  = LEDC_INTR_DISABLE,
        .timer_sel  = PWM_TIMER,
        .duty       = 0,
        .hpoint     = 0,
    };
    if (ledc_channel_config(&ch) != ESP_OK)
        return -EINVAL;

    s_ready = true;
    *max_duty = PWM_MAX_DUTY;
    return 0;
}

int duneos_hal_pwm_set_duty(uint32_t duty)
{
    if (!s_ready)
        return -ENODEV;
    if (duty > PWM_MAX_DUTY)
        return -EINVAL;
    if (ledc_set_duty(PWM_SPEED_MODE, PWM_CHANNEL, duty) != ESP_OK)
        return -EINVAL;
    return ledc_update_duty(PWM_SPEED_MODE, PWM_CHANNEL) == ESP_OK ? 0 : -EINVAL;
}

/* Read by hal_pwm_probe.c to name the backend it measured. */
const char duneos_hal_pwm_idf_marker = 1;
