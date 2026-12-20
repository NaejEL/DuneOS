#include "duneos/ledstrip_core.h"

#include <errno.h>

typedef struct {
    uint16_t t0h_ns, t0l_ns, t1h_ns, t1l_ns;
    uint16_t latch_us;
} chip_ns_t;

static const chip_ns_t k_chip[] = {
    [LEDSTRIP_CHIP_WS2812] = { 400, 850, 800, 450, 300 },
    [LEDSTRIP_CHIP_SK6812] = { 300, 900, 600, 600, 100 },
};

static uint16_t ticks(uint32_t ns, uint32_t res_hz)
{
    uint64_t t = ((uint64_t)ns * res_hz + 500000000u) / 1000000000u;
    return (uint16_t)t;
}

int ledstrip_timing(ledstrip_chip_t chip, uint32_t res_hz, ledstrip_timing_t *out)
{
    if (!out || (unsigned)chip > LEDSTRIP_CHIP_SK6812) return -EINVAL;
    if (res_hz < 10000000u || res_hz > 80000000u) return -EINVAL;
    const chip_ns_t *c = &k_chip[chip];
    out->t0h = ticks(c->t0h_ns, res_hz);
    out->t0l = ticks(c->t0l_ns, res_hz);
    out->t1h = ticks(c->t1h_ns, res_hz);
    out->t1l = ticks(c->t1l_ns, res_hz);
    out->latch = (uint16_t)(((uint64_t)c->latch_us * res_hz) / 1000000u);
    return 0;
}

uint32_t ledstrip_latch_us(ledstrip_chip_t chip)
{
    return (unsigned)chip > LEDSTRIP_CHIP_SK6812 ? 0 : k_chip[chip].latch_us;
}

uint32_t ledstrip_frame_us(ledstrip_chip_t chip, size_t count)
{
    if ((unsigned)chip > LEDSTRIP_CHIP_SK6812) return 0;
    const chip_ns_t *c = &k_chip[chip];
    uint32_t bit0_ns = (uint32_t)c->t0h_ns + c->t0l_ns;
    uint32_t bit1_ns = (uint32_t)c->t1h_ns + c->t1l_ns;
    uint32_t bit_ns = bit1_ns > bit0_ns ? bit1_ns : bit0_ns;
    uint64_t ns = (uint64_t)count * 24u * bit_ns;
    return (uint32_t)(ns / 1000u) + c->latch_us;
}

static const uint8_t k_order_idx[6][3] = {
    [LEDSTRIP_ORDER_GRB] = { 1, 0, 2 },
    [LEDSTRIP_ORDER_RGB] = { 0, 1, 2 },
    [LEDSTRIP_ORDER_BRG] = { 2, 0, 1 },
    [LEDSTRIP_ORDER_RBG] = { 0, 2, 1 },
    [LEDSTRIP_ORDER_GBR] = { 1, 2, 0 },
    [LEDSTRIP_ORDER_BGR] = { 2, 1, 0 },
};

static const uint8_t *order_idx(ledstrip_order_t order)
{
    return k_order_idx[(unsigned)order > LEDSTRIP_ORDER_BGR ? LEDSTRIP_ORDER_GRB : order];
}

void ledstrip_permute(ledstrip_order_t order, const uint8_t rgb[3], uint8_t out[3])
{
    const uint8_t *p = order_idx(order);
    out[0] = rgb[p[0]];
    out[1] = rgb[p[1]];
    out[2] = rgb[p[2]];
}

void ledstrip_unpermute(ledstrip_order_t order, const uint8_t wire[3], uint8_t rgb[3])
{
    const uint8_t *p = order_idx(order);
    rgb[p[0]] = wire[0];
    rgb[p[1]] = wire[1];
    rgb[p[2]] = wire[2];
}

uint8_t ledstrip_scale8(uint8_t x, uint8_t s)
{
    return (uint8_t)(((unsigned)x * ((unsigned)s + 1u)) >> 8);
}

static uint32_t scaled_estimate(const uint8_t *rgb, size_t count, uint8_t scale)
{
    uint64_t sum = 0;
    for (size_t i = 0; i < count; i++) {
        sum += (uint64_t)ledstrip_scale8(rgb[3 * i], scale) * LEDSTRIP_MA_RED;
        sum += (uint64_t)ledstrip_scale8(rgb[3 * i + 1], scale) * LEDSTRIP_MA_GREEN;
        sum += (uint64_t)ledstrip_scale8(rgb[3 * i + 2], scale) * LEDSTRIP_MA_BLUE;
    }
    return (uint32_t)((sum + 127u) / 255u) + (uint32_t)count * LEDSTRIP_MA_IDLE;
}

uint32_t ledstrip_estimate_ma(const uint8_t *rgb, size_t count)
{
    return scaled_estimate(rgb, count, 255);
}

uint32_t ledstrip_cap_frame(uint8_t *rgb, size_t count, uint32_t max_ma, uint8_t *scale)
{
    uint32_t est = ledstrip_estimate_ma(rgb, count);
    if (scale) *scale = 255;
    if (est <= max_ma) return est;

    uint32_t idle = (uint32_t)count * LEDSTRIP_MA_IDLE;
    uint32_t budget = max_ma > idle ? max_ma - idle : 0;
    uint32_t dyn = est - idle;
    uint32_t first = dyn ? (uint32_t)(((uint64_t)255u * budget) / dyn) : 255u;
    uint8_t s = first > 255u ? 255 : (uint8_t)first;

    /* scale8's +1 bias can leave the first guess a hair over: step down until
     * the scaled frame fits. Scale 0 draws only the idle current, so it ends. */
    for (;;) {
        est = scaled_estimate(rgb, count, s);
        if (est <= max_ma || s == 0) break;
        s--;
    }
    for (size_t i = 0; i < 3 * count; i++) rgb[i] = ledstrip_scale8(rgb[i], s);
    if (scale) *scale = s;
    return est;
}

int ledstrip_write_pixels(size_t len, size_t count)
{
    if (len == 0 || len % 3u != 0) return -EINVAL;
    size_t n = len / 3u;
    return (int)(n > count ? count : n);
}
