#pragma once

/*
 * The ST7789 command layer shared by the kernel framebuffer driver
 * (st7789_hw.c) and the userspace libst7789 (ADR 043).
 *
 * Pure C17 + libc: no GPIO, SPI, sleep or logging. Every byte leaves through
 * the caller's st7789_io_t, which keeps command bytes apart from data bytes
 * (the panel's DC line) and takes the inter-command delays as items of their
 * own. Error convention (ADR 001): 0 on success, -errno on failure; a
 * transport error stops the sequence and is returned as is.
 *
 * Data buffers handed to io->data live on the caller's stack, so a transport
 * that needs DMA-capable memory gets it.
 */

#include <stddef.h>
#include <stdint.h>

#define ST7789_SWRESET  0x01
#define ST7789_SLPIN    0x10
#define ST7789_SLPOUT   0x11
#define ST7789_NORON    0x13
#define ST7789_INVOFF   0x20
#define ST7789_INVON    0x21
#define ST7789_DISPON   0x29
#define ST7789_CASET    0x2A
#define ST7789_RASET    0x2B
#define ST7789_RAMWR    0x2C
#define ST7789_MADCTL   0x36
#define ST7789_COLMOD   0x3A
#define ST7789_RAMCTRL  0xB0

typedef struct {
    int (*cmd)(void *ctx, uint8_t c);
    int (*data)(void *ctx, const void *buf, size_t len);
    int (*delay_ms)(void *ctx, unsigned ms);
} st7789_io_t;

typedef struct {
    uint8_t  swap_xy;       /* MADCTL MV: the offsets cross over */
    uint16_t col_offset;
    uint16_t row_offset;
} st7789_geom_t;

/* SWRESET .. DISPON, ending with the panel on. The caller owns the hardware
 * reset line, the backlight and any clear. */
int st7789_seq_init(const st7789_io_t *io, void *ctx, uint8_t madctl);

/* INVON or INVOFF. Init turns inversion on, as the ST7789 IPS panels need;
 * a panel that shows a negative (the M5Stack Core's ILI9342C) is sent 0 after. */
int st7789_seq_invert(const st7789_io_t *io, void *ctx, int on);

/* SLPIN, then the 5 ms the panel needs before its next command. */
int st7789_seq_sleep_in(const st7789_io_t *io, void *ctx);

/* SLPOUT, then the 120 ms the panel needs before its next command. */
int st7789_seq_sleep_out(const st7789_io_t *io, void *ctx);

/* CASET, RASET, RAMWR for the w x h rectangle at (x, y). The pixel bytes
 * follow as data. -EINVAL for an empty rectangle. */
int st7789_seq_window(const st7789_io_t *io, void *ctx, const st7789_geom_t *g,
                      uint16_t x, uint16_t y, uint16_t w, uint16_t h);

/* Host-order RGB565 to the big-endian wire order, element by element: `dst`
 * may equal `src`, and nothing past `n` elements is written. */
void st7789_swap565(uint16_t *dst, const uint16_t *src, size_t n);
