/*
 * Comparison probe of HAL-LL-01 (chosen at configure time by the environment, arch.cmake): never in
 * a shipped image. After the backlight driver, it drives the HAL through 0, 1, 50 and 100 %,
 * reads the LEDC registers back with the LL getters, and samples the pad for 100 ms at 50 %.
 * The same file measures either backend, so the two transcripts differ only in the first line.
 */
#include "sdkconfig.h"
#include "board_config.h"

#if defined(CONFIG_DUNEOS_DRV_BACKLIGHT) && defined(DUNEOS_DISPLAY_BL_MODE_PWM)

#include "duneos/driver_init.h"
#include "duneos/hal_pwm.h"
#include "duneos/klog.h"

#include "ll_idf.h"

#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "hal/gpio_ll.h"
#include "hal/ledc_ll.h"
#include "hal/ledc_periph.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#define PROBE_SETTLE_US   5000
#define PROBE_WINDOW_US   100000
#define PROBE_PERIODS_TOL 2
#define PROBE_SHARE_TOL   2

static const char *TAG = "duneos/pwm_probe";

extern const char duneos_hal_pwm_idf_marker __attribute__((weak));

static void read_back(const char *step)
{
    ledc_dev_t *dev = LEDC_LL_GET_HW(0);
    ledc_slow_clk_sel_t slow;
    ledc_clk_src_t src;
    ledc_timer_t timer;
    uint32_t div, res, hpoint, duty;
    gpio_io_config_t io;

    ledc_ll_get_slow_clk_sel(dev, &slow);
    ledc_ll_get_clock_source(dev, LEDC_LOW_SPEED_MODE, LEDC_TIMER_0, &src);
    ledc_ll_get_clock_divider(dev, LEDC_LOW_SPEED_MODE, LEDC_TIMER_0, &div);
    ledc_ll_get_duty_resolution(dev, LEDC_LOW_SPEED_MODE, LEDC_TIMER_0, &res);
    ledc_ll_get_channel_timer(dev, LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, &timer);
    ledc_ll_get_hpoint(dev, LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, &hpoint);
    ledc_ll_get_duty(dev, LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, &duty);
    gpio_ll_get_io_config(GPIO_LL_GET_HW(0), DUNEOS_DISPLAY_BL_PIN, &io);

    klog_i(TAG, "%s: slow_clk=%d timer_clk=%d div=%u res=%u timer=%d hpoint=%u duty=%u sig_out=%u "
                "expect_sig=%u",
           step, (int)slow, (int)src, (unsigned)div, (unsigned)res, (int)timer, (unsigned)hpoint,
           (unsigned)duty, (unsigned)io.sig_out,
           (unsigned)ledc_periph_signal[0].speed_mode[LEDC_LOW_SPEED_MODE].sig_out_idx[LEDC_CHANNEL_0]);
}

static void sample_pad(uint32_t freq_hz)
{
    gpio_dev_t *gpio = GPIO_LL_GET_HW(0);
    gpio_ll_input_enable(gpio, DUNEOS_DISPLAY_BL_PIN);

    uint32_t periods = 0, high = 0, total = 0;
    int last = gpio_ll_get_level(gpio, DUNEOS_DISPLAY_BL_PIN);
    int64_t end = esp_timer_get_time() + PROBE_WINDOW_US;
    while (esp_timer_get_time() < end) {
        int level = gpio_ll_get_level(gpio, DUNEOS_DISPLAY_BL_PIN);
        if (level && !last)
            periods++;
        last = level;
        high += (uint32_t)level;
        total++;
    }
    uint32_t share_x10 = total ? (high * 1000u) / total : 0;
    uint32_t want = freq_hz / 10u;
    bool ok = periods + PROBE_PERIODS_TOL >= want && periods <= want + PROBE_PERIODS_TOL &&
              share_x10 + 10u * PROBE_SHARE_TOL >= 500u && share_x10 <= 500u + 10u * PROBE_SHARE_TOL;
    klog_i(TAG, "sample 50%% over 100 ms: periods=%u (want %u +-%d) high=%u.%u%% (want 50 +-%d) %s",
           (unsigned)periods, (unsigned)want, PROBE_PERIODS_TOL, (unsigned)(share_x10 / 10u),
           (unsigned)(share_x10 % 10u), PROBE_SHARE_TOL, ok ? "ok" : "FAIL");
}

static void probe_run(void)
{
    uint32_t max_duty = 0;
    uint32_t freq = (uint32_t)DUNEOS_DISPLAY_BL_PWM_FREQ_HZ;

    klog_i(TAG, "backend=%s, esp-idf 6.1.1, pin %d, %u Hz",
           &duneos_hal_pwm_idf_marker ? "idf" : "ll", DUNEOS_DISPLAY_BL_PIN, (unsigned)freq);
    /* The backlight driver already routed this pad: without the release both backends would report
     * a second user, the LL one in klog and the LEDC driver on the console. */
    ll_gpio_release(DUNEOS_DISPLAY_BL_PIN);
    int rc = duneos_hal_pwm_init(DUNEOS_DISPLAY_BL_PIN, freq, &max_duty);
    if (rc != 0) {
        klog_e(TAG, "init failed (%d)", rc);
        return;
    }
    esp_rom_delay_us(PROBE_SETTLE_US);
    read_back("init");

    static const uint32_t percents[] = { 0, 1, 50, 100 };
    for (unsigned i = 0; i < sizeof(percents) / sizeof(percents[0]); i++) {
        uint32_t duty = (max_duty * percents[i]) / 100u;
        duneos_hal_pwm_set_duty(duty);
        esp_rom_delay_us(PROBE_SETTLE_US);
        char step[16];
        snprintf(step, sizeof step, "%u%%", (unsigned)percents[i]);
        read_back(step);
        if (percents[i] == 50)
            sample_pad(freq);
    }
}

DUNEOS_DRIVER_REGISTER(9, probe_run);

#endif
