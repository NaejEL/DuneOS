#include "rp2350_hal.h"

#include "hardware/regs/addressmap.h"
#include "hardware/regs/io_bank0.h"
#include "hardware/regs/pads_bank0.h"
#include "hardware/regs/resets.h"
#include "hardware/regs/sio.h"

#define FUNCSEL_SIO 5u

void rp2350_unreset(uint32_t mask)
{
    RP2350_REG(RESETS_BASE + RESETS_RESET_OFFSET + 0x3000u) = mask;
    while ((RP2350_REG(RESETS_BASE + RESETS_RESET_DONE_OFFSET) & mask) != mask) {
    }
}

static int usable(unsigned pin)
{
    return pin < RP2350_GPIO_COUNT && !((1u << pin) & RP2350_GPIO_NEVER_DRIVEN_MASK);
}

int rp2350_gpio_function(unsigned pin, unsigned funcsel)
{
    if (!usable(pin))
        return -1;
    rp2350_unreset(RESETS_RESET_IO_BANK0_BITS | RESETS_RESET_PADS_BANK0_BITS);
    uintptr_t pad = PADS_BANK0_BASE + PADS_BANK0_GPIO0_OFFSET + 4u * pin;
    RP2350_REG(pad) = (RP2350_REG(pad) & ~(PADS_BANK0_GPIO0_ISO_BITS | PADS_BANK0_GPIO0_OD_BITS))
                      | PADS_BANK0_GPIO0_IE_BITS;
    RP2350_REG(IO_BANK0_BASE + IO_BANK0_GPIO0_CTRL_OFFSET + 8u * pin) = funcsel;
    return 0;
}

int rp2350_gpio_init_output(unsigned pin, int level)
{
    if (!usable(pin))
        return -1;
    rp2350_gpio_function(pin, FUNCSEL_SIO);
    rp2350_gpio_put(pin, level);
    RP2350_REG(SIO_BASE + SIO_GPIO_OE_SET_OFFSET) = 1u << pin;
    return 0;
}

int rp2350_gpio_put(unsigned pin, int level)
{
    if (!usable(pin))
        return -1;
    RP2350_REG(SIO_BASE + (level ? SIO_GPIO_OUT_SET_OFFSET : SIO_GPIO_OUT_CLR_OFFSET)) = 1u << pin;
    return 0;
}

uint32_t rp2350_gpio_ctrl(unsigned pin)
{
    return RP2350_REG(IO_BANK0_BASE + IO_BANK0_GPIO0_CTRL_OFFSET + 8u * pin);
}

uint32_t rp2350_gpio_status(unsigned pin)
{
    return RP2350_REG(IO_BANK0_BASE + IO_BANK0_GPIO0_STATUS_OFFSET + 8u * pin);
}
