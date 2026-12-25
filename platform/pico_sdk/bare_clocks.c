#include "bare_internal.h"

#include "hardware/clocks.h"
#include "hardware/pll.h"
#include "hardware/ticks.h"
#include "hardware/xosc.h"

/* The sequence of the pico-sdk's runtime_init_clocks, without its runtime: crystal on, system
 * and reference clocks parked on the reference, both PLLs up, then 150 MHz for the system and
 * the peripherals and 48 MHz for USB (§8.6.3), and every tick generator at 1 us (§8.5). */
void bare_clocks_init(void)
{
    clocks_hw->resus.ctrl = 0;
    xosc_init();

    hw_clear_bits(&clocks_hw->clk[clk_sys].ctrl, CLOCKS_CLK_SYS_CTRL_SRC_BITS);
    while (clocks_hw->clk[clk_sys].selected != 0x1) {
    }
    hw_clear_bits(&clocks_hw->clk[clk_ref].ctrl, CLOCKS_CLK_REF_CTRL_SRC_BITS);
    while (clocks_hw->clk[clk_ref].selected != 0x1) {
    }

    pll_init(pll_sys, PLL_SYS_REFDIV, PLL_SYS_VCO_FREQ_HZ, PLL_SYS_POSTDIV1, PLL_SYS_POSTDIV2);
    pll_init(pll_usb, PLL_USB_REFDIV, PLL_USB_VCO_FREQ_HZ, PLL_USB_POSTDIV1, PLL_USB_POSTDIV2);

    clock_configure_undivided(clk_ref, CLOCKS_CLK_REF_CTRL_SRC_VALUE_XOSC_CLKSRC, 0, XOSC_HZ);
    clock_configure_undivided(clk_sys, CLOCKS_CLK_SYS_CTRL_SRC_VALUE_CLKSRC_CLK_SYS_AUX,
                              CLOCKS_CLK_SYS_CTRL_AUXSRC_VALUE_CLKSRC_PLL_SYS, SYS_CLK_HZ);
    clock_configure_undivided(clk_usb, 0, CLOCKS_CLK_USB_CTRL_AUXSRC_VALUE_CLKSRC_PLL_USB,
                              USB_CLK_HZ);
    clock_configure_undivided(clk_peri, 0, CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLK_SYS, SYS_CLK_HZ);

    uint32_t cycles = clock_get_hz(clk_ref) / MHZ;
    for (int i = 0; i < (int)TICK_COUNT; i++)
        tick_start((tick_gen_num_t)i, cycles);
}

uint32_t bare_clock_measure_khz(bare_clock_t which)
{
    return frequency_count_khz(which == BARE_CLOCK_SYS ? CLOCKS_FC0_SRC_VALUE_CLK_SYS
                                                       : CLOCKS_FC0_SRC_VALUE_XOSC_CLKSRC);
}

uint32_t bare_clock_sys_hz(void)
{
    return clock_get_hz(clk_sys);
}

uint32_t bare_clock_peri_hz(void)
{
    return clock_get_hz(clk_peri);
}
