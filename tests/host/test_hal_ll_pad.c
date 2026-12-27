/*
 * HAL-LL-01 (pads of the shared USB connector): arch/xtensa_esp32s3/hal/ll_pad.h as shipped, over the
 * stub of the pad LL calls (stubs_uart_ll/hal/gpio_ll.h) that counts a USB controller's bit write on
 * GPIO24 to 27 the way the ESP32-P4's gpio_ll_func_sel() and gpio_ll_pullup_dis() do from the pin
 * number alone. While the PHYs are swapped (the Guition) none of the pad calls may write one; the
 * same calls on the default wiring, and on every other pad, are ESP-IDF's, in ESP-IDF's order.
 * The I2C pad sequences (connect, release, bus clear) are the calls checked here: hal_i2c.c has no
 * pad call but these (test_hal_ll_confinement.py).
 *
 * tools/dbt/tests/test_hal_ll_pad_mutations.py compiles mutated copies of ll_pad.h and requires
 * this test to fail on each.
 */
#include <stdio.h>
#include <string.h>

#include "tassert.h"

#include "ll_pad.h"

unsigned g_gpio_output_disable, g_gpio_func_sel, g_usb_bit_writes, g_iomux_out, g_iomux_in;
io_mux_dev_t g_io_mux;
static int g_phys_swapped;

bool duneos_hal_usb_pin_shared(int g) { return g_phys_swapped && g >= 24 && g <= 27; }
esp_err_t gpio_iomux_output(gpio_num_t g, int f) { (void)f; g_iomux_out++; usb_bit_model((uint32_t)g); op('o'); return 0; }
esp_err_t gpio_iomux_input(gpio_num_t g, int f, uint32_t s) { (void)f; (void)s; g_iomux_in++; usb_bit_model((uint32_t)g); op('i'); return 0; }
esp_err_t gpio_matrix_output(gpio_num_t g, uint32_t s, bool a, bool b) { (void)s; (void)a; (void)b; usb_bit_model((uint32_t)g); op('M'); return 0; }
esp_err_t gpio_matrix_input(gpio_num_t g, uint32_t s, bool a) { (void)g; (void)s; (void)a; return 0; }

static void fresh(int swapped)
{
    g_phys_swapped = swapped;
    g_usb_bit_writes = g_gpio_func_sel = g_iomux_out = g_iomux_in = 0;
    g_nops = 0;
    memset(g_ops, 0, sizeof g_ops);
    memset(&g_io_mux, 0, sizeof g_io_mux);
}

static void all_calls(int pad)
{
    gpio_dev_t *hw = GPIO_LL_GET_HW(0);
    ll_pad_func_sel(hw, pad, PIN_FUNC_GPIO);
    ll_pad_pullup_dis(hw, pad);
    ll_pad_matrix_out(pad, 14);
    ll_pad_iomux_out(pad, 1);
    ll_pad_iomux_in(pad, 1, 15);
}

static void test_the_connector_pads_never_reach_a_usb_bit_while_swapped(void)
{
    for (int pad = 24; pad <= 27; pad++) {
        fresh(1);
        all_calls(pad);
        CHECK_INT((int)g_usb_bit_writes, 0);
        CHECK_INT((int)g_gpio_func_sel, 0);
        CHECK_INT((int)g_iomux_out + (int)g_iomux_in, 0);
        CHECK_INT((int)g_io_mux.gpio[pad].mcu_sel, 1);
        CHECK_INT((int)g_io_mux.gpio[pad].fun_wpu, 0);
    }
}

static void test_the_same_calls_on_the_default_wiring_are_the_drivers(void)
{
    for (int pad = 24; pad <= 27; pad++) {
        fresh(0);
        all_calls(pad);
        CHECK(g_usb_bit_writes >= 5);
        CHECK_INT((int)g_gpio_func_sel, 1);
        CHECK_INT((int)g_iomux_out, 1);
        CHECK_INT((int)g_iomux_in, 1);
        CHECK_INT((int)g_io_mux.gpio[pad].mcu_sel, 0);
    }
}

static void test_a_pad_of_no_connector_is_the_driver_swapped_or_not(void)
{
    static const int pads[] = { 5, 23, 28, 43 };
    for (unsigned k = 0; k < sizeof pads / sizeof pads[0]; k++) {
        for (int swapped = 0; swapped <= 1; swapped++) {
            fresh(swapped);
            all_calls(pads[k]);
            CHECK_INT((int)g_gpio_func_sel, 1);
            CHECK_INT((int)g_iomux_out, 1);
            CHECK_INT((int)g_iomux_in, 1);
            CHECK_INT((int)g_io_mux.gpio[pads[k]].mcu_sel, 0);
            CHECK_STR(g_ops, "FPMoi");
        }
    }
}

/* ESP-IDF's gpio_hal_matrix_out(): the function, the signal, the output enable last. The shared
 * path keeps that order, so a pad is never enabled before its signal is on it. */
static void test_the_matrix_output_keeps_its_order_on_both_paths(void)
{
    fresh(0);
    ll_pad_matrix_out(5, 14);
    CHECK_STR(g_ops, "M");
    fresh(1);
    ll_pad_matrix_out(26, 14);
    CHECK_STR(g_ops, "SE");
}

/* The IO MUX function lands in the field, and an input is made readable before the pad is handed to
 * the peripheral, as gpio_hal_iomux_in() does. */
static void test_the_iomux_calls_set_the_function_and_the_input_on_the_shared_path(void)
{
    fresh(1);
    ll_pad_iomux_out(26, 3);
    CHECK_INT((int)g_io_mux.gpio[26].mcu_sel, 3);
    CHECK_INT((int)g_usb_bit_writes, 0);
    fresh(1);
    ll_pad_iomux_in(27, 4, 15);
    CHECK_INT((int)g_io_mux.gpio[27].mcu_sel, 4);
    CHECK_STR(g_ops, "GI");
    CHECK_INT((int)g_usb_bit_writes, 0);
    fresh(0);
    ll_pad_iomux_in(27, 4, 15);
    CHECK_STR(g_ops, "i");
}

/* The I2C pad calls: pad_connect (the matrix output of each line), pad_release (the plain GPIO
 * signal), the bus clear (the same signal again), on the Guition's connector pads as on any other. */
static void test_the_i2c_pad_sequences_write_no_usb_bit(void)
{
    static const int lines[] = { 26, 27 };
    for (int swapped = 0; swapped <= 1; swapped++) {
        fresh(swapped);
        for (unsigned i = 0; i < 2; i++) {
            ll_pad_matrix_out(lines[i], 30 + (int)i);
            ll_pad_matrix_out(lines[i], 256);
            ll_pad_matrix_out(lines[i], 256);
        }
        if (swapped) CHECK_INT((int)g_usb_bit_writes, 0);
        else         CHECK(g_usb_bit_writes > 0);
    }
}

/* The matrix's input side is no pad register: the same one call, whoever owns the connector. */
static void test_the_matrix_input_touches_no_pad(void)
{
    for (int swapped = 0; swapped <= 1; swapped++) {
        fresh(swapped);
        ll_pad_matrix_in(26, 14);
        CHECK_STR(g_ops, "N");
        CHECK_INT((int)g_usb_bit_writes, 0);
    }
}

int main(void)
{
    test_the_connector_pads_never_reach_a_usb_bit_while_swapped();
    test_the_same_calls_on_the_default_wiring_are_the_drivers();
    test_a_pad_of_no_connector_is_the_driver_swapped_or_not();
    test_the_matrix_output_keeps_its_order_on_both_paths();
    test_the_iomux_calls_set_the_function_and_the_input_on_the_shared_path();
    test_the_i2c_pad_sequences_write_no_usb_bit();
    test_the_matrix_input_touches_no_pad();
    return t_report("test_hal_ll_pad");
}
