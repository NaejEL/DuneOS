/*
 * The BOOT key pulls the flash's chip select to ground through a resistor. To look at it, the chip lets the line go
 * for a moment and reads what it becomes (datasheet 9.4, 9.8). Nothing can be fetched from flash then: the other core
 * waits in RAM, and this code is in RAM with its interrupts masked.
 */
#include "duneos/hal_boot_key.h"

#include "rp2350_hal.h"
#include "rp2350_park.h"

#include "hardware/regs/addressmap.h"
#include "hardware/regs/io_qspi.h"
#include "hardware/regs/sio.h"

#define SS_CTRL     RP2350_REG(IO_QSPI_BASE + IO_QSPI_GPIO_QSPI_SS_CTRL_OFFSET)
/* About 5 us at 150 MHz, 8 cycles a loop: the pad's weak pull-up has to raise the line, and the flash controller to end the burst it
 * keeps open for up to 192 cycles after a read. */
#define SETTLE_LOOPS 100u

RP2350_IN_RAM static bool look(void)
{
    uint32_t ctrl = SS_CTRL;
    SS_CTRL = (ctrl & ~IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_BITS)
              | IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_VALUE_DISABLE << IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_LSB;
    for (volatile uint32_t i = 0; i < SETTLE_LOOPS; i++) {
    }
    bool down = !(RP2350_REG(SIO_BASE + SIO_GPIO_HI_IN_OFFSET) & SIO_GPIO_HI_IN_QSPI_CSN_BITS);
    SS_CTRL = ctrl;
    return down;
}

bool duneos_hal_boot_key_down(void)
{
    dsched_irq_t irq = rp2350_park_other_core();
    bool down = look();
    rp2350_release_other_core(irq);
    return down;
}
