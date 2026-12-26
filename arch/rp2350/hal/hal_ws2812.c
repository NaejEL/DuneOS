#include "rp2350_hal.h"

#include "hardware/regs/addressmap.h"
#include "hardware/regs/pio.h"
#include "hardware/regs/resets.h"

#define FUNCSEL_PIO0 6u

/* The pico-sdk's ws2812.pio, assembled: one bit takes T1 + T2 + T3 = 2 + 5 + 3 = 10 PIO cycles, and the
 * state machine runs at 8 MHz so a bit lasts 1.25 us. */
static const uint16_t program[4] = { 0x6221u, 0x1123u, 0x1400u, 0xa442u };
static const uint32_t CYCLES_PER_BIT = 10u;
static const uint32_t BIT_RATE_HZ = 800000u;
static const unsigned PUT_TRIES = 100000u;
/* The data line has a pull-up (10 k on the 1.47 board), so until the state machine drives it low a pixel sees it high:
 * holding it low for longer than the reset time before the first word keeps that word from starting mid-bit. */
static const uint32_t LINE_LOW_US = 300u;

static uint32_t reg(uintptr_t off)
{
    return RP2350_REG(PIO0_BASE + off);
}

static void reg_set(uintptr_t off, uint32_t v)
{
    RP2350_REG(PIO0_BASE + off) = v;
}

uint32_t rp2350_ws2812_word(uint8_t r, uint8_t g, uint8_t b, unsigned order)
{
    static const unsigned pick[6][3] = { { 1, 0, 2 }, { 0, 1, 2 }, { 2, 0, 1 }, { 0, 2, 1 }, { 1, 2, 0 }, { 2, 1, 0 } };
    uint8_t c[3] = { r, g, b };
    if (order > 5u)
        order = 0u;
    return ((uint32_t)c[pick[order][0]] << 24) | ((uint32_t)c[pick[order][1]] << 16)
           | ((uint32_t)c[pick[order][2]] << 8);
}

int rp2350_ws2812_init(unsigned pin, uint32_t sys_hz)
{
    if (rp2350_gpio_function(pin, FUNCSEL_PIO0) != 0 || sys_hz < BIT_RATE_HZ * CYCLES_PER_BIT)
        return -1;
    rp2350_unreset(RESETS_RESET_PIO0_BITS);
    reg_set(PIO_CTRL_OFFSET, reg(PIO_CTRL_OFFSET) & ~1u);
    for (unsigned i = 0; i < 4u; i++)
        reg_set(PIO_INSTR_MEM0_OFFSET + 4u * i, program[i]);

    uint32_t div_x256 = (uint32_t)(((uint64_t)sys_hz << 8) / (BIT_RATE_HZ * CYCLES_PER_BIT));
    reg_set(PIO_SM0_CLKDIV_OFFSET, div_x256 << 8);
    reg_set(PIO_SM0_EXECCTRL_OFFSET, 3u << PIO_SM0_EXECCTRL_WRAP_TOP_LSB);
    reg_set(PIO_SM0_SHIFTCTRL_OFFSET, PIO_SM0_SHIFTCTRL_AUTOPULL_BITS | PIO_SM0_SHIFTCTRL_FJOIN_TX_BITS
                                          | (24u << PIO_SM0_SHIFTCTRL_PULL_THRESH_LSB));
    reg_set(PIO_SM0_PINCTRL_OFFSET, (1u << PIO_SM0_PINCTRL_SIDESET_COUNT_LSB) | (pin << PIO_SM0_PINCTRL_SIDESET_BASE_LSB)
                                        | (1u << PIO_SM0_PINCTRL_SET_COUNT_LSB) | (pin << PIO_SM0_PINCTRL_SET_BASE_LSB));
    reg_set(PIO_CTRL_OFFSET, reg(PIO_CTRL_OFFSET) | (1u << 4) | (1u << 8));
    reg_set(PIO_SM0_INSTR_OFFSET, 0xe081u);   /* set pindirs, 1: the pin becomes an output */
    reg_set(PIO_SM0_INSTR_OFFSET, 0x0000u);   /* jmp 0 */
    reg_set(PIO_CTRL_OFFSET, reg(PIO_CTRL_OFFSET) | 1u);
    uint64_t end = rp2350_time_us() + LINE_LOW_US;
    while (rp2350_time_us() < end) {
    }
    return 0;
}

int rp2350_ws2812_put(uint32_t word)
{
    for (unsigned i = 0; i < PUT_TRIES; i++) {
        if (!(reg(PIO_FSTAT_OFFSET) & (1u << PIO_FSTAT_TXFULL_LSB))) {
            reg_set(PIO_TXF0_OFFSET, word);
            return 0;
        }
    }
    return -1;
}
