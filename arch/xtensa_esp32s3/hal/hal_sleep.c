/*
 * Deep sleep (ADR 067). The one file that speaks ESP-IDF's sleep vocabulary.
 *
 * Written on hal/rtc_io_ll.h and no driver/ header (ADR 085): ESP-IDF's own
 * esp_deep_sleep_start() routes the wake pad to the RTC mux and enables its input, so the pad
 * stays a digital input, readable by its driver, for as long as a sleep can still be refused.
 * Re-read against ESP-IDF 6.1.1 (sleep_modes.c: ext1_wakeup_prepare, esp_sleep_disable_wakeup_source).
 */

#include "duneos/hal_sleep.h"

#include <errno.h>

#include "duneos/hal_gpio.h"
#include "ll_idf.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "hal/rtc_io_ll.h"
#include "hal/rtc_io_periph.h"
#include "soc/soc_caps.h"

static int s_armed_pin = -1;

static int rtcio_of(int gpio_num)
{
    if (gpio_num < 0 || gpio_num >= SOC_GPIO_PIN_COUNT)
        return -1;
    return rtc_io_num_map[gpio_num];
}

void duneos_hal_sleep_disarm(void)
{
    /* Only the two sources this file and the timer own: the light-sleep GPIO wake the input
     * drivers armed must survive a sleep that is refused. */
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_EXT1);
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
    if (s_armed_pin >= 0) {
        const int rtcio = rtcio_of(s_armed_pin);
        rtcio_ll_pullup_disable(rtcio);
        rtcio_ll_pulldown_disable(rtcio);
        s_armed_pin = -1;
    }
#if SOC_PM_SUPPORT_RTC_PERIPH_PD
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_AUTO);
#endif
#if SOC_PM_SUPPORT_RTC_SLOW_MEM_PD
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_SLOW_MEM, ESP_PD_OPTION_AUTO);
#endif
}

int duneos_hal_sleep_arm_pin(int gpio_num, bool active_low)
{
    const int rtcio = rtcio_of(gpio_num);
    if (rtcio < 0)
        return -EINVAL;

    duneos_hal_sleep_disarm();

    /* The RTC pull acts once ESP-IDF routes the pad to the RTC mux, at the start of the sleep,
     * and only while the RTC peripherals stay powered. The digital pull of the pad is untouched. */
    s_armed_pin = gpio_num;
    if (active_low) {
        rtcio_ll_pulldown_disable(rtcio);
        rtcio_ll_pullup_enable(rtcio);
    } else {
        rtcio_ll_pullup_disable(rtcio);
        rtcio_ll_pulldown_enable(rtcio);
    }
#if SOC_PM_SUPPORT_RTC_PERIPH_PD
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
#endif
    /* The klog ring lives in RTC slow memory (RAM-03): keep it through the sleep. */
#if SOC_PM_SUPPORT_RTC_SLOW_MEM_PD
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_SLOW_MEM, ESP_PD_OPTION_ON);
#endif

#ifdef CONFIG_IDF_TARGET_ESP32
    const esp_sleep_ext1_wakeup_mode_t mode =
        active_low ? ESP_EXT1_WAKEUP_ALL_LOW : ESP_EXT1_WAKEUP_ANY_HIGH;
#else
    const esp_sleep_ext1_wakeup_mode_t mode =
        active_low ? ESP_EXT1_WAKEUP_ANY_LOW : ESP_EXT1_WAKEUP_ANY_HIGH;
#endif
    if (esp_sleep_enable_ext1_wakeup_io(1ULL << gpio_num, mode) != ESP_OK) {
        duneos_hal_sleep_disarm();
        return -EINVAL;
    }
    return 0;
}

int duneos_hal_sleep_arm_timer(uint32_t seconds)
{
    if (seconds == 0)
        return -EINVAL;
    if (esp_sleep_enable_timer_wakeup((uint64_t)seconds * 1000000ULL) != ESP_OK)
        return -EINVAL;
    return 0;
}

void duneos_hal_sleep_enter(void)
{
    /* Nothing can refuse the sleep from here on. Once the pad is on the RTC mux its digital
     * input no longer follows the key: without this a key that is also a button reports a
     * press, which lights the screen on the way to sleep. */
    if (s_armed_pin >= 0)
        duneos_hal_gpio_wake_mask(s_armed_pin);
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_GPIO);
    esp_deep_sleep_start();
}

duneos_sleep_wake_t duneos_hal_sleep_wake(int *pin)
{
    if (pin)
        *pin = -1;
    if (esp_reset_reason() != ESP_RST_DEEPSLEEP)
        return DUNEOS_SLEEP_WAKE_NONE;

    const uint32_t causes = esp_sleep_get_wakeup_causes();
    if (causes & BIT(ESP_SLEEP_WAKEUP_EXT1)) {
        if (pin) {
            const uint64_t mask = esp_sleep_get_ext1_wakeup_status();
            for (int g = 0; g < 64; g++) {
                if (mask & (1ULL << g)) {
                    *pin = g;
                    break;
                }
            }
        }
        return DUNEOS_SLEEP_WAKE_PIN;
    }
    if (causes & BIT(ESP_SLEEP_WAKEUP_TIMER))
        return DUNEOS_SLEEP_WAKE_TIMER;
    return DUNEOS_SLEEP_WAKE_OTHER;
}
