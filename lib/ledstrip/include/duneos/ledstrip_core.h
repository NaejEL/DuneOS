#pragma once

/*
 * Pure arithmetic of the addressable-strip node (/dev/ledstrip<N>): bit timing,
 * wire order, board brightness limit, current budget and write lengths. Shared
 * by the kernel driver and the SDK's power estimate (ADR 043); it names no SDK.
 */

#include <stddef.h>
#include <stdint.h>

/* The values are the ones bspgen writes into board_config.h. */
typedef enum {
    LEDSTRIP_CHIP_WS2812 = 0,
    LEDSTRIP_CHIP_SK6812 = 1,
} ledstrip_chip_t;

typedef enum {
    LEDSTRIP_ORDER_GRB = 0,
    LEDSTRIP_ORDER_RGB = 1,
    LEDSTRIP_ORDER_BRG = 2,
    LEDSTRIP_ORDER_RBG = 3,
    LEDSTRIP_ORDER_GBR = 4,
    LEDSTRIP_ORDER_BGR = 5,
} ledstrip_order_t;

/* Board default when board.yaml gives no max_ma. */
#define LEDSTRIP_DEFAULT_MAX_MA 100u

/* FastLED's power model: milliamps of one full channel, and one idle LED. */
#define LEDSTRIP_MA_RED   16u
#define LEDSTRIP_MA_GREEN 11u
#define LEDSTRIP_MA_BLUE  15u
#define LEDSTRIP_MA_IDLE   1u

/* The RMT resolution the HAL programs; every timing below is built from it. */
#define LEDSTRIP_RMT_RES_HZ 20000000u

typedef struct {
    uint16_t t0h, t0l, t1h, t1l;
    uint16_t latch;
} ledstrip_timing_t;

/* Ticks of a pulse train at res_hz (10 MHz..80 MHz). -EINVAL on a bad chip or
 * resolution. Each value is the nearest tick to the chip's datasheet figure. */
int ledstrip_timing(ledstrip_chip_t chip, uint32_t res_hz, ledstrip_timing_t *out);

/* Latch (reset) time the chip needs, in microseconds. */
uint32_t ledstrip_latch_us(ledstrip_chip_t chip);

/* Microseconds one frame of `count` pixels occupies the wire, latch included. */
uint32_t ledstrip_frame_us(ledstrip_chip_t chip, size_t count);

/* rgb[0..2] is R,G,B; out receives the three bytes in wire order. */
void ledstrip_permute(ledstrip_order_t order, const uint8_t rgb[3], uint8_t out[3]);

/* The inverse: wire holds three bytes in wire order, rgb receives R,G,B. */
void ledstrip_unpermute(ledstrip_order_t order, const uint8_t wire[3], uint8_t rgb[3]);

/* (x * (s + 1)) >> 8: s = 255 is the identity. */
uint8_t ledstrip_scale8(uint8_t x, uint8_t s);

/* Milliamps `count` R,G,B pixels draw under FastLED's model, idle included. */
uint32_t ledstrip_estimate_ma(const uint8_t *rgb, size_t count);

/*
 * Scales rgb[0 .. 3*count) in place so the estimate is at most max_ma, and
 * returns the estimate after. *scale receives the factor applied (255 = none).
 * A frame already under budget is left byte for byte.
 */
uint32_t ledstrip_cap_frame(uint8_t *rgb, size_t count, uint32_t max_ma, uint8_t *scale);

/*
 * Pixels one write() of `len` bytes updates, for a strip of `count`: -EINVAL
 * when len is 0 or not a multiple of 3, else min(len / 3, count). The write
 * returns 3 times that.
 */
int ledstrip_write_pixels(size_t len, size_t count);
