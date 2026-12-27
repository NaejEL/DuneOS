/*
 * ESP-IDF's names for its GPIO driver, answered by hal_gpio.c (ADR 085). What is left of ESP-IDF in the
 * image still configures its own pads: the SD host, the SPI bus, the sleep code, the PHY's antennas, the
 * host side of a companion chip, TinyUSB's cable detection. The link sends their calls here
 * (arch.cmake), so one lock covers a pad's registers for the whole image, and a pad of the USB connector
 * is protected from them as it is from DuneOS's drivers (ll_pad.h).
 *
 * Only the names that have a caller in a shipped image are here; another one is a link error.
 */
#include "hal_gpio_priv.h"
#include "ll_idf.h"

#include "esp_err.h"
#include "hal/gpio_ll.h"
#include "hal/gpio_types.h"
#include "soc/gpio_periph.h"
#include "soc/soc_caps.h"
#if SOC_RTCIO_PIN_COUNT > 0
#include "hal/rtc_io_ll.h"
#include "hal/rtc_io_periph.h"
#endif

#define GPIO_HW GPIO_LL_GET_HW(0)

/* gpio_config_t of driver/gpio.h, as far as it is read. */
typedef struct {
    uint64_t        pin_bit_mask;
    gpio_mode_t     mode;
    gpio_pullup_t   pull_up_en;
    gpio_pulldown_t pull_down_en;
    gpio_int_type_t intr_type;
} pads_config_t;

/* Runs one register call on a valid pad, under the lock of the pads. */
#define ON_PAD(valid, call)                     \
    do {                                        \
        if (!(valid))                           \
            return ESP_ERR_INVALID_ARG;         \
        hal_gpio_lock();                        \
        call;                                   \
        hal_gpio_unlock();                      \
        return ESP_OK;                          \
    } while (0)

esp_err_t __wrap_gpio_config(const pads_config_t *c)
{
    if (!c || !c->pin_bit_mask || (c->pin_bit_mask & ~SOC_GPIO_VALID_GPIO_MASK) ||
        ((c->mode & GPIO_MODE_DEF_OUTPUT) && (c->pin_bit_mask & ~SOC_GPIO_VALID_OUTPUT_GPIO_MASK)))
        return ESP_ERR_INVALID_ARG;
    for (uint64_t left = c->pin_bit_mask; left; left &= left - 1u) {
        int g = __builtin_ctzll(left);
        (void)hal_gpio_config_pin(g, c->mode, c->pull_up_en, c->pull_down_en, c->intr_type);
    }
    return ESP_OK;
}

/* ESP-IDF's one-shot ADC driver, for the pads of the ESP32-P4. */
esp_err_t __wrap_gpio_config_as_analog(gpio_num_t g)
{
    return hal_gpio_analog(g) == 0 ? ESP_OK : ESP_ERR_INVALID_ARG;
}

esp_err_t __wrap_gpio_set_direction(gpio_num_t g, gpio_mode_t mode)
{
    ON_PAD(GPIO_IS_VALID_GPIO(g) && (!(mode & GPIO_MODE_DEF_OUTPUT) || GPIO_IS_VALID_OUTPUT_GPIO(g)),
           hal_gpio_mode(g, mode));
}

esp_err_t __wrap_gpio_reset_pin(gpio_num_t g)
{
    if (!GPIO_IS_VALID_GPIO(g))
        return ESP_ERR_INVALID_ARG;
    hal_gpio_park(g);
    return ESP_OK;
}

esp_err_t __wrap_gpio_input_enable(gpio_num_t g)
{
    ON_PAD(GPIO_IS_VALID_GPIO(g), gpio_ll_input_enable(GPIO_HW, g));
}

esp_err_t __wrap_gpio_output_disable(gpio_num_t g)
{
    ON_PAD(GPIO_IS_VALID_GPIO(g), hal_gpio_output_off(g));
}

esp_err_t __wrap_gpio_set_level(gpio_num_t g, uint32_t level)
{
    if (!GPIO_IS_VALID_OUTPUT_GPIO(g))
        return ESP_ERR_INVALID_ARG;
    gpio_ll_set_level(GPIO_HW, g, level);
    return ESP_OK;
}

int __wrap_gpio_get_level(gpio_num_t g)
{
    return gpio_ll_get_level(GPIO_HW, g);
}

esp_err_t __wrap_gpio_pullup_en(gpio_num_t g)    { ON_PAD(GPIO_IS_VALID_OUTPUT_GPIO(g), hal_gpio_pullup(g, true)); }
esp_err_t __wrap_gpio_pullup_dis(gpio_num_t g)   { ON_PAD(GPIO_IS_VALID_GPIO(g), hal_gpio_pullup(g, false)); }
esp_err_t __wrap_gpio_pulldown_en(gpio_num_t g)  { ON_PAD(GPIO_IS_VALID_OUTPUT_GPIO(g), hal_gpio_pulldown(g, true)); }
esp_err_t __wrap_gpio_pulldown_dis(gpio_num_t g) { ON_PAD(GPIO_IS_VALID_GPIO(g), hal_gpio_pulldown(g, false)); }

esp_err_t __wrap_gpio_set_intr_type(gpio_num_t g, gpio_int_type_t type)
{
    ON_PAD(GPIO_IS_VALID_GPIO(g) && type < GPIO_INTR_MAX, gpio_ll_set_intr_type(GPIO_HW, g, type));
}

esp_err_t __wrap_gpio_intr_enable(gpio_num_t g)  { ON_PAD(GPIO_IS_VALID_GPIO(g), hal_gpio_intr(g, true)); }
esp_err_t __wrap_gpio_intr_disable(gpio_num_t g) { ON_PAD(GPIO_IS_VALID_GPIO(g), hal_gpio_intr(g, false)); }

/* ----- a pad for a peripheral: the calls of ll_pad.h ----- */

esp_err_t __wrap_gpio_func_sel(gpio_num_t g, uint32_t func)
{
    ON_PAD(GPIO_IS_VALID_GPIO(g), ll_pad_func_sel(GPIO_HW, g, func));
}

esp_err_t __wrap_gpio_iomux_input(gpio_num_t g, int func, uint32_t signal)
{
    ON_PAD(GPIO_IS_VALID_GPIO(g), ll_pad_iomux_in(g, func, signal));
}

esp_err_t __wrap_gpio_iomux_output(gpio_num_t g, int func)
{
    ON_PAD(GPIO_IS_VALID_OUTPUT_GPIO(g), ll_pad_iomux_out(g, func));
}

esp_err_t __wrap_gpio_matrix_input(gpio_num_t g, uint32_t signal, bool inverted)
{
    const bool constant = g == GPIO_MATRIX_CONST_ZERO_INPUT || g == GPIO_MATRIX_CONST_ONE_INPUT;
    if (!constant && !GPIO_IS_VALID_GPIO(g))
        return ESP_ERR_INVALID_ARG;
    hal_gpio_lock();
    if (!constant)
        gpio_ll_input_enable(GPIO_HW, g);
    gpio_ll_set_input_signal_matrix_source(GPIO_HW, signal, g, inverted);
    hal_gpio_unlock();
    return ESP_OK;
}

esp_err_t __wrap_gpio_matrix_output(gpio_num_t g, uint32_t signal, bool inverted, bool enable_inverted)
{
    ON_PAD(GPIO_IS_VALID_OUTPUT_GPIO(g), ll_pad_matrix_out_inv(g, signal, inverted, enable_inverted));
}

/* ----- the sleep code ----- */

#if SOC_RTCIO_PIN_COUNT > 0

bool __wrap_rtc_gpio_is_valid_gpio(gpio_num_t g)
{
    return g < GPIO_PIN_COUNT && rtc_io_num_map[g] >= 0;
}

int __wrap_rtc_io_number_get(gpio_num_t g)
{
    return rtc_io_num_map[g];
}

static esp_err_t hold(gpio_num_t g, bool on)
{
    if (__wrap_rtc_gpio_is_valid_gpio(g)) {
        LL_RTC_ENTER();
        if (on) rtcio_ll_force_hold_enable(rtc_io_num_map[g]);
        else    rtcio_ll_force_hold_disable(rtc_io_num_map[g]);
        LL_RTC_EXIT();
        return ESP_OK;
    }
    if (!GPIO_IS_VALID_OUTPUT_GPIO(g) || !GPIO_HOLD_MASK[g])
        return ESP_ERR_NOT_SUPPORTED;
    ON_PAD(true, if (on) gpio_ll_hold_en(GPIO_HW, g); else gpio_ll_hold_dis(GPIO_HW, g));
}

esp_err_t __wrap_gpio_hold_en(gpio_num_t g)  { return hold(g, true); }
esp_err_t __wrap_gpio_hold_dis(gpio_num_t g) { return hold(g, false); }

#endif

esp_err_t __wrap_gpio_sleep_sel_en(gpio_num_t g)  { ON_PAD(GPIO_IS_VALID_GPIO(g), gpio_ll_sleep_sel_en(GPIO_HW, g)); }
esp_err_t __wrap_gpio_sleep_sel_dis(gpio_num_t g) { ON_PAD(GPIO_IS_VALID_GPIO(g), gpio_ll_sleep_sel_dis(GPIO_HW, g)); }

static void sleep_mode(int g, gpio_mode_t mode)
{
    if (mode & GPIO_MODE_DEF_INPUT)  gpio_ll_sleep_input_enable(GPIO_HW, g);
    else                             gpio_ll_sleep_input_disable(GPIO_HW, g);
    if (mode & GPIO_MODE_DEF_OUTPUT) gpio_ll_sleep_output_enable(GPIO_HW, g);
    else                             gpio_ll_sleep_output_disable(GPIO_HW, g);
}

esp_err_t __wrap_gpio_sleep_set_direction(gpio_num_t g, gpio_mode_t mode)
{
    ON_PAD(GPIO_IS_VALID_GPIO(g) && (!(mode & GPIO_MODE_DEF_OUTPUT) || GPIO_IS_VALID_OUTPUT_GPIO(g)), sleep_mode(g, mode));
}

static void sleep_pulls(int g, gpio_pull_mode_t pull)
{
    if (pull == GPIO_PULLDOWN_ONLY || pull == GPIO_PULLUP_PULLDOWN) gpio_ll_sleep_pulldown_en(GPIO_HW, g);
    else                                                           gpio_ll_sleep_pulldown_dis(GPIO_HW, g);
    if (pull == GPIO_PULLUP_ONLY || pull == GPIO_PULLUP_PULLDOWN)   gpio_ll_sleep_pullup_en(GPIO_HW, g);
    else                                                           gpio_ll_sleep_pullup_dis(GPIO_HW, g);
}

esp_err_t __wrap_gpio_sleep_set_pull_mode(gpio_num_t g, gpio_pull_mode_t pull)
{
    ON_PAD(GPIO_IS_VALID_GPIO(g) && pull <= GPIO_FLOATING, sleep_pulls(g, pull));
}

#if CONFIG_IDF_TARGET_ESP32P4
/* The SD host's; on the other chips the pads of the RTC domain keep theirs elsewhere. */
esp_err_t __wrap_gpio_set_drive_capability(gpio_num_t g, gpio_drive_cap_t strength)
{
    ON_PAD(GPIO_IS_VALID_OUTPUT_GPIO(g) && strength < GPIO_DRIVE_CAP_MAX,
           gpio_ll_set_drive_capability(GPIO_HW, g, strength));
}
#endif
