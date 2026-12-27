#pragma once

/*
 * The numbers of a MIPI-DSI video link, with no register: the PLL of the lanes, the pixel clock's divider,
 * and a line's timing seen from both sides of the bridge (pixels on one, bytes of a lane on the other).
 */

#include <stdbool.h>
#include <stdint.h>

/* The lanes' PLL: f = ref * m / n, with 5 MHz <= ref / n <= 40 MHz and m even. */
#define LL_DSI_REF_MIN_HZ 5000000u
#define LL_DSI_REF_MAX_HZ 40000000u
#define LL_DSI_PLL_NEAR_HZ 10000u       /* good enough to stop looking */

typedef struct {
    uint32_t ref_hz;
    uint16_t m;
    uint8_t  n;
} ll_dsi_pll_t;

static inline bool ll_dsi_pll(ll_dsi_pll_t *pll, uint32_t ref_hz, uint32_t lane_mbps)
{
    const uint64_t want = (uint64_t)lane_mbps * 1000000u;
    uint32_t first = ref_hz / LL_DSI_REF_MAX_HZ, last = ref_hz / LL_DSI_REF_MIN_HZ;
    uint64_t best = UINT64_MAX;
    *pll = (ll_dsi_pll_t){ .ref_hz = ref_hz };
    for (uint32_t n = first ? first : 1u; n <= last; n++) {
        uint64_t m = want * n / ref_hz;
        if (m == 0 || (m & 1u))
            continue;
        uint64_t off_hz = (want * n - ref_hz * m) / n;
        if (off_hz >= best)
            continue;
        best = off_hz;
        pll->m = (uint16_t)m;
        pll->n = (uint8_t)n;
        if (off_hz < LL_DSI_PLL_NEAR_HZ)
            break;
    }
    return pll->m != 0;
}

typedef struct {
    uint32_t sync, back, active, front;
} ll_dsi_line_t;

static inline uint32_t ll_dsi_round(uint64_t a, uint64_t b)
{
    return (uint32_t)((a + b / 2u) / b);
}

static inline uint32_t ll_dsi_pixel_div(uint32_t src_hz, uint32_t pixel_hz)
{
    uint32_t div = ll_dsi_round(src_hz, pixel_hz);
    return div ? div : 1u;
}

/* The line as the panel wants it, for the bridge: the pixel clock is the source's divided by a whole number,
 * so the front porch takes what the refresh rate asks for. False when it cannot. */
static inline bool ll_dsi_bridge_line(ll_dsi_line_t *line, uint32_t src_hz, uint32_t div, uint32_t pixel_hz,
                                      uint32_t max_total)
{
    uint32_t total = line->sync + line->back + line->active + line->front;
    uint32_t real = ll_dsi_round((uint64_t)src_hz * total, (uint64_t)div * pixel_hz);
    if (real > max_total || real + line->front <= total)
        return false;
    line->front = real + line->front - total;
    return true;
}

/* The same line in bytes of one lane, for the host. Its parts add up to the whole line. */
static inline ll_dsi_line_t ll_dsi_host_line(const ll_dsi_line_t *line, const ll_dsi_pll_t *pll, uint32_t pixel_hz)
{
    const uint64_t up = (uint64_t)pll->ref_hz * pll->m, down = (uint64_t)pll->n * pixel_hz * 8u;
    ll_dsi_line_t host = {
        .sync = ll_dsi_round(line->sync * up, down),
        .back = ll_dsi_round(line->back * up, down),
        .front = ll_dsi_round(line->front * up, down),
    };
    host.active = ll_dsi_round((uint64_t)(line->sync + line->back + line->active + line->front) * up, down)
                - host.sync - host.back - host.front;
    return host;
}
