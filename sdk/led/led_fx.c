/* The effect engine: seventeen effects composed from the led_* primitives. */
#include "duneos/led_fx.h"

#include <string.h>

#define MAX_CATCHUP_STEPS 50u

typedef struct {
    uint32_t sim_ms;
    uint32_t rng;
    uint16_t aux0, aux1;
    uint8_t inited;
    uint8_t pad[3];
} hdr_t;

_Static_assert(sizeof(hdr_t) == LED_FX_STATE_HDR_BYTES, "LED_FX_STATE_HDR_BYTES is the state header");

typedef struct {
    const led_segment_t *seg;
    const led_fx_params_t *p;
    uint32_t now;
    void *state;
    led_rgb16_t *frame;
    uint32_t len;
} ctx_t;

static led_rgb16_t *px(const ctx_t *c, uint32_t i)
{
    uint32_t k = c->seg->reverse ? c->len - 1u - i : i;
    return &c->frame[c->seg->start + k];
}

static const led_rgb16_t black = { 0, 0, 0 };

#ifdef LED_FX_SUBSET
static void fill(const ctx_t *c, led_rgb16_t col)
{
    for (uint32_t i = 0; i < c->len; i++) *px(c, i) = col;
}
#define FILL(c, col) fill(c, col)
#else
#define FILL(c, col) for (uint32_t i = 0; i < (c)->len; i++) *px(c, i) = (col)
#endif

static led_rgb16_t scale_rgb(led_rgb16_t c, uint16_t s)
{
    c.r = led_scale16(c.r, s);
    c.g = led_scale16(c.g, s);
    c.b = led_scale16(c.b, s);
    return c;
}

static uint16_t phase16(uint32_t now, uint32_t period)
{
#ifdef LED_FX_SUBSET
    return (uint16_t)(((now % period) * 65536u) / period);   /* period <= 8000 ms: no 64-bit */
#else
    return (uint16_t)(((uint64_t)(now % period) * 65536u) / period);
#endif
}

/* 0 at phase 0 (trough), 65535 at half a period (peak). */
static uint16_t breath16(uint16_t phase)
{
#ifdef LED_FX_SUBSET
    /* Smoothstep over a triangle: the shape of the sine without its table and its code. */
    uint32_t t = phase < 32768u ? (uint32_t)phase * 2u : (65535u - phase) * 2u;
    uint32_t s = (t * t) >> 16;
    return (uint16_t)((s * (3u * 65536u - 2u * t)) >> 16);
#else
    return (uint16_t)((int32_t)led_sin16((uint16_t)(phase - 16384u)) + 32768);
#endif
}

/* ----- period, params, state sizes --------------------------------------- */

uint32_t led_fx_period_ms(led_fx_id_t fx, uint8_t speed)
{
    uint32_t inv = 255u - speed;
    uint32_t base = 250u + (7750u * inv * inv) / 65025u;
#ifdef LED_FX_SUBSET
    return fx == LED_FX_BREATHE ? base : 0u;
#else
    switch (fx) {
    case LED_FX_RAINBOW:
    case LED_FX_RAINBOW_CYCLE:
    case LED_FX_PALETTE_FLOW:
        return base * 4u;
    case LED_FX_BREATHE:
    case LED_FX_BLINK:
    case LED_FX_WIPE:
    case LED_FX_THEATER_CHASE:
    case LED_FX_SCANNER:
    case LED_FX_COMET:
    case LED_FX_METEOR:
        return base;
    default:
        return 0;
    }
#endif
}

int led_fx_is_stateful(led_fx_id_t fx)
{
    return fx == LED_FX_TWINKLE || fx == LED_FX_SPARKLE || fx == LED_FX_FIRE ||
           fx == LED_FX_METEOR || fx == LED_FX_LEVEL;
}

size_t led_fx_state_size(led_fx_id_t fx, uint16_t len)
{
    size_t data = 0;
    switch (fx) {
    case LED_FX_TWINKLE: data = 2u * len; break;
    case LED_FX_SPARKLE:
    case LED_FX_FIRE:
    case LED_FX_METEOR:  data = len; break;
    case LED_FX_LEVEL:   break;
    default: return 0;
    }
    return (sizeof(hdr_t) + data + 3u) & ~(size_t)3u;
}

void led_fx_reset(led_fx_id_t fx, void *state, uint16_t len)
{
    size_t n = led_fx_state_size(fx, len);
    if (state && n) memset(state, 0, n);
}

void led_fx_params_default(led_fx_params_t *p)
{
    memset(p, 0, sizeof(*p));
    p->speed = 128;
    p->intensity = 128;
    p->ncolors = 2;
    p->color[0].r = p->color[0].g = p->color[0].b = 65535;
    p->space = LED_SPACE_OKLAB;
    p->dir = LED_HUE_SHORTEST;
    p->seed = 1;
}

/* ----- fixed-step clock of the stateful effects -------------------------- */

typedef struct {
    unsigned steps;
    uint32_t t0;     /* the clock before the first step */
    int fresh;
} adv_t;

static adv_t advance(hdr_t *h, uint32_t now, uint32_t seed)
{
    adv_t a = { 0, now, 0 };
    if (!h->inited || (int32_t)(now - h->sim_ms) < 0) {
        led_rng_t r;
        led_rng_seed(&r, seed);
        h->inited = 1;
        h->sim_ms = now;
        h->aux0 = h->aux1 = 0;
        h->rng = r.s;
        a.fresh = 1;
        return a;
    }
    uint32_t n = (now - h->sim_ms) / LED_FX_STEP_MS;
    if (n > MAX_CATCHUP_STEPS) {
        n = MAX_CATCHUP_STEPS;
        h->sim_ms = now - n * LED_FX_STEP_MS;
    }
    a.t0 = h->sim_ms;
    a.steps = n;
    h->sim_ms += n * LED_FX_STEP_MS;
    return a;
}

static uint32_t pick(led_rng_t *r, uint32_t len)
{
    return ((uint32_t)led_random16(r) * len) >> 16;
}

/* ----- stateless effects -------------------------------------------------- */

static void fx_solid(const ctx_t *c)
{
    FILL(c, c->p->color[0]);
}

static void fx_breathe(const ctx_t *c)
{
    uint32_t period = led_fx_period_ms(LED_FX_BREATHE, c->p->speed);
    uint32_t floor16 = 65535u - (uint32_t)c->p->intensity * 257u;
    uint32_t b = floor16 + (((uint32_t)breath16(phase16(c->now, period)) * (65535u - floor16)) >> 16);
    led_rgb16_t col = scale_rgb(c->p->color[0], (uint16_t)b);
    FILL(c, col);
}

static void fx_blink(const ctx_t *c)
{
    uint32_t period = led_fx_period_ms(LED_FX_BLINK, c->p->speed);
    uint32_t on = (uint32_t)(((uint64_t)period * c->p->intensity) / 255u);
    led_rgb16_t col = (c->now % period) < on ? c->p->color[0] : c->p->color[1];
    for (uint32_t i = 0; i < c->len; i++) *px(c, i) = col;
}

static void fx_rainbow(const ctx_t *c)
{
    uint32_t period = led_fx_period_ms(LED_FX_RAINBOW, c->p->speed);
    led_rgb16_t col = led_hsv16_to_rgb16(phase16(c->now, period), (uint16_t)(c->p->intensity * 257u), 65535);
    for (uint32_t i = 0; i < c->len; i++) *px(c, i) = col;
}

static void fx_rainbow_cycle(const ctx_t *c)
{
    uint32_t period = led_fx_period_ms(LED_FX_RAINBOW_CYCLE, c->p->speed);
    uint16_t base = phase16(c->now, period);
    uint16_t delta = (uint16_t)((65536u * (1u + (c->p->intensity >> 6))) / c->len);
    for (uint32_t i = 0; i < c->len; i++)
        *px(c, i) = led_hsv16_to_rgb16((uint16_t)(base + i * delta), 65535, 65535);
}

static void fx_wipe(const ctx_t *c)
{
    uint32_t period = led_fx_period_ms(LED_FX_WIPE, c->p->speed);
    uint32_t filled = (uint32_t)(((uint64_t)(c->now % period) * c->len) / period);
    for (uint32_t i = 0; i < c->len; i++) *px(c, i) = i < filled ? c->p->color[0] : c->p->color[1];
}

static void fx_theater_chase(const ctx_t *c)
{
    uint32_t period = led_fx_period_ms(LED_FX_THEATER_CHASE, c->p->speed);
    uint32_t step = (uint32_t)(((uint64_t)(c->now % period) * 3u) / period);
    for (uint32_t i = 0; i < c->len; i++) *px(c, i) = ((i + step) % 3u) == 0 ? c->p->color[0] : c->p->color[1];
}

static uint32_t head_pos(uint32_t len, uint32_t t, uint32_t period)
{
    return (uint32_t)(((uint64_t)(t % period) * len) / period);
}

static void fx_scanner(const ctx_t *c)
{
    uint32_t period = led_fx_period_ms(LED_FX_SCANNER, c->p->speed);
    uint32_t last = c->len - 1u;
    uint32_t x = (uint32_t)(((uint64_t)(c->now % period) * 2u * last) / period);
    uint32_t pos = x <= last ? x : 2u * last - x;
    uint32_t tail = 2u + (c->p->intensity >> 5);
    for (uint32_t i = 0; i < c->len; i++) {
        uint32_t d = i > pos ? i - pos : pos - i;
        uint32_t lum = d >= tail ? 0u : 65535u - (d * 65535u) / tail;
        *px(c, i) = led_blend_rgb16(c->p->color[1], c->p->color[0], (uint16_t)lum);
    }
}

static void fx_comet(const ctx_t *c)
{
    uint32_t period = led_fx_period_ms(LED_FX_COMET, c->p->speed);
    uint32_t pos = head_pos(c->len, c->now, period);
    uint32_t tail = 2u + (c->len * c->p->intensity) / 510u;
    for (uint32_t i = 0; i < c->len; i++) {
        uint32_t d = (pos + c->len - i) % c->len;
        uint32_t lum = d >= tail ? 0u : 65535u - (d * 65535u) / tail;
        *px(c, i) = led_blend_rgb16(c->p->color[1], c->p->color[0], (uint16_t)lum);
    }
}

static void fx_gradient(const ctx_t *c)
{
    uint8_t n = c->p->ncolors < 2 ? 2 : (c->p->ncolors > 3 ? 3 : c->p->ncolors);
    led_rgb16_t *out = &c->frame[c->seg->start];
    led_fill_gradient_offset(out, c->len, c->p->color, n, c->p->space, c->p->dir, c->p->arg);
    if (c->seg->reverse) {
        for (uint32_t i = 0; i < c->len / 2u; i++) {
            led_rgb16_t t = out[i];
            out[i] = out[c->len - 1u - i];
            out[c->len - 1u - i] = t;
        }
    }
}

static void fx_palette_flow(const ctx_t *c)
{
    uint32_t period = led_fx_period_ms(LED_FX_PALETTE_FLOW, c->p->speed);
    uint16_t flow = phase16(c->now, period);
    for (uint32_t i = 0; i < c->len; i++) {
        uint16_t idx = (uint16_t)((((uint64_t)i * 65536u) / c->len) + flow);
        *px(c, i) = c->p->palette ? led_palette16_get16(c->p->palette, idx, 255, LED_PAL_WRAP)
                                  : led_hsv16_to_rgb16(idx, 65535, 65535);
    }
}

static void fx_status(const ctx_t *c)
{
#ifdef LED_FX_SUBSET
    /* The status colours are 0, 255 and one amber green: linear values of led_tab_srgb_lin16,
     * so the 512-byte table stays out of an app that uses nothing else of it. */
    static const led_rgb16_t k_col[5] = { { 0, 0, 0 }, { 0, 65535, 0 }, { 0, 0, 65535 }, { 65535, 28452, 0 },
                                          { 65535, 0, 0 } };
    led_rgb16_t col = c->p->arg < 5u ? k_col[c->p->arg] : black;
#else
    led_rgb16_t col;
    led_rgb8_t s8;
    switch ((led_status_t)c->p->arg) {
    case LED_STATUS_OK:    s8 = (led_rgb8_t){ 0, 255, 0 };   break;
    case LED_STATUS_BUSY:  s8 = (led_rgb8_t){ 0, 0, 255 };   break;
    case LED_STATUS_WARN:  s8 = (led_rgb8_t){ 255, 176, 0 }; break;
    case LED_STATUS_ERROR: s8 = (led_rgb8_t){ 255, 0, 0 };   break;
    default:               s8 = (led_rgb8_t){ 0, 0, 0 };     break;
    }
    col = led_rgb8_to_rgb16(s8);
#endif
    if (c->p->flags & LED_FX_COLOR_OVERRIDE) col = c->p->color[0];

    led_rgb16_t out = black;
    switch ((led_status_t)c->p->arg) {
    case LED_STATUS_OK:    out = col; break;
    case LED_STATUS_BUSY:  out = scale_rgb(col, breath16(phase16(c->now, 2000u))); break;
    case LED_STATUS_WARN:  out = (c->now % 1000u) < 500u ? col : black; break;
    case LED_STATUS_ERROR: out = (c->now % 500u) < 250u ? col : black; break;
    default: break;
    }
    FILL(c, out);
}

/* ----- stateful effects --------------------------------------------------- */

static uint8_t *data_of(void *state)
{
    return (uint8_t *)state + sizeof(hdr_t);
}

static void fx_twinkle(const ctx_t *c)
{
    hdr_t *h = c->state;
    uint8_t *lvl = data_of(h), *hue = lvl + c->len;
    adv_t a = advance(h, c->now, c->p->seed);
    if (a.fresh) memset(lvl, 0, 2u * c->len);
    led_rng_t r = { h->rng };
    uint32_t decay = 4u + (c->p->speed >> 4);
    uint32_t target = (c->len * c->p->intensity + 254u) / 255u;
    for (unsigned k = 0; k < a.steps; k++) {
        uint32_t lit = 0;
        for (uint32_t i = 0; i < c->len; i++) {
            if (lvl[i]) lvl[i] = led_qsub8(lvl[i], (uint8_t)decay);
            if (lvl[i]) lit++;
        }
        uint32_t budget = c->len / 8u + 1u;
        while (lit < target && budget--) {
            for (int tries = 0; tries < 4; tries++) {
                uint32_t i = pick(&r, c->len);
                if (!lvl[i]) {
                    lvl[i] = 255;
                    hue[i] = led_random8(&r);
                    lit++;
                    break;
                }
            }
        }
    }
    h->rng = r.s;
    for (uint32_t i = 0; i < c->len; i++) {
        if (!lvl[i]) {
            *px(c, i) = c->p->color[1];
            continue;
        }
        led_rgb16_t col = c->p->palette ? led_palette16_get(c->p->palette, hue[i], 255, LED_PAL_WRAP)
                                        : c->p->color[0];
        *px(c, i) = led_blend_rgb16(c->p->color[1], col, (uint16_t)(lvl[i] * 257u));
    }
}

static void fx_sparkle(const ctx_t *c)
{
    hdr_t *h = c->state;
    uint8_t *life = data_of(h);
    adv_t a = advance(h, c->now, c->p->seed);
    if (a.fresh) memset(life, 0, c->len);
    led_rng_t r = { h->rng };
    uint32_t target = (c->len * c->p->intensity + 1019u) / 1020u;   /* a quarter of the strip at most */
    for (unsigned k = 0; k < a.steps; k++) {
        uint32_t lit = 0;
        for (uint32_t i = 0; i < c->len; i++) {
            if (life[i]) life[i]--;
            if (life[i]) lit++;
        }
        uint32_t budget = c->len;
        while (lit < target && budget--) {
            uint32_t i = pick(&r, c->len);
            if (!life[i]) {
                life[i] = 3;
                lit++;
            }
        }
    }
    h->rng = r.s;
    for (uint32_t i = 0; i < c->len; i++) *px(c, i) = life[i] ? c->p->color[0] : c->p->color[1];
}

led_rgb16_t led_fx_heat_color(uint8_t heat)
{
    const led_gradient_stop_t *stops;
    size_t n = led_palette_builtin_stops(LED_PALETTE_HEAT, &stops);
    return led_gradient_sample(stops, n, heat, LED_SPACE_LINEAR, LED_HUE_SHORTEST);
}

static void fx_fire(const ctx_t *c)
{
    hdr_t *h = c->state;
    uint8_t *heat = data_of(h);
    adv_t a = advance(h, c->now, c->p->seed);
    if (a.fresh) memset(heat, 0, c->len);
    led_rng_t r = { h->rng };
    uint32_t cooling = 80u - (c->p->speed / 5u);
    uint32_t cool_max = (cooling * 10u) / c->len + 3u;
    uint8_t sparking = (uint8_t)(40u + c->p->intensity / 2u);
    uint32_t spark_rows = c->len < 7u ? c->len : 7u;
    for (unsigned k = 0; k < a.steps; k++) {
        for (uint32_t i = 0; i < c->len; i++)
            heat[i] = led_qsub8(heat[i], led_random8_range(&r, 0, (uint8_t)(cool_max > 255u ? 255u : cool_max)));
        for (uint32_t i = c->len - 1u; i >= 2u && i < c->len; i--)
            heat[i] = (uint8_t)(((unsigned)heat[i - 1] + 2u * heat[i - 2]) / 3u);
        if (led_random8(&r) < sparking) {
            uint32_t y = pick(&r, spark_rows);
            heat[y] = led_qadd8(heat[y], led_random8_range(&r, 160, 255));
        }
    }
    h->rng = r.s;
    for (uint32_t i = 0; i < c->len; i++) *px(c, i) = led_fx_heat_color(heat[i]);
}

static void fx_meteor(const ctx_t *c)
{
    hdr_t *h = c->state;
    uint8_t *trail = data_of(h);
    uint32_t period = led_fx_period_ms(LED_FX_METEOR, c->p->speed);
    adv_t a = advance(h, c->now, c->p->seed);
    if (a.fresh) {
        memset(trail, 0, c->len);
        h->aux0 = 0xFFFFu;
    }
    led_rng_t r = { h->rng };
    unsigned fade = 220u - (c->p->intensity * 3u) / 4u;
    for (unsigned k = 0; k < a.steps; k++) {
        uint32_t t = a.t0 + (k + 1u) * LED_FX_STEP_MS;
        for (uint32_t i = 0; i < c->len; i++)
            if (led_random8(&r) & 1u) trail[i] = led_scale8(trail[i], (uint8_t)(255u - fade));
        uint32_t pos = head_pos(c->len, t, period);
        if (h->aux0 != 0xFFFFu && pos > h->aux0)
            for (uint32_t q = (uint32_t)h->aux0 + 1u; q <= pos; q++) trail[q] = 255;
        trail[pos] = 255;
        h->aux0 = (uint16_t)pos;
    }
    h->rng = r.s;
    uint32_t head = head_pos(c->len, c->now, period);
    for (uint32_t i = 0; i < c->len; i++) {
        uint16_t lum = i == head ? 65535u : (uint16_t)(trail[i] * 257u);
        *px(c, i) = led_blend_rgb16(c->p->color[1], c->p->color[0], lum);
    }
}

#ifdef LED_FX_SUBSET
static uint16_t lerp_q8(uint16_t a, uint16_t b, int32_t f8)
{
    return (uint16_t)((int32_t)a + ((((int32_t)b - (int32_t)a) * f8) >> 8));
}

/* The palette read of led_palette16_get16(LED_PAL_CLAMP) without its blend and brightness code. */
static led_rgb16_t level_colour(const led_palette16_t *pal, uint32_t pos16)
{
    unsigned i = pos16 >> 12, j = i == 15u ? 15u : i + 1u;
    int32_t f8 = (int32_t)((pos16 >> 4) & 0xFFu);
    return (led_rgb16_t){ lerp_q8(pal->e[i].r, pal->e[j].r, f8), lerp_q8(pal->e[i].g, pal->e[j].g, f8),
                          lerp_q8(pal->e[i].b, pal->e[j].b, f8) };
}
#endif

#define LEVEL_HOLD_MS 500u
#define LEVEL_FALL_PER_MS 40u

static void fx_level(const ctx_t *c)
{
    hdr_t *h = c->state;
    uint32_t value = c->p->arg;
    if (!h->inited || (int32_t)(c->now - h->sim_ms) < 0) {
        h->inited = 1;
        h->aux0 = (uint16_t)value;
        h->sim_ms = c->now;
    }
    uint32_t peak = h->aux0;
    uint32_t held = c->now - h->sim_ms;
    if (held > LEVEL_HOLD_MS) {
        uint32_t fall = (held - LEVEL_HOLD_MS) * LEVEL_FALL_PER_MS;
        peak = peak > fall ? peak - fall : 0u;
    }
    if (value >= peak) {
        peak = value;
        h->aux0 = (uint16_t)value;
        h->sim_ms = c->now;
    }

#ifdef LED_FX_SUBSET
    uint32_t scaled = value * c->len;   /* both factors are 16-bit: the product fits 32 bits */
    uint32_t whole = scaled >> 16;
    uint16_t frac = (uint16_t)(scaled & 0xFFFFu);
    uint32_t marker = (peak * c->len) >> 16;
#else
    uint64_t scaled = (uint64_t)value * c->len;
    uint32_t whole = (uint32_t)(scaled >> 16);
    uint16_t frac = (uint16_t)(scaled & 0xFFFFu);
    uint32_t marker = (uint32_t)(((uint64_t)peak * c->len) >> 16);
#endif
    if (marker >= c->len) marker = c->len - 1u;
    for (uint32_t i = 0; i < c->len; i++) {
#ifdef LED_FX_SUBSET
        led_rgb16_t col = c->p->palette ? level_colour(c->p->palette, (i * 65536u) / c->len)
                                        : c->p->color[0];
#else
        led_rgb16_t col = c->p->palette
            ? led_palette16_get16(c->p->palette, (uint16_t)(((uint64_t)i * 65536u) / c->len), 255, LED_PAL_CLAMP)
            : c->p->color[0];
#endif
        led_rgb16_t out = black;
        if (i < whole) out = col;
        else if (i == whole) out = scale_rgb(col, frac);
        if (i == marker && marker > whole && peak > 0) out = c->p->color[1];
        *px(c, i) = out;
    }
}

/* An app that names a subset (see led_fx.h) links only those effects: the others are no longer
 * referenced, so --gc-sections drops them. Without LED_FX_SUBSET every effect is dispatched. */
#ifdef LED_FX_SUBSET
#define FX_CASE(id, fn) case id: if ((LED_FX_SUBSET >> (id)) & 1u) fn(&c); break;
#else
#define FX_CASE(id, fn) case id: fn(&c); break;
#endif

void led_fx_render(led_fx_id_t fx, const led_segment_t *seg, const led_fx_params_t *p,
                   uint32_t now_ms, void *state, led_rgb16_t *frame)
{
    if (!seg || seg->len == 0 || fx >= LED_FX_COUNT) return;
    ctx_t c = { seg, p, now_ms, state, frame, seg->len };
    switch (fx) {
    FX_CASE(LED_FX_SOLID,         fx_solid)
    FX_CASE(LED_FX_BREATHE,       fx_breathe)
    FX_CASE(LED_FX_BLINK,         fx_blink)
    FX_CASE(LED_FX_RAINBOW,       fx_rainbow)
    FX_CASE(LED_FX_RAINBOW_CYCLE, fx_rainbow_cycle)
    FX_CASE(LED_FX_WIPE,          fx_wipe)
    FX_CASE(LED_FX_THEATER_CHASE, fx_theater_chase)
    FX_CASE(LED_FX_SCANNER,       fx_scanner)
    FX_CASE(LED_FX_COMET,         fx_comet)
    FX_CASE(LED_FX_TWINKLE,       fx_twinkle)
    FX_CASE(LED_FX_SPARKLE,       fx_sparkle)
    FX_CASE(LED_FX_FIRE,          fx_fire)
    FX_CASE(LED_FX_METEOR,        fx_meteor)
    FX_CASE(LED_FX_GRADIENT,      fx_gradient)
    FX_CASE(LED_FX_PALETTE_FLOW,  fx_palette_flow)
    FX_CASE(LED_FX_LEVEL,         fx_level)
    FX_CASE(LED_FX_STATUS,        fx_status)
    default: break;
    }
}
