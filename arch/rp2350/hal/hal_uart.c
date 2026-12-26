#include "rp2350_hal.h"

#include "hardware/regs/addressmap.h"
#include "hardware/regs/io_bank0.h"
#include "hardware/regs/pads_bank0.h"
#include "hardware/regs/resets.h"
#include "hardware/regs/uart.h"

#define FUNCSEL_UART 2u

static void pin_to_uart(unsigned pin, int input)
{
    uintptr_t pad = PADS_BANK0_BASE + PADS_BANK0_GPIO0_OFFSET + 4u * pin;
    uint32_t v = RP2350_REG(pad) & ~(PADS_BANK0_GPIO0_ISO_BITS | PADS_BANK0_GPIO0_OD_BITS);
    RP2350_REG(pad) = input ? (v | PADS_BANK0_GPIO0_IE_BITS) : v;
    RP2350_REG(IO_BANK0_BASE + IO_BANK0_GPIO0_CTRL_OFFSET + 8u * pin) = FUNCSEL_UART;
}

void rp2350_uart0_init(uint32_t clk_peri_hz, uint32_t baud, unsigned tx_pin, unsigned rx_pin)
{
    rp2350_unreset(RESETS_RESET_IO_BANK0_BITS | RESETS_RESET_PADS_BANK0_BITS
                   | RESETS_RESET_UART0_BITS);
    RP2350_REG(UART0_BASE + UART_UARTCR_OFFSET) = 0;
    uint32_t div = (8u * clk_peri_hz) / baud;
    uint32_t ibrd = div >> 7;
    uint32_t fbrd = ((div & 0x7fu) + 1u) / 2u;
    RP2350_REG(UART0_BASE + UART_UARTIBRD_OFFSET) = ibrd;
    RP2350_REG(UART0_BASE + UART_UARTFBRD_OFFSET) = fbrd;
    RP2350_REG(UART0_BASE + UART_UARTLCR_H_OFFSET) =
        (3u << UART_UARTLCR_H_WLEN_LSB) | UART_UARTLCR_H_FEN_BITS;
    RP2350_REG(UART0_BASE + UART_UARTCR_OFFSET) =
        UART_UARTCR_UARTEN_BITS | UART_UARTCR_TXE_BITS | UART_UARTCR_RXE_BITS;
    pin_to_uart(tx_pin, 0);
    pin_to_uart(rx_pin, 1);
}

int rp2350_uart0_try_put(uint8_t c)
{
    if (RP2350_REG(UART0_BASE + UART_UARTFR_OFFSET) & UART_UARTFR_TXFF_BITS)
        return 0;
    RP2350_REG(UART0_BASE + UART_UARTDR_OFFSET) = c;
    return 1;
}

int rp2350_uart0_try_get(void)
{
    if (RP2350_REG(UART0_BASE + UART_UARTFR_OFFSET) & UART_UARTFR_RXFE_BITS)
        return -1;
    return (int)(RP2350_REG(UART0_BASE + UART_UARTDR_OFFSET) & 0xffu);
}
