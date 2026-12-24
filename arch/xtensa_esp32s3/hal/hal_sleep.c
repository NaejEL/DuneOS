/*
 * Deep sleep (ADR 067). The one file that speaks ESP-IDF's sleep vocabulary.
 */

#include "duneos/hal_sleep.h"

#include <errno.h>

#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "soc/soc_caps.h"

/* The key goes back to its driver when the sleep does not happen. */
static int give_back(gpio_num_t pin, int neg_errno)
{
    rtc_gpio_deinit(pin);
    gpio_intr_enable(pin);
    return neg_errno;
}

int duneos_hal_sleep_arm_pin(int gpio_num, bool active_low)
{
    if (gpio_num < 0 || !rtc_gpio_is_valid_gpio((gpio_num_t)gpio_num))
        return -EINVAL;
    const gpio_num_t pin = (gpio_num_t)gpio_num;

    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);

    /* On the RTC mux the pad's digital input no longer follows the key: without this a key
     * that is also a button reports a press, which lights the screen on the way to sleep. */
    gpio_intr_disable(pin);
    if (rtc_gpio_init(pin) != ESP_OK ||
        rtc_gpio_set_direction(pin, RTC_GPIO_MODE_INPUT_ONLY) != ESP_OK)
        return give_back(pin, -EIO);
    esp_err_t pull = active_low
        ? (rtc_gpio_pulldown_dis(pin) == ESP_OK ? rtc_gpio_pullup_en(pin) : ESP_FAIL)
        : (rtc_gpio_pullup_dis(pin) == ESP_OK ? rtc_gpio_pulldown_en(pin) : ESP_FAIL);
    if (pull != ESP_OK)
        return give_back(pin, -EIO);

    /* The pull only holds while the RTC peripherals are powered. */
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
    return esp_sleep_enable_ext1_wakeup_io(1ULL << gpio_num, mode) == ESP_OK
        ? 0 : give_back(pin, -EINVAL);
}

int duneos_hal_sleep_arm_timer(uint32_t seconds)
{
    if (seconds == 0)
        return -EINVAL;
    return esp_sleep_enable_timer_wakeup((uint64_t)seconds * 1000000ULL) == ESP_OK ? 0 : -EINVAL;
}

void duneos_hal_sleep_enter(void)
{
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
