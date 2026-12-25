#pragma once
/* The RP2350 as both processor architectures see it: registers only, no assembler and no
 * header of one architecture. Register names and offsets are the pico-sdk's generated headers
 * (BSD-3-Clause), which track the datasheet of 2026-11-19; each function names its section. */
#include <stdint.h>

#include "board_config.h"

/* The host test of hal_ws2812.c replaces the accessor with a model of the registers. */
#ifndef RP2350_REG
#define RP2350_REG(addr) (*(volatile uint32_t *)(uintptr_t)(addr))
#endif

/* The pins of an audio bus the board declares (`audio:` in board.yaml) are never driven by an image: on the
 * boards that have one, the converter's amplifier has no control pin and is always on. A board with no
 * audio declares none and every pin is free. */
#ifdef DUNEOS_AUDIO_BCLK_PIN
#define RP2350_GPIO_NEVER_DRIVEN_MASK \
    ((1u << DUNEOS_AUDIO_BCLK_PIN) | (1u << DUNEOS_AUDIO_WS_PIN) | (1u << DUNEOS_AUDIO_DOUT_PIN))
#else
#define RP2350_GPIO_NEVER_DRIVEN_MASK 0u
#endif
#define RP2350_GPIO_COUNT 30u

typedef struct {
    uint32_t chip_id;       /* SYSINFO CHIP_ID */
    uint32_t revision;      /* CHIP_ID[31:28]: the stepping, A0..A4 numbering of the datasheet */
    uint32_t rom_version;   /* byte 0x13 of the boot ROM: 2 = A2, 3 = A3, 4 = A4 */
    uint32_t reset_bits;    /* POWMAN CHIP_RESET */
    uint32_t wdt_reason;    /* WATCHDOG REASON */
} rp2350_info_t;

/* SYSINFO CHIP_ID (§12.15.1), ROM version byte (§5.4.1), POWMAN CHIP_RESET (§6.4),
 * WATCHDOG REASON (§12.9) */
void rp2350_info_read(rp2350_info_t *out);
const char *rp2350_reset_cause(const rp2350_info_t *info);

/* §9.1 GPIO, §9.6 pads, §9.8 SIO GPIO controls: function select, output enable and level. Pins in
 * RP2350_GPIO_NEVER_DRIVEN_MASK are refused with -1. */
int rp2350_gpio_init_output(unsigned pin, int level);
int rp2350_gpio_put(unsigned pin, int level);
/* Hands a pin to a peripheral: pad ready for it (isolation and output-disable off, input on), then FUNCSEL
 * `funcsel` (§9.4 table). Refused like the other calls. */
int rp2350_gpio_function(unsigned pin, unsigned funcsel);
uint32_t rp2350_gpio_ctrl(unsigned pin);   /* IO_BANK0 GPIOn_CTRL, read only */
uint32_t rp2350_gpio_status(unsigned pin); /* IO_BANK0 GPIOn_STATUS, read only */

/* §11 PIO0, state machine 0: a WS2812 data line. `order` is the board's LEDSTRIP order id (grb 0, rgb 1, brg 2,
 * rbg 3, gbr 4, bgr 5). Init takes the block out of reset and starts the program at 800 kHz for a system clock of
 * sys_hz; put queues one pixel (0 on success, -1 when the FIFO stayed full) and returns, the PIO shifts it out. */
#define RP2350_WS2812_GRB 0u
uint32_t rp2350_ws2812_word(uint8_t r, uint8_t g, uint8_t b, unsigned order);
int rp2350_ws2812_init(unsigned pin, uint32_t sys_hz);
int rp2350_ws2812_put(uint32_t word);

/* §12.1 UART (PL011). Polled; neither call ever waits. */
void rp2350_uart0_init(uint32_t clk_peri_hz, uint32_t baud, unsigned tx_pin, unsigned rx_pin);
int rp2350_uart0_try_put(uint8_t c);
int rp2350_uart0_try_get(void);

/* §12.8 TIMER0 raw time, read high-low-high. */
uint64_t rp2350_time_us(void);

/* §5.4 boot ROM API. The caller passes the flag of its architecture's function table. */
void *rp2350_rom_lookup(uint16_t code, uint16_t flags);
int rp2350_rom_reboot(uint32_t flags, uint32_t delay_ms, uint32_t p0, uint32_t p1);

#if defined(__riscv)
#define RP2350_ROM_LOOKUP_ADDR 0x00007df8u
#define RP2350_ROM_FUNC_FLAG   0x0001u
#else
#define RP2350_ROM_LOOKUP_ADDR 0x00000016u
#define RP2350_ROM_FUNC_FLAG   0x0004u
#endif

#define RP2350_REBOOT_BOOTSEL        0x0002u
#define RP2350_REBOOT_PC_SP          0x000du
#define RP2350_REBOOT_NO_RETURN      0x0100u

/* §7.5 resets: takes the blocks of `mask` (RESETS_RESET_*_BITS) out of reset and waits. */
void rp2350_unreset(uint32_t mask);
