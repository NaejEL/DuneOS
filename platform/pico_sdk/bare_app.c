#include "arm_cpu.h"
#include "bare.h"
#include "board_config.h"
#include "bare_internal.h"
#include "rp2350_hal.h"

#define BLINK_HALF_PERIOD_US 500000u

/* A bare_main that proves the image: clocks measured against the crystal, the audio pins read
 * and left alone, the backlight blinking once per second, and the commands served. */
__attribute__((weak)) void bare_main(void)
{
    uint32_t sys_khz = bare_clock_measure_khz(BARE_CLOCK_SYS);
    uint32_t xosc_khz = bare_clock_measure_khz(BARE_CLOCK_XOSC);
    bare_printf("clocks: sys %u kHz, crystal %u kHz (measured against the crystal)\r\n", sys_khz,
                xosc_khz);
    for (unsigned pin = 2; pin <= 4; pin++)
        bare_printf("gpio%u (audio, never driven): ctrl %08x status %08x\r\n", pin,
                    rp2350_gpio_ctrl(pin), rp2350_gpio_status(pin));
    int level = 1;
    rp2350_gpio_init_output(DUNEOS_DISPLAY_BL_PIN, level);
    bare_print("ready: type help\r\n");

    uint64_t next = rp2350_time_us() + BLINK_HALF_PERIOD_US;
    for (;;) {
        bare_core_beat(0);
        bare_usb_poll();
        if (rp2350_time_us() >= next) {
            next += BLINK_HALF_PERIOD_US;
            level = !level;
            rp2350_gpio_put(DUNEOS_DISPLAY_BL_PIN, level);
        }
    }
}
