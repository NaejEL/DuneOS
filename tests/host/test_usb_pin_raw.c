/* Lot 4 replaced hal_usb_pin.c (this test's subject) by arch/xtensa_esp32s3/hal/ll_pad.h; nothing references it and it goes at the next clean-up. */
/* hal_usb_pin.c, the shipped file, compiled against a register model. The file includes no
 * gpio_ll.h and calls no function: an ESP-IDF pin function (gpio_ll_func_sel() writes a USB
 * controller's pad bit) would not compile here, and every register the routines write is checked
 * below, so a pad bit cannot be reached without the test noticing. */
#include "tassert.h"

#include <string.h>

#include "soc/gpio_struct.h"
#include "soc/io_mux_struct.h"
#include "duneos/hal_usb_pin.h"

io_mux_dev_t IO_MUX;
gpio_dev_t GPIO;

#define TX 26
#define RX 27

static uint32_t s_enable;

static void fresh(void)
{
    memset(&IO_MUX, 0, sizeof(IO_MUX));
    memset(&GPIO, 0, sizeof(GPIO));
    s_enable = 0;
}

/* output enable as the hardware sees it: W1TS sets, W1TC clears, in the order written */
static void settle(int gpio)
{
    if (GPIO.enable_w1ts.enable_w1ts & (1u << gpio)) s_enable |= 1u << gpio;
    if (GPIO.enable_w1tc.enable_w1tc & (1u << gpio)) s_enable &= ~(1u << gpio);
    GPIO.enable_w1ts.enable_w1ts = 0;
    GPIO.enable_w1tc.enable_w1tc = 0;
}

static int driven(int gpio)
{
    settle(gpio);
    return (s_enable >> gpio) & 1;
}

static void test_a_peripheral_output_is_routed_and_enabled(void)
{
    fresh();
    duneos_hal_usb_pin_raw_out_signal(TX, 99);
    CHECK_INT(IO_MUX.gpio[TX].mcu_sel, 1);
    CHECK_INT(GPIO.func_out_sel_cfg[TX].out_sel, 99);
    CHECK_INT(GPIO.func_out_sel_cfg[TX].oen_sel, 0);
    CHECK_INT(driven(TX), 1);
}

static void test_an_output_request_takes_the_pad_back_from_the_peripheral(void)
{
    fresh();
    duneos_hal_usb_pin_raw_out_signal(TX, 99);
    duneos_hal_usb_pin_raw_output(TX);
    CHECK_INT(GPIO.func_out_sel_cfg[TX].out_sel, 256);
    CHECK_INT(GPIO.func_out_sel_cfg[TX].oen_sel, 1);
    CHECK_INT(IO_MUX.gpio[TX].fun_ie, 0);
    CHECK_INT(driven(TX), 1);
}

static void test_an_input_request_stops_driving_the_pad(void)
{
    fresh();
    duneos_hal_usb_pin_raw_out_signal(TX, 99);
    duneos_hal_usb_pin_raw_input(TX, 1);
    CHECK_INT(GPIO.func_out_sel_cfg[TX].oen_sel, 1);
    CHECK_INT(driven(TX), 0);
    CHECK_INT(IO_MUX.gpio[TX].fun_ie, 1);
    CHECK_INT(IO_MUX.gpio[TX].fun_wpu, 1);
    CHECK_INT(IO_MUX.gpio[TX].fun_wpd, 0);
}

static void test_release_cuts_the_signal_and_the_drive(void)
{
    fresh();
    duneos_hal_usb_pin_raw_out_signal(TX, 99);
    duneos_hal_usb_pin_raw_release(TX, 2);
    CHECK_INT(GPIO.func_out_sel_cfg[TX].out_sel, 256);
    CHECK_INT(GPIO.func_out_sel_cfg[TX].oen_sel, 1);
    CHECK_INT(driven(TX), 0);
    CHECK_INT(IO_MUX.gpio[TX].fun_wpd, 1);
    CHECK_INT(IO_MUX.gpio[TX].fun_wpu, 0);
}

static void test_an_input_signal_is_routed_and_detached(void)
{
    fresh();
    duneos_hal_usb_pin_raw_in_signal(RX, 77);
    CHECK_INT(GPIO.func_in_sel_cfg[77].in_sel, RX);
    CHECK_INT(GPIO.func_in_sel_cfg[77].sig_in_sel, 1);
    CHECK_INT(IO_MUX.gpio[RX].fun_ie, 1);
    duneos_hal_usb_pin_raw_in_signal_detach(77);
    CHECK_INT(GPIO.func_in_sel_cfg[77].in_sel, 0x3F);
}

static void test_pulls(void)
{
    fresh();
    duneos_hal_usb_pin_raw_pull(RX, 1);
    CHECK_INT(IO_MUX.gpio[RX].fun_wpu, 1);
    CHECK_INT(IO_MUX.gpio[RX].fun_wpd, 0);
    duneos_hal_usb_pin_raw_pull(RX, 2);
    CHECK_INT(IO_MUX.gpio[RX].fun_wpu, 0);
    CHECK_INT(IO_MUX.gpio[RX].fun_wpd, 1);
    duneos_hal_usb_pin_raw_pull(RX, 0);
    CHECK_INT(IO_MUX.gpio[RX].fun_wpu | IO_MUX.gpio[RX].fun_wpd, 0);
}

static void test_no_other_pin_is_written(void)
{
    fresh();
    duneos_hal_usb_pin_raw_out_signal(TX, 99);
    duneos_hal_usb_pin_raw_output(TX);
    duneos_hal_usb_pin_raw_input(TX, 1);
    duneos_hal_usb_pin_raw_release(TX, 0);
    duneos_hal_usb_pin_raw_in_signal(RX, 77);
    for (int g = 0; g < 56; g++) {
        if (g == TX || g == RX) continue;
        io_mux_gpio_t zero = {0};
        fake_out_sel_t zo = {0};
        CHECK_INT(memcmp(&IO_MUX.gpio[g], &zero, sizeof(zero)), 0);
        CHECK_INT(memcmp(&GPIO.func_out_sel_cfg[g], &zo, sizeof(zo)), 0);
    }
    CHECK_INT((GPIO.enable_w1ts.enable_w1ts | GPIO.enable_w1tc.enable_w1tc) & ~(1u << TX), 0);
}

int main(void)
{
    test_a_peripheral_output_is_routed_and_enabled();
    test_an_output_request_takes_the_pad_back_from_the_peripheral();
    test_an_input_request_stops_driving_the_pad();
    test_release_cuts_the_signal_and_the_drive();
    test_an_input_signal_is_routed_and_detached();
    test_pulls();
    test_no_other_pin_is_written();
    return t_report("test_usb_pin_raw");
}
