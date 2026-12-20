#include "duneos/ledring.h"

#include <errno.h>
#include <string.h>

/* Index of the palette entry a press ripple uses: the one across from the head's. */
#define RIPPLE_INDEX 128u
/* A ripple is this wide, in 1/16 pixel on each side of its crest. */
#define RIPPLE_WIDTH 32u
#define VEL_ONE      16u

void ledring_params_default(ledring_params_t *p)
{
    memset(p, 0, sizeof(*p));
    p->mode = LEDRING_MODE_COMET;
    p->fx = LED_FX_BREATHE;
    p->speed = 128;
    p->intensity = 128;
    p->level = LEDRING_DEFAULT_LEVEL;
    p->fade_ms = LEDRING_FADE_MS;
    p->flash_ms = LEDRING_FLASH_MS;
    for (unsigned i = 0; i < 16; i++)
        p->pal.e[i].r = p->pal.e[i].g = p->pal.e[i].b = 65535;
}

void ledring_init(ledring_t *r, const ledring_geom_t *g)
{
    memset(r, 0, sizeof(*r));
    r->dir = 1;
    r->gauge = (uint16_t)(g->size * 128u);
}

static uint32_t age_of(uint32_t now_ms, uint32_t then_ms)
{
    int32_t d = (int32_t)(now_ms - then_ms);
    return d < 0 ? 0u : (uint32_t)d;
}

void ledring_track(ledring_t *r, const ledring_geom_t *g, int32_t delta)
{
    int32_t size = (int32_t)g->size;
    int32_t h = ((int32_t)r->head + delta % size + size) % size;
    r->head = (uint16_t)h;
    r->phase += (uint32_t)delta;

    int32_t full = (int32_t)g->size * 256;
    int32_t gv = (int32_t)r->gauge + (delta % 64) * (int32_t)(g->size * 256u / LEDRING_GAUGE_DETENTS);
    r->gauge = (uint16_t)(gv < 0 ? 0 : gv > full ? full : gv);
}

void ledring_turn(ledring_t *r, const ledring_geom_t *g, int32_t delta, uint32_t now_ms)
{
    ledring_track(r, g, delta);
    if (delta == 0) return;

    uint32_t dt = age_of(now_ms, r->turn_ms);
    uint32_t inst = 1u;
    if (r->flags & LEDRING_F_TURN) {
        if (dt < 16u) dt = 16u;
        if (dt > 1600u) dt = 1600u;
        inst = (100u * VEL_ONE) / dt;
        if (inst == 0) inst = 1;
        uint32_t mag = (uint32_t)(delta < 0 ? -delta : delta);
        inst *= mag > 8u ? 8u : mag;
    }
    uint32_t v = (r->vel + 3u * inst) / 4u;
    r->vel = (uint16_t)(v > 255u ? 255u : v);
    r->dir = delta > 0 ? 1 : -1;
    r->turn_ms = now_ms;
    r->flags |= LEDRING_F_TURN;
}

void ledring_press(ledring_t *r, uint32_t now_ms)
{
    r->press_ms = now_ms;
    r->flags |= LEDRING_F_PRESS;
}

void ledring_clear(ledring_t *r)
{
    r->flags = 0;
    r->vel = 0;
}

uint16_t ledring_pixel(const ledring_geom_t *g, uint32_t steps)
{
    uint32_t size = g->size;
    uint32_t s = steps % size;
    uint32_t back = g->ccw ? (size - s) % size : s;
    return (uint16_t)((g->offset + back) % size);
}

uint16_t ledring_head_pixel(const ledring_t *r, const ledring_geom_t *g)
{
    return ledring_pixel(g, r->head);
}

uint16_t ledring_fade(uint32_t age_ms, uint32_t span_ms)
{
    if (span_ms == 0 || age_ms >= span_ms) return 0;
    return (uint16_t)(((span_ms - age_ms) * 256u) / span_ms);
}

uint32_t ledring_span_ms(const ledring_params_t *p)
{
    bool slow = p->mode == LEDRING_MODE_WHEEL || p->mode == LEDRING_MODE_GAUGE;
    return slow ? 2u * p->fade_ms : p->fade_ms;
}

static uint32_t eff_vel(const ledring_t *r, const ledring_params_t *p, uint32_t now_ms)
{
    return ((uint32_t)r->vel * ledring_fade(age_of(now_ms, r->turn_ms), p->fade_ms)) >> 8;
}

uint32_t ledring_tail(const ledring_t *r, const ledring_geom_t *g, const ledring_params_t *p,
                      uint32_t now_ms)
{
    uint32_t t = LEDRING_TAIL + eff_vel(r, p, now_ms) / VEL_ONE;
    uint32_t cap = g->size - 1u;
    return t > cap ? cap : t;
}

/* v * s / 256 with s in 0..256. */
static uint16_t mul256(uint16_t v, uint32_t s)
{
    return (uint16_t)(((uint32_t)v * s) >> 8);
}

static led_rgb16_t scaled(led_rgb16_t c, uint32_t s)
{
    led_rgb16_t o = { mul256(c.r, s), mul256(c.g, s), mul256(c.b, s) };
    return o;
}

static void put_max(led_rgb16_t *px, led_rgb16_t v)
{
    if (v.r > px->r) px->r = v.r;
    if (v.g > px->g) px->g = v.g;
    if (v.b > px->b) px->b = v.b;
}

static void render_comet(const ledring_t *r, const ledring_geom_t *g, const ledring_params_t *p,
                         uint32_t now_ms, led_rgb16_t *f)
{
    if (!(r->flags & LEDRING_F_TURN)) return;
    uint32_t fade = ledring_fade(age_of(now_ms, r->turn_ms), p->fade_ms);
    if (!fade) return;
    uint32_t v = eff_vel(r, p, now_ms);
    uint32_t len = ledring_tail(r, g, p, now_ms);
    uint32_t gain = 128u + (v * 2u > 127u ? 127u : v * 2u);

    for (uint32_t k = 0; k <= len; k++) {
        uint32_t w = 256u;
        if (k) w = (((len + 1u - k) * 256u) / (len + 1u)) * gain >> 8;
        int32_t size = (int32_t)g->size;
        int32_t back = ((int32_t)r->head - r->dir * (int32_t)k) % size;
        uint32_t steps = (uint32_t)(back < 0 ? back + size : back);
        uint8_t idx = (uint8_t)((k * 240u) / (len + 1u));
        led_rgb16_t c = led_palette16_get(&p->pal, idx, 255, LED_PAL_WRAP);
        f[ledring_pixel(g, steps)] = scaled(c, w * fade >> 8);
    }
}

static void render_wheel(const ledring_t *r, const ledring_geom_t *g, const ledring_params_t *p,
                         uint32_t now_ms, led_rgb16_t *f)
{
    if (!(r->flags & LEDRING_F_TURN)) return;
    uint32_t fade = ledring_fade(age_of(now_ms, r->turn_ms), ledring_span_ms(p));
    if (!fade) return;
    uint32_t n = g->size;
    for (uint32_t k = 0; k < n; k++) {
        uint32_t pos = (k + n - r->head % n) % n;
        led_rgb16_t c = led_palette16_get(&p->pal, (uint8_t)(pos * 256u / n), 255, LED_PAL_WRAP);
        f[ledring_pixel(g, k)] = scaled(c, fade);
    }
}

static void render_gauge(const ledring_t *r, const ledring_geom_t *g, const ledring_params_t *p,
                         uint32_t now_ms, led_rgb16_t *f)
{
    if (!(r->flags & LEDRING_F_TURN)) return;
    uint32_t fade = ledring_fade(age_of(now_ms, r->turn_ms), ledring_span_ms(p));
    if (!fade) return;
    uint32_t n = g->size;
    for (uint32_t k = 0; k < n; k++) {
        int32_t amount = (int32_t)r->gauge - (int32_t)(k * 256u);
        if (amount <= 0) break;
        if (amount > 256) amount = 256;
        led_rgb16_t c = led_palette16_get(&p->pal, (uint8_t)(k * 255u / (n - 1u)), 255, LED_PAL_CLAMP);
        f[ledring_pixel(g, k)] = scaled(c, ((uint32_t)amount * fade) >> 8);
    }
}

static void render_rainbow(const ledring_t *r, const ledring_geom_t *g, const ledring_params_t *p,
                           uint32_t now_ms, led_rgb16_t *f)
{
    if (!(r->flags & LEDRING_F_TURN)) return;
    uint32_t fade = ledring_fade(age_of(now_ms, r->turn_ms), p->fade_ms);
    if (!fade) return;
    uint32_t v = eff_vel(r, p, now_ms);
    uint32_t bright = 96u + (v * 3u > 160u ? 160u : v * 3u);
    uint32_t n = g->size;
    for (uint32_t k = 0; k < n; k++) {
        uint32_t pos = (k + n - r->head % n) % n;
        led_rgb16_t c = led_hsv16_to_rgb16((uint16_t)(pos * 65536u / n), 65535, 65535);
        f[ledring_pixel(g, k)] = scaled(c, (bright * fade) >> 8);
    }
}

static void render_ambient(const ledring_t *r, const ledring_geom_t *g, const ledring_params_t *p,
                           uint32_t now_ms, void *state, led_rgb16_t *f)
{
    led_fx_params_t fp;
    led_fx_params_default(&fp);
    fp.speed = p->speed;
    fp.intensity = p->intensity;
    fp.palette = &p->pal;
    fp.color[0] = p->pal.e[0];
    fp.color[1] = p->pal.e[8];
    fp.color[2] = p->pal.e[15];
    uint32_t t = now_ms;
    if (!led_fx_is_stateful((led_fx_id_t)p->fx)) t += r->phase * 40u;
    led_segment_t seg = { 0, g->size, 0 };
    led_fx_render((led_fx_id_t)p->fx, &seg, &fp, t, state, f);
}

static void render_ripple(const ledring_t *r, const ledring_geom_t *g, const ledring_params_t *p,
                          uint32_t now_ms, led_rgb16_t *f)
{
    if (!(r->flags & LEDRING_F_PRESS)) return;
    uint32_t age = age_of(now_ms, r->press_ms);
    uint32_t fade = ledring_fade(age, p->flash_ms);
    if (!fade) return;
    uint32_t n = g->size;
    uint32_t reach = n / 2u + 1u;
    uint32_t crest = age * reach * 16u / p->flash_ms;
    led_rgb16_t c = led_palette16_get(&p->pal, (uint8_t)RIPPLE_INDEX, 255, LED_PAL_WRAP);
    for (uint32_t k = 0; k < n; k++) {
        uint32_t d = k <= n - k ? k : n - k;
        uint32_t dq = d * 16u;
        uint32_t off = dq > crest ? dq - crest : crest - dq;
        if (off >= RIPPLE_WIDTH) continue;
        uint32_t w = 256u - off * 256u / RIPPLE_WIDTH;
        uint32_t steps = (uint32_t)r->head + k;
        put_max(&f[ledring_pixel(g, steps)], scaled(c, (w * fade) >> 8));
    }
}

static uint8_t to_pwm(uint16_t v, uint8_t level)
{
    uint32_t s = ((uint32_t)v * level + 32767u) / 65535u;
    return s > 255u ? 255u : (uint8_t)s;
}

void ledring_render(const ledring_t *r, const ledring_geom_t *g, const ledring_params_t *p,
                    uint32_t now_ms, void *fx_state, uint8_t *rgb)
{
    led_rgb16_t f[LEDRING_MAX];
    size_t n = g->size;
    memset(f, 0, sizeof(f));

    switch (p->mode) {
    case LEDRING_MODE_COMET:   render_comet(r, g, p, now_ms, f); break;
    case LEDRING_MODE_WHEEL:   render_wheel(r, g, p, now_ms, f); break;
    case LEDRING_MODE_GAUGE:   render_gauge(r, g, p, now_ms, f); break;
    case LEDRING_MODE_RAINBOW: render_rainbow(r, g, p, now_ms, f); break;
    case LEDRING_MODE_AMBIENT: render_ambient(r, g, p, now_ms, fx_state, f); break;
    default: break;
    }
    if (p->mode != LEDRING_MODE_NONE) render_ripple(r, g, p, now_ms, f);

    for (size_t i = 0; i < n; i++) {
        rgb[3 * i + 0] = to_pwm(f[i].r, p->level);
        rgb[3 * i + 1] = to_pwm(f[i].g, p->level);
        rgb[3 * i + 2] = to_pwm(f[i].b, p->level);
    }
}

bool ledring_active(const ledring_t *r, const ledring_params_t *p, uint32_t now_ms)
{
    if (p->mode == LEDRING_MODE_NONE) return false;
    if (p->mode == LEDRING_MODE_AMBIENT) return true;
    if ((r->flags & LEDRING_F_TURN) && age_of(now_ms, r->turn_ms) < ledring_span_ms(p)) return true;
    if ((r->flags & LEDRING_F_PRESS) && age_of(now_ms, r->press_ms) < p->flash_ms) return true;
    return false;
}

void ledring_expire(ledring_t *r, const ledring_params_t *p, uint32_t now_ms)
{
    if ((r->flags & LEDRING_F_TURN) && age_of(now_ms, r->turn_ms) >= ledring_span_ms(p)) {
        r->flags &= (uint8_t)~LEDRING_F_TURN;
        r->vel = 0;
    }
    if ((r->flags & LEDRING_F_PRESS) && age_of(now_ms, r->press_ms) >= p->flash_ms)
        r->flags &= (uint8_t)~LEDRING_F_PRESS;
}

bool ledring_dark(const ledring_t *r, const ledring_params_t *p, uint32_t now_ms,
                  const uint8_t *rgb, size_t count)
{
    if (ledring_active(r, p, now_ms)) return false;
    for (size_t i = 0; i < 3 * count; i++)
        if (rgb[i]) return false;
    return true;
}

static unsigned luma(uint32_t c)
{
    return (54u * ((c >> 16) & 255u) + 183u * ((c >> 8) & 255u) + 19u * (c & 255u)) >> 8;
}

size_t ledring_theme_stops(const uint32_t *colours, size_t n, uint32_t *out, size_t max)
{
    size_t k = 0;
    for (size_t i = 0; i < n && k < max; i++) {
        uint32_t c = colours[i] & 0xFFFFFFu;
        bool dup = false;
        for (size_t j = 0; j < k; j++)
            if (out[j] == c) dup = true;
        if (luma(c) < LEDRING_LUMA_FLOOR || dup) continue;
        out[k++] = c;
    }
    if (max >= 2) {
        if (k == 0) out[k++] = 0xFFFFFFu;
        if (k == 1) out[k++] = out[0] == 0xFFFFFFu ? 0xFFD080u : 0xFFFFFFu;
    }
    return k;
}

static void from_srgb(led_palette16_t *out, const uint32_t *c, size_t n)
{
    led_gradient_stop_t st[LEDSTRIP_STOPS_MAX];
    for (size_t i = 0; i < n; i++) {
        st[i].pos = (uint8_t)(i * 240u / (n - 1u));
        st[i].r = (uint8_t)(c[i] >> 16);
        st[i].g = (uint8_t)(c[i] >> 8);
        st[i].b = (uint8_t)c[i];
    }
    led_palette16_from_stops(out, st, n, LED_SPACE_OKLAB, LED_HUE_SHORTEST);
}

void ledring_theme_palette(led_palette16_t *out, const uint32_t *colours, size_t n)
{
    uint32_t keep[LEDSTRIP_STOPS_MAX];
    n = ledring_theme_stops(colours, n, keep, LEDSTRIP_STOPS_MAX);
    from_srgb(out, keep, n);
}

int ledring_palette_resolve(led_palette16_t *out, const duneos_ledstrip_trigger_t *t,
                            const uint16_t (*themes)[LEDRING_PAL_WORDS], size_t nthemes)
{
    size_t n = t->pal_arg;
    switch (t->pal_src) {
    case LEDSTRIP_PAL_RAW:
        memcpy(out, t->pal, sizeof(*out));
        return 0;
    case LEDSTRIP_PAL_BUILTIN:
        if (n >= LED_PALETTE_COUNT) return -EINVAL;
        led_palette16_builtin(out, (led_palette_id_t)n);
        return 0;
    case LEDSTRIP_PAL_STOPS:
        if (n < 2 || n > LEDSTRIP_STOPS_MAX) return -EINVAL;
        from_srgb(out, t->stops, n);
        return 0;
    case LEDSTRIP_PAL_THEME:
        if (n >= nthemes) return -EINVAL;
        memcpy(out, themes[n], sizeof(*out));
        return 0;
    default:
        return -EINVAL;
    }
}

int ledring_params_check(const ledring_params_t *p, const ledring_geom_t *g)
{
    if (p->mode >= LEDRING_MODE_COUNT) return -EINVAL;
    if (p->mode != LEDRING_MODE_AMBIENT) return 0;
    if (p->fx >= LED_FX_COUNT) return -EINVAL;
    if (led_fx_state_size((led_fx_id_t)p->fx, g->size) > LEDRING_FX_STATE_MAX) return -EINVAL;
    return 0;
}
