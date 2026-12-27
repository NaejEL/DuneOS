/*
 * Comparison backend: the calls of ll_intr.h and ll_gates.h on ESP-IDF's owners of the interrupt lines and
 * of the clock gates, chosen at configure time with DUNEOS_HAL_CHIP_BACKEND=idf (arch.cmake) and never in
 * a shipped image.
 */
#include "ll_gates.h"
#include "ll_intr.h"

#include "esp_private/io_mux.h"
#include "esp_private/periph_ctrl.h"
#include "soc/soc_caps.h"

/* Seen by hal_chip_probe.c: which backend this image was linked with. */
const char duneos_hal_chip_idf_marker = 1;

esp_err_t ll_intr_alloc(int source, int flags, intr_handler_t handler, void *arg, intr_handle_t *handle)
{
    return esp_intr_alloc(source, flags, handler, arg, handle);
}

esp_err_t ll_intr_free(intr_handle_t handle)
{
    return esp_intr_free(handle);
}

void ll_gates_enter(void)
{
    periph_rcc_enter();
}

void ll_gates_exit(void)
{
    periph_rcc_exit();
}

bool ll_lp_io_in_use(int gpio)
{
    return io_mux_is_lp_io_in_use((gpio_num_t)gpio);
}

#if SOC_LP_IO_CLOCK_IS_INDEPENDENT
void ll_lp_io_clock(int gpio, bool on)
{
    io_mux_enable_lp_io_clock((gpio_num_t)gpio, on);
}

void ll_lp_io_clock_force_off(int gpio)
{
    io_mux_force_disable_lp_io_clock((gpio_num_t)gpio);
}
#endif

#if CONFIG_ESP_WIFI_ENABLED && SOC_WIFI_SUPPORTED
void ll_wifi_clock_on(void)
{
    wifi_module_enable();
}

void ll_wifi_clock_off(void)
{
    wifi_module_disable();
}

void ll_wifi_reset(void)
{
    periph_module_reset(PERIPH_WIFI_MODULE);
}
#endif
