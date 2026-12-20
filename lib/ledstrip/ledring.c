#include "duneos/ledring.h"
#include "duneos/ledstrip_core.h"

/* Weight of the head and of each tail pixel, out of 256. */
static const uint16_t k_weight[LEDRING_TAIL + 1] = { 256, 128, 48 };

void ledring_params_default(ledring_params_t *p)
{
    p->level = LEDRING_DEFAULT_LEVEL;
    p->r = p->g = p->b = 255;
    p->fade_ms = LEDRING_FADE_MS;
    p->flash_ms = LEDRING_FLASH_MS;
}

void ledring_init(ledring_t *r)
{
    r->head = 0;
    r->dir = 1;
    r->flags = 0;
    r->turn_ms = 0;
    r->press_ms = 0;
}

static uint32_t age_of(uint32_t now_ms, uint32_t then_ms)
{
    int32_t d = (int32_t)(now_ms - then_ms);
    return d < 0 ? 0u : (uint32_t)d;
}

void ledring_track(ledring_t *r, const ledring_geom_t *g, int32_t delta)
{
    int32_t step = delta % (int32_t)g->size;
    int32_t h = ((int32_t)r->head + step + (int32_t)g->size) % (int32_t)g->size;
    r->head = (uint16_t)h;
}

void ledring_turn(ledring_t *r, const ledring_geom_t *g, int32_t delta, uint32_t now_ms)
{
    ledring_track(r, g, delta);
    if (delta == 0) return;
    r->dir = delta > 0 ? 1 : -1;
    r->turn_ms = now_ms;
    r->flags |= LEDRING_F_COMET;
}

void ledring_press(ledring_t *r, uint32_t now_ms)
{
    r->press_ms = now_ms;
    r->flags |= LEDRING_F_FLASH;
}

void ledring_clear(ledring_t *r)
{
    r->flags = 0;
}

uint16_t ledring_head_pixel(const ledring_t *r, const ledring_geom_t *g)
{
    uint32_t size = g->size;
    uint32_t back = g->ccw ? size - r->head : r->head;
    return (uint16_t)((g->offset + back) % size);
}

uint16_t ledring_fade(uint32_t age_ms, uint32_t span_ms)
{
    if (span_ms == 0 || age_ms >= span_ms) return 0;
    return (uint16_t)(((span_ms - age_ms) * 256u) / span_ms);
}

static uint8_t channel(uint8_t colour, uint8_t level, uint32_t weight, uint32_t fade)
{
    uint32_t base = ledstrip_scale8(colour, level);
    return (uint8_t)(((base * weight >> 8) * fade) >> 8);
}

static void put_max(uint8_t *px, const uint8_t v[3])
{
    for (int c = 0; c < 3; c++)
        if (v[c] > px[c]) px[c] = v[c];
}

void ledring_render(const ledring_t *r, const ledring_geom_t *g, const ledring_params_t *p,
                    uint32_t now_ms, uint8_t *rgb)
{
    size_t n = g->size;
    for (size_t i = 0; i < 3 * n; i++) rgb[i] = 0;

    if (r->flags & LEDRING_F_COMET) {
        uint32_t fade = ledring_fade(age_of(now_ms, r->turn_ms), p->fade_ms);
        if (fade) {
            int32_t head = (int32_t)ledring_head_pixel(r, g);
            int32_t step = g->ccw ? -r->dir : r->dir;
            for (uint32_t k = 0; k <= LEDRING_TAIL && k < n; k++) {
                int32_t at = ((head - step * (int32_t)k) % (int32_t)n + (int32_t)n) % (int32_t)n;
                uint8_t v[3] = {
                    channel(p->r, p->level, k_weight[k], fade),
                    channel(p->g, p->level, k_weight[k], fade),
                    channel(p->b, p->level, k_weight[k], fade),
                };
                put_max(&rgb[3 * (size_t)at], v);
            }
        }
    }
    if (r->flags & LEDRING_F_FLASH) {
        uint32_t fade = ledring_fade(age_of(now_ms, r->press_ms), p->flash_ms);
        if (fade) {
            uint8_t v[3] = {
                channel(p->r, p->level, 256, fade),
                channel(p->g, p->level, 256, fade),
                channel(p->b, p->level, 256, fade),
            };
            for (size_t i = 0; i < n; i++) put_max(&rgb[3 * i], v);
        }
    }
}

bool ledring_active(const ledring_t *r, const ledring_params_t *p, uint32_t now_ms)
{
    if ((r->flags & LEDRING_F_COMET) && age_of(now_ms, r->turn_ms) < p->fade_ms) return true;
    if ((r->flags & LEDRING_F_FLASH) && age_of(now_ms, r->press_ms) < p->flash_ms) return true;
    return false;
}

void ledring_expire(ledring_t *r, const ledring_params_t *p, uint32_t now_ms)
{
    if ((r->flags & LEDRING_F_COMET) && age_of(now_ms, r->turn_ms) >= p->fade_ms)
        r->flags &= (uint8_t)~LEDRING_F_COMET;
    if ((r->flags & LEDRING_F_FLASH) && age_of(now_ms, r->press_ms) >= p->flash_ms)
        r->flags &= (uint8_t)~LEDRING_F_FLASH;
}

bool ledring_dark(const ledring_t *r, const ledring_params_t *p, uint32_t now_ms,
                  const uint8_t *rgb, size_t count)
{
    if (ledring_active(r, p, now_ms)) return false;
    for (size_t i = 0; i < 3 * count; i++)
        if (rgb[i]) return false;
    return true;
}
