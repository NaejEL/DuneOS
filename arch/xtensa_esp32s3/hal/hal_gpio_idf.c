/*
 * GPIO HAL backend on ESP-IDF's GPIO driver, kept for the comparison build of HAL-LL-01 stage LL-7
 * only (chosen at configure time by the environment, arch.cmake). A shipped image never carries it;
 * the stage that follows deletes it.
 */
#include "duneos/hal_gpio.h"
#include "hal_gpio_priv.h"
#include "duneos/klog.h"

#include "driver/gpio.h"
#include "esp_private/gpio.h"
#include "esp_err.h"
#include "esp_sleep.h"
#include "esp_private/esp_gpio_reserve.h"
#include "esp_rom_gpio.h"
#include "soc/gpio_sig_map.h"

#include <errno.h>
#include <stdbool.h>

static const char *TAG = "duneos/hal_gpio";

static bool s_isr_service_installed = false;

int duneos_hal_gpio_count(void)
{
    return GPIO_NUM_MAX;
}

int duneos_hal_gpio_set_dir(int gpio_num, duneos_gpio_dir_t dir)
{
    gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << gpio_num),
        .mode         = (dir == DUNEOS_GPIO_DIR_OUTPUT)
                            ? GPIO_MODE_OUTPUT : GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    if (gpio_config(&cfg) != ESP_OK) { errno = EINVAL; return -1; }
    return 0;
}

int duneos_hal_gpio_set_pull(int gpio_num, duneos_gpio_pull_t pull)
{
    gpio_pull_mode_t mode;
    switch (pull) {
    case DUNEOS_GPIO_PULL_NONE:   mode = GPIO_FLOATING;        break;
    case DUNEOS_GPIO_PULL_UP:     mode = GPIO_PULLUP_ONLY;     break;
    case DUNEOS_GPIO_PULL_DOWN:   mode = GPIO_PULLDOWN_ONLY;   break;
    case DUNEOS_GPIO_PULL_UPDOWN: mode = GPIO_PULLUP_PULLDOWN; break;
    default: errno = EINVAL; return -1;
    }
    if (gpio_set_pull_mode((gpio_num_t)gpio_num, mode) != ESP_OK) {
        errno = EINVAL; return -1;
    }
    return 0;
}

int duneos_hal_gpio_release(int gpio_num, duneos_gpio_pull_t pull)
{
    if (pull != DUNEOS_GPIO_PULL_NONE && pull != DUNEOS_GPIO_PULL_UP &&
        pull != DUNEOS_GPIO_PULL_DOWN) {
        errno = EINVAL; return -1;
    }
    const gpio_num_t pin = (gpio_num_t)gpio_num;
    /* gpio_reset_pin() selects the GPIO function but leaves a peripheral's output
     * signal wired through the matrix, so a UART TX would keep driving the pad. */
    if (gpio_reset_pin(pin) != ESP_OK) { errno = EINVAL; return -1; }
    esp_rom_gpio_connect_out_signal(pin, SIG_GPIO_OUT_IDX, false, false);
    gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << gpio_num),
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = pull == DUNEOS_GPIO_PULL_UP   ? GPIO_PULLUP_ENABLE   : GPIO_PULLUP_DISABLE,
        .pull_down_en = pull == DUNEOS_GPIO_PULL_DOWN ? GPIO_PULLDOWN_ENABLE : GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    if (gpio_config(&cfg) != ESP_OK) { errno = EINVAL; return -1; }
    return 0;
}

int duneos_hal_gpio_revoke(int gpio_num)
{
    if (!GPIO_IS_VALID_GPIO(gpio_num)) { errno = EINVAL; return -1; }
    (void)esp_gpio_revoke(1ULL << gpio_num);
    return 0;
}

int duneos_hal_gpio_get_level(int gpio_num)
{
    return gpio_get_level((gpio_num_t)gpio_num);
}

int duneos_hal_gpio_set_level(int gpio_num, int value)
{
    if (gpio_set_level((gpio_num_t)gpio_num, (uint32_t)value) != ESP_OK) {
        errno = EINVAL; return -1;
    }
    return 0;
}

/* Lazily install the ISR service on first use. */
static int isr_service_ensure(void)
{
    if (s_isr_service_installed)
        return 0;
    esp_err_t err = gpio_install_isr_service(0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        klog_e(TAG, "gpio_install_isr_service: %s", esp_err_to_name(err));
        errno = EIO; return -1;
    }
    s_isr_service_installed = true;
    return 0;
}

int duneos_hal_gpio_set_intr(int gpio_num, duneos_gpio_intr_type_t intr_type,
                              duneos_gpio_isr_t isr, void *arg)
{
    if (isr_service_ensure() != 0)
        return -1;

    if (intr_type == DUNEOS_GPIO_INTR_DISABLE) {
        gpio_isr_handler_remove((gpio_num_t)gpio_num);
        gpio_set_intr_type((gpio_num_t)gpio_num, GPIO_INTR_DISABLE);
        return 0;
    }

    gpio_int_type_t idf_intr;
    switch (intr_type) {
    case DUNEOS_GPIO_INTR_POSEDGE:    idf_intr = GPIO_INTR_POSEDGE;    break;
    case DUNEOS_GPIO_INTR_NEGEDGE:    idf_intr = GPIO_INTR_NEGEDGE;    break;
    case DUNEOS_GPIO_INTR_ANYEDGE:    idf_intr = GPIO_INTR_ANYEDGE;    break;
    case DUNEOS_GPIO_INTR_LOW_LEVEL:  idf_intr = GPIO_INTR_LOW_LEVEL;  break;
    case DUNEOS_GPIO_INTR_HIGH_LEVEL: idf_intr = GPIO_INTR_HIGH_LEVEL; break;
    default: errno = EINVAL; return -1;
    }

    gpio_config_t gcfg = {
        .pin_bit_mask = (1ULL << gpio_num),
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = idf_intr,
    };
    if (gpio_config(&gcfg) != ESP_OK) { errno = EINVAL; return -1; }

    if (gpio_isr_handler_add((gpio_num_t)gpio_num, isr, arg) != ESP_OK) {
        errno = EIO; return -1;
    }
    return 0;
}

int duneos_hal_gpio_wake_arm(int gpio_num, int active_level,
                             duneos_gpio_isr_t isr, void *arg)
{
    if (isr_service_ensure() != 0)
        return -1;

    gpio_num_t pin = (gpio_num_t)gpio_num;
    gpio_int_type_t level = active_level ? GPIO_INTR_HIGH_LEVEL : GPIO_INTR_LOW_LEVEL;

    gpio_intr_disable(pin);
    if (gpio_wakeup_enable(pin, level) != ESP_OK) { errno = EINVAL; return -1; }
    if (gpio_isr_handler_add(pin, isr, arg) != ESP_OK) { errno = EIO; return -1; }
    if (esp_sleep_enable_gpio_wakeup() != ESP_OK) { errno = EIO; return -1; }
    return 0;
}

void duneos_hal_gpio_wake_mask(int gpio_num)
{
    gpio_intr_disable((gpio_num_t)gpio_num);
}

int duneos_hal_gpio_wake_disarm(int gpio_num)
{
    gpio_num_t pin = (gpio_num_t)gpio_num;

    gpio_intr_disable(pin);
    gpio_isr_handler_remove(pin);
    if (gpio_wakeup_disable(pin) != ESP_OK) { errno = EINVAL; return -1; }
    return 0;
}

int hal_gpio_wakeup_enable(int gpio_num, int active_level)
{
    if (gpio_wakeup_enable((gpio_num_t)gpio_num,
                           active_level ? GPIO_INTR_HIGH_LEVEL : GPIO_INTR_LOW_LEVEL) != ESP_OK) {
        errno = EINVAL; return -1;
    }
    return 0;
}

void hal_gpio_wakeup_disable(int gpio_num)
{
    gpio_wakeup_disable((gpio_num_t)gpio_num);
}

const char duneos_hal_gpio_idf_marker = 1;

int hal_gpio_analog(int gpio_num)
{
    return gpio_config_as_analog((gpio_num_t)gpio_num) == ESP_OK ? 0 : -EINVAL;
}
