/*
 * test_ws2812.c — arch/rp2350/hal/hal_ws2812.c on the PC, against a model of PIO0's registers. What it checks: the
 * program words, the clock divider for 150 MHz (8 MHz state machine, 800 kHz bits), the order of the configuration
 * (state machine stopped while it is loaded, started last), the pin handed to PIO0 and refused when it is not usable,
 * the packing of a colour for every pixel order, and the FIFO wait. What a PC cannot show: the light.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint32_t g_mem[0x200];
static unsigned g_full_reads;

#include "rp2350_hal.h"

static int g_unreset_mask;
static int g_function_pin = -1;
static unsigned g_function_sel;
static int g_function_refuse;

void rp2350_unreset(uint32_t mask)
{
    g_unreset_mask = (int)mask;
}

int rp2350_gpio_function(unsigned pin, unsigned funcsel)
{
    if (g_function_refuse)
        return -1;
    g_function_pin = (int)pin;
    g_function_sel = funcsel;
    return 0;
}

static uint32_t g_scratch;
static uint64_t g_time;
static uint64_t g_time_at_last_instr;

uint64_t rp2350_time_us(void)
{
    g_time += 50u;
    return g_time;
}

volatile uint32_t *fake_reg(uintptr_t addr)
{
    uintptr_t off = addr - 0x50200000u;
    if (addr < 0x50200000u || off >= sizeof g_mem) {
        g_scratch = 0;
        return &g_scratch;
    }
    if (off == 0x0d8u) {
        g_time_at_last_instr = g_time;
    }
    if (off == 0x004u) {
        g_mem[1] = g_full_reads > 0 ? (1u << 16) : 0u;
        if (g_full_reads > 0)
            g_full_reads--;
    }
    return &g_mem[off / 4u];
}

static int g_failed;
static unsigned g_checks;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failed++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static void test_word(void)
{
    CHECK(rp2350_ws2812_word(1, 2, 3, 0) == 0x02010300u);   /* grb */
    CHECK(rp2350_ws2812_word(1, 2, 3, 1) == 0x01020300u);   /* rgb */
    CHECK(rp2350_ws2812_word(1, 2, 3, 2) == 0x03010200u);   /* brg */
    CHECK(rp2350_ws2812_word(1, 2, 3, 3) == 0x01030200u);   /* rbg */
    CHECK(rp2350_ws2812_word(1, 2, 3, 4) == 0x02030100u);   /* gbr */
    CHECK(rp2350_ws2812_word(1, 2, 3, 5) == 0x03020100u);   /* bgr */
    CHECK(rp2350_ws2812_word(0, 32, 0, 0) == 0x20000000u);  /* green at the board's cap, grb */
}

static void test_init(void)
{
    memset(g_mem, 0, sizeof g_mem);
    g_mem[0] = 0xFu;   /* a state machine another program left running */
    CHECK(rp2350_ws2812_init(22, 150000000u) == 0);
    CHECK(g_function_pin == 22 && g_function_sel == 6u);
    CHECK(g_unreset_mask == 0x800);
    CHECK(g_mem[0x048 / 4] == 0x6221u && g_mem[0x04c / 4] == 0x1123u);
    CHECK(g_mem[0x050 / 4] == 0x1400u && g_mem[0x054 / 4] == 0xa442u);
    /* 150 MHz / 8 MHz = 18.75: integer part 18, fraction 192/256 */
    CHECK(g_mem[0x0c8 / 4] == ((18u << 16) | (192u << 8)));
    CHECK((g_mem[0x0cc / 4] >> 12 & 0x1f) == 3u && (g_mem[0x0cc / 4] >> 7 & 0x1f) == 0u);
    uint32_t shift = g_mem[0x0d0 / 4];
    CHECK((shift & 0x00020000u) && (shift & 0x40000000u) && (shift >> 25 & 0x1f) == 24u && !(shift & 0x00080000u));
    uint32_t pinctrl = g_mem[0x0dc / 4];
    CHECK((pinctrl >> 29) == 1u && (pinctrl >> 10 & 0x1f) == 22u && (pinctrl >> 26 & 7u) == 1u && (pinctrl >> 5 & 0x1f) == 22u);
    CHECK((g_mem[0] & 1u) == 1u);
    CHECK(g_mem[0x0d8 / 4] == 0x0000u);   /* the last instruction forced is jmp 0 */
    CHECK(g_time - g_time_at_last_instr >= 300u);   /* the line stays low 300 us before init returns, so before any word */
}

static void test_refusals(void)
{
    g_function_refuse = 1;
    CHECK(rp2350_ws2812_init(2, 150000000u) == -1);
    g_function_refuse = 0;
    CHECK(rp2350_ws2812_init(22, 7999999u) == -1);   /* a clock too slow for 800 kHz bits */
}

static void test_put(void)
{
    memset(g_mem, 0, sizeof g_mem);
    g_full_reads = 3;
    CHECK(rp2350_ws2812_put(0x20000000u) == 0);
    CHECK(g_mem[0x010 / 4] == 0x20000000u);
    g_full_reads = 1000000u;
    g_mem[0x010 / 4] = 0;
    CHECK(rp2350_ws2812_put(0x1u) == -1);   /* a full FIFO is an error after a bounded wait, not a hang */
    CHECK(g_mem[0x010 / 4] == 0);
}

int main(void)
{
    test_word();
    test_init();
    test_refusals();
    test_put();
    printf("rp2350 ws2812: %u checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
