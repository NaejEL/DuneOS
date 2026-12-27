/*
 * PWM HAL backend — duneos/hal_pwm.h on the LEDC low-level layer (hal/ledc_ll.h), not on
 * ESP-IDF's esp_driver_ledc (ADR 085). One low-speed timer, one channel, 10 bits.
 *
 * Callers serialise: the one user, drv_backlight, holds its lock around every call. The LL
 * functions take no lock of their own. The clock and reset gates go through ll_idf.h.
 */
#include "duneos/hal_pwm.h"

#include "ll_idf.h"
#include "ll_pwm_div.h"

#include "esp_rom_sys.h"
#include "hal/gpio_types.h"
#include "hal/ledc_ll.h"
#include "hal/ledc_periph.h"

#include <errno.h>
#include <stdbool.h>

#define PWM_SPEED_MODE   LEDC_LOW_SPEED_MODE
#define PWM_TIMER        LEDC_TIMER_0
#define PWM_CHANNEL      LEDC_CHANNEL_0
#define PWM_RESOLUTION   10u
#define PWM_MAX_DUTY     ((1u << PWM_RESOLUTION) - 1u)
#define PWM_DEV          LEDC_LL_GET_HW(0)

static bool s_hw_up;
static bool s_ready;

static void hw_bring_up(ledc_dev_t *dev)
{
    LL_PERIPH_ATOMIC() {
        ledc_ll_enable_bus_clock(0, true);
        ledc_ll_reset_register(0);
    }
    LL_PERIPH_ATOMIC() {
        ledc_ll_enable_clock(0, true);
    }
    ledc_ll_mem_power_by_pmu(dev);
    ledc_ll_mem_set_low_power_mode(dev, LEDC_LL_MEM_LP_MODE_SHUT_DOWN);
    s_hw_up = true;
}

static int global_clock_select(ledc_dev_t *dev, ledc_slow_clk_sel_t glb)
{
    static bool chosen;
    static ledc_slow_clk_sel_t current;
    if (chosen && current == glb)
        return 0;
    if (!ll_clk_src_enable(glb))
        return -EINVAL;
    LL_PERIPH_ATOMIC() {
        ledc_ll_set_slow_clk_sel(dev, glb);
    }
    chosen = true;
    current = glb;
    return 0;
}

static int timer_divider_pick(uint32_t freq_hz, uint32_t *div, ledc_clk_src_t *timer_src,
                              ledc_slow_clk_sel_t *glb)
{
#if SOC_LEDC_HAS_TIMER_SPECIFIC_MUX
    static const ledc_clk_src_t specific[] = LEDC_LL_TIMER_SPECIFIC_CLOCKS;
    for (unsigned i = 0; i < sizeof(specific) / sizeof(specific[0]); i++) {
        if (ll_pwm_divider(ll_clk_src_hz(specific[i], false), freq_hz, PWM_RESOLUTION, div) == 0) {
            *timer_src = specific[i];
            *glb = LEDC_SLOW_CLK_APB;
            return 0;
        }
    }
#endif
    static const ledc_slow_clk_sel_t globals[] = LEDC_LL_GLOBAL_CLOCKS;
    for (unsigned i = 0; i < sizeof(globals) / sizeof(globals[0]); i++) {
        uint32_t hz = ll_clk_src_hz(globals[i], globals[i] == LEDC_SLOW_CLK_RC_FAST);
        if (ll_pwm_divider(hz, freq_hz, PWM_RESOLUTION, div) == 0) {
            *timer_src = LEDC_SCLK;
            *glb = globals[i];
            return 0;
        }
    }
    return -EINVAL;
}

static int timer_config(ledc_dev_t *dev, uint32_t freq_hz)
{
    uint32_t div;
    ledc_clk_src_t timer_src;
    ledc_slow_clk_sel_t glb;
    if (timer_divider_pick(freq_hz, &div, &timer_src, &glb) != 0)
        return -EINVAL;

    ledc_ll_enable_timer_power(dev, PWM_SPEED_MODE, PWM_TIMER, true);
    if (global_clock_select(dev, glb) != 0)
        return -EINVAL;
    ledc_ll_set_clock_divider(dev, PWM_SPEED_MODE, PWM_TIMER, div);
#if SOC_LEDC_HAS_TIMER_SPECIFIC_MUX
    ledc_ll_set_clock_source(dev, PWM_SPEED_MODE, PWM_TIMER, timer_src);
#else
    (void)timer_src;
#endif
    ledc_ll_set_duty_resolution(dev, PWM_SPEED_MODE, PWM_TIMER, PWM_RESOLUTION);
    ledc_ll_ls_timer_update(dev, PWM_SPEED_MODE, PWM_TIMER);
    ledc_ll_timer_resume(dev, PWM_SPEED_MODE, PWM_TIMER);
    ledc_ll_timer_rst(dev, PWM_SPEED_MODE, PWM_TIMER);
    return 0;
}

/* The ESP32 cannot take new fade parameters while the last duty update runs (ledc.c
 * _ledc_fade_hw_acquire); the driver waits with no bound, this one gives up after 10 ms. */
static void duty_update_wait(ledc_dev_t *dev)
{
#if !SOC_LEDC_SUPPORT_FADE_STOP
    for (int i = 0; i < 100 && !ledc_ll_is_duty_update_done(dev, PWM_SPEED_MODE, PWM_CHANNEL); i++)
        esp_rom_delay_us(100);
#else
    (void)dev;
#endif
}

static void duty_write(ledc_dev_t *dev, uint32_t duty)
{
    ledc_ll_set_duty_int_part(dev, PWM_SPEED_MODE, PWM_CHANNEL, duty);
#if SOC_LEDC_GAMMA_CURVE_FADE_SUPPORTED
    ledc_ll_set_fade_param_range(dev, PWM_SPEED_MODE, PWM_CHANNEL, 0, 1, 1, 0, 1);
    ledc_ll_set_range_number(dev, PWM_SPEED_MODE, PWM_CHANNEL, 1);
    for (int range = 1; range < SOC_LEDC_GAMMA_CURVE_FADE_RANGE_MAX; range++)
        ledc_ll_set_fade_param_range(dev, PWM_SPEED_MODE, PWM_CHANNEL, range, 0, 0, 0, 0);
#else
    ledc_ll_set_fade_param(dev, PWM_SPEED_MODE, PWM_CHANNEL, 1, 1, 0, 1);
#endif
}

static void duty_start(ledc_dev_t *dev)
{
    ledc_ll_set_sig_out_en(dev, PWM_SPEED_MODE, PWM_CHANNEL, true);
    ledc_ll_set_duty_start(dev, PWM_SPEED_MODE, PWM_CHANNEL);
    ledc_ll_ls_channel_update(dev, PWM_SPEED_MODE, PWM_CHANNEL);
}

int duneos_hal_pwm_init(int gpio_num, uint32_t freq_hz, uint32_t *max_duty)
{
    if (!GPIO_IS_VALID_OUTPUT_GPIO(gpio_num) || freq_hz == 0)
        return -EINVAL;

    ledc_dev_t *dev = PWM_DEV;
    if (!s_hw_up)
        hw_bring_up(dev);

    if (timer_config(dev, freq_hz) != 0)
        return -EINVAL;

    ledc_ll_enable_channel_power(dev, PWM_SPEED_MODE, PWM_CHANNEL, true);
    ledc_ll_set_hpoint(dev, PWM_SPEED_MODE, PWM_CHANNEL, 0);
    duty_write(dev, 0);
    duty_start(dev);
    ledc_ll_bind_channel_timer(dev, PWM_SPEED_MODE, PWM_CHANNEL, PWM_TIMER);
    ledc_ll_ls_channel_update(dev, PWM_SPEED_MODE, PWM_CHANNEL);
    ll_gpio_release(gpio_num);   /* the panel driver may have lit this pad already, as a plain output */
    ll_gpio_route_out(gpio_num,
                      ledc_periph_signal[0].speed_mode[PWM_SPEED_MODE].sig_out_idx[PWM_CHANNEL]);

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
    ledc_dev_t *dev = PWM_DEV;
    duty_update_wait(dev);
    duty_write(dev, duty);
    duty_start(dev);
    return 0;
}
