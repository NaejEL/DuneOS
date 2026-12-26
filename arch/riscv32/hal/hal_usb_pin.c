/* Lot 4 replaced this file by arch/xtensa_esp32s3/hal/ll_pad.h; nothing references it and it goes at the next clean-up. */
/*
 * The connector's pads (GPIO24-27) configured by plain register writes: the IO MUX, the GPIO matrix
 * and the output enable. ESP-IDF's pin functions are not used here on purpose: gpio_ll_func_sel()
 * and gpio_ll_pullup_dis() write a USB controller's pad bit from the pin number, which stops the
 * enumeration of the OTG controller that owns the pads (usb_boot_mode.h, capability 5). Nothing in
 * this file may include hal/gpio_ll.h or call a gpio_*() / uart_*() function;
 * tests/host/test_usb_pin_raw.c compiles it against a register model that records every write.
 */
#include "board_config.h"

#ifdef DUNEOS_USB_OTG_PHY

#include "duneos/hal_usb_pin.h"

#include "soc/gpio_pins.h"
#include "soc/gpio_sig_map.h"
#include "soc/gpio_struct.h"
#include "soc/io_mux_reg.h"
#include "soc/io_mux_struct.h"

static void pin_as_gpio(int gpio)
{
    IO_MUX.gpio[gpio].mcu_sel = PIN_FUNC_GPIO;
}

static void out_enable(int gpio, bool on)
{
    if (on)
        GPIO.enable_w1ts.enable_w1ts = 1u << gpio;
    else
        GPIO.enable_w1tc.enable_w1tc = 1u << gpio;
}

void duneos_hal_usb_pin_raw_pull(int gpio, int pull)
{
    IO_MUX.gpio[gpio].fun_wpu = pull == 1;
    IO_MUX.gpio[gpio].fun_wpd = pull == 2;
}

void duneos_hal_usb_pin_raw_input(int gpio, int pull)
{
    pin_as_gpio(gpio);
    duneos_hal_usb_pin_raw_pull(gpio, pull);
    GPIO.func_out_sel_cfg[gpio].oen_sel = 1;
    out_enable(gpio, false);
    IO_MUX.gpio[gpio].fun_ie = 1;
}

void duneos_hal_usb_pin_raw_output(int gpio)
{
    pin_as_gpio(gpio);
    duneos_hal_usb_pin_raw_pull(gpio, 0);
    GPIO.func_out_sel_cfg[gpio].out_sel = SIG_GPIO_OUT_IDX;
    GPIO.func_out_sel_cfg[gpio].out_inv_sel = 0;
    GPIO.func_out_sel_cfg[gpio].oen_sel = 1;
    IO_MUX.gpio[gpio].fun_ie = 0;
    out_enable(gpio, true);
}

void duneos_hal_usb_pin_raw_release(int gpio, int pull)
{
    GPIO.func_out_sel_cfg[gpio].out_sel = SIG_GPIO_OUT_IDX;
    GPIO.func_out_sel_cfg[gpio].out_inv_sel = 0;
    duneos_hal_usb_pin_raw_input(gpio, pull);
}

void duneos_hal_usb_pin_raw_out_signal(int gpio, uint32_t signal)
{
    pin_as_gpio(gpio);
    GPIO.func_out_sel_cfg[gpio].out_sel = signal;
    GPIO.func_out_sel_cfg[gpio].out_inv_sel = 0;
    GPIO.func_out_sel_cfg[gpio].oen_sel = 0;
    out_enable(gpio, true);
}

void duneos_hal_usb_pin_raw_in_signal(int gpio, uint32_t signal)
{
    pin_as_gpio(gpio);
    IO_MUX.gpio[gpio].fun_ie = 1;
    GPIO.func_in_sel_cfg[signal].in_sel = gpio;
    GPIO.func_in_sel_cfg[signal].in_inv_sel = 0;
    GPIO.func_in_sel_cfg[signal].sig_in_sel = 1;
}

void duneos_hal_usb_pin_raw_in_signal_detach(uint32_t signal)
{
    GPIO.func_in_sel_cfg[signal].in_sel = GPIO_MATRIX_CONST_ONE_INPUT;
    GPIO.func_in_sel_cfg[signal].in_inv_sel = 0;
    GPIO.func_in_sel_cfg[signal].sig_in_sel = 1;
}

#endif /* DUNEOS_USB_OTG_PHY */
