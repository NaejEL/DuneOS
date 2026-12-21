/* Mixing in a colour space, gradients and palettes. */
#include "duneos/led.h"

/* A colour prepared for interpolation in one space. */
typedef struct {
    int32_t c0, c1, c2;
    uint16_t h;
    uint8_t has_hue;
} prep_t;

#define CHROMA_FLOOR 400   /* Q16 OKLCh chroma under which a colour has no usable hue */

static prep_t prep(led_rgb16_t c, led_space_t space)
{
    prep_t p = { 0, 0, 0, 0, 0 };
    switch (space) {
    case LED_SPACE_SRGB: {
        led_rgb8_t s = led_rgb16_to_rgb8(c);
        p.c0 = s.r * 257; p.c1 = s.g * 257; p.c2 = s.b * 257;
        break;
    }
    case LED_SPACE_OKLAB: {
        led_oklab_t l = led_rgb16_to_oklab(c);
        p.c0 = l.l; p.c1 = l.a; p.c2 = l.b;
        break;
    }
    case LED_SPACE_OKLCH: {
        led_oklch_t l = led_oklab_to_oklch(led_rgb16_to_oklab(c));
        p.c0 = l.l; p.c1 = l.c; p.h = l.h;
        p.has_hue = l.c > CHROMA_FLOOR;
        break;
    }
    case LED_SPACE_HSV: {
        led_hsv16_t v = led_rgb16_to_hsv16(c);
        p.c0 = v.s; p.c1 = v.v; p.h = v.h;
        p.has_hue = v.s > 0 && v.v > 0;
        break;
    }
    case LED_SPACE_LINEAR:
    default:
        p.c0 = c.r; p.c1 = c.g; p.c2 = c.b;
        break;
    }
    return p;
}

static int32_t lerp32(int32_t a, int32_t b, uint16_t f)
{
    int64_t num = ((int64_t)b - a) * f;
    int64_t q = (num >= 0 ? num + 32767 : num - 32767) / 65535;
    return (int32_t)(a + q);
}

static led_rgb16_t finish(const prep_t *p, led_space_t space)
{
    led_rgb16_t o;
    switch (space) {
    case LED_SPACE_SRGB: {
        led_rgb8_t s = { (uint8_t)((p->c0 + 128) / 257), (uint8_t)((p->c1 + 128) / 257),
                         (uint8_t)((p->c2 + 128) / 257) };
        return led_rgb8_to_rgb16(s);
    }
    case LED_SPACE_OKLAB: {
        led_oklab_t l = { p->c0, p->c1, p->c2 };
        return led_oklab_to_rgb16(l);
    }
    case LED_SPACE_OKLCH: {
        led_oklch_t l = { p->c0, p->c1, p->h };
        return led_oklab_to_rgb16(led_oklch_to_oklab(l));
    }
    case LED_SPACE_HSV:
        return led_hsv16_to_rgb16_spectrum(p->h, (uint16_t)p->c0, (uint16_t)p->c1);
    case LED_SPACE_LINEAR:
    default:
        o.r = (uint16_t)p->c0; o.g = (uint16_t)p->c1; o.b = (uint16_t)p->c2;
        return o;
    }
}

uint16_t led_hue_lerp16(uint16_t h0, uint16_t h1, uint16_t f16, led_hue_dir_t dir)
{
    uint32_t fwd = (uint16_t)(h1 - h0);          /* arc going up from h0 to h1 */
    uint32_t back = (65536u - fwd) & 0xFFFFu;    /* arc going down */
    int up;
    uint32_t len;
    switch (dir) {
    case LED_HUE_LONGEST:  up = fwd > 32768u; break;
    case LED_HUE_FORWARD:  up = 1; break;
    case LED_HUE_BACKWARD: up = 0; break;
    case LED_HUE_SHORTEST:
    default:               up = fwd <= 32768u; break;
    }
    len = up ? fwd : back;
    uint32_t step = (uint32_t)(((uint64_t)len * f16 + 32767u) / 65535u);
    return (uint16_t)(up ? (uint32_t)h0 + step : (uint32_t)h0 - step);
}

static led_rgb16_t mix_prepared(const prep_t *a, const prep_t *b, uint16_t f, led_space_t space,
                                led_hue_dir_t dir)
{
    prep_t o;
    o.c0 = lerp32(a->c0, b->c0, f);
    o.c1 = lerp32(a->c1, b->c1, f);
    o.c2 = lerp32(a->c2, b->c2, f);
    o.has_hue = 1;
    if (space == LED_SPACE_OKLCH || space == LED_SPACE_HSV) {
        uint16_t ha = a->h, hb = b->h;
        if (!a->has_hue) ha = hb;
        if (!b->has_hue) hb = ha;
        o.h = led_hue_lerp16(ha, hb, f, dir);
    } else {
        o.h = 0;
    }
    return finish(&o, space);
}

led_rgb16_t led_mix(led_rgb16_t a, led_rgb16_t b, uint16_t f16, led_space_t space, led_hue_dir_t dir)
{
    if (f16 == 0) return a;
    if (f16 == 65535) return b;
    prep_t pa = prep(a, space), pb = prep(b, space);
    return mix_prepared(&pa, &pb, f16, space, dir);
}

/* ----- gradients ---------------------------------------------------------- */

static void fill_one(led_rgb16_t *out, size_t n, const led_rgb16_t *stops, uint8_t nstops,
                     led_space_t space, led_hue_dir_t dir, uint32_t offset256)
{
    if (n == 0 || nstops == 0) return;
    if (nstops > LED_GRADIENT_MAX_STOPS) nstops = LED_GRADIENT_MAX_STOPS;
    if (n == 1 || nstops == 1) {
        for (size_t i = 0; i < n; i++) out[i] = stops[0];
        return;
    }
    prep_t pr[LED_GRADIENT_MAX_STOPS];
    for (uint8_t k = 0; k < nstops; k++) pr[k] = prep(stops[k], space);

    uint64_t span = (uint64_t)(n - 1) * 256u;
    uint64_t period = (uint64_t)n * 256u;
    unsigned segs = (unsigned)nstops - 1u;
    uint64_t off = offset256 % period;
    for (size_t i = 0; i < n; i++) {
        uint64_t p = ((uint64_t)i * 256u + off) % period;
        if (p >= span) {
            out[i] = stops[nstops - 1];
            continue;
        }
        uint64_t pos16 = (p * segs * 65536u) / span;
        unsigned seg = (unsigned)(pos16 >> 16);
        uint16_t f = (uint16_t)(pos16 & 0xFFFFu);
        out[i] = f == 0 ? stops[seg] : mix_prepared(&pr[seg], &pr[seg + 1], f, space, dir);
    }
}

void led_fill_gradient(led_rgb16_t *out, size_t n, const led_rgb16_t *stops, uint8_t nstops,
                       led_space_t space, led_hue_dir_t dir)
{
    fill_one(out, n, stops, nstops, space, dir, 0);
}

void led_fill_gradient_offset(led_rgb16_t *out, size_t n, const led_rgb16_t *stops, uint8_t nstops,
                              led_space_t space, led_hue_dir_t dir, uint32_t offset256)
{
    fill_one(out, n, stops, nstops, space, dir, offset256);
}

void led_fill_rainbow(led_rgb16_t *out, size_t n, uint16_t start_hue, uint16_t delta_hue)
{
    uint16_t h = start_hue;
    for (size_t i = 0; i < n; i++) {
        out[i] = led_hsv16_to_rgb16(h, 65535, 65535);
        h = (uint16_t)(h + delta_hue);
    }
}

/* ----- palettes ----------------------------------------------------------- */

static led_rgb16_t stop_color(const led_gradient_stop_t *s)
{
    led_rgb8_t c = { s->r, s->g, s->b };
    return led_rgb8_to_rgb16(c);
}

static led_rgb16_t sample_stops(const led_gradient_stop_t *stops, size_t n, unsigned pos,
                                led_space_t space, led_hue_dir_t dir)
{
    if (n == 0) {
        led_rgb16_t black = { 0, 0, 0 };
        return black;
    }
    if (pos < stops[0].pos) return stop_color(&stops[0]);
    for (size_t i = 0; i + 1 < n; i++) {
        unsigned p0 = stops[i].pos, p1 = stops[i + 1].pos;
        if (pos >= p0 && pos < p1) {
            if (pos == p0) return stop_color(&stops[i]);
            uint16_t f = (uint16_t)(((uint32_t)(pos - p0) * 65535u + (p1 - p0) / 2u) / (p1 - p0));
            return led_mix(stop_color(&stops[i]), stop_color(&stops[i + 1]), f, space, dir);
        }
    }
    return stop_color(&stops[n - 1]);
}

led_rgb16_t led_gradient_sample(const led_gradient_stop_t *stops, size_t n, uint8_t pos,
                                led_space_t space, led_hue_dir_t dir)
{
    return sample_stops(stops, n, pos, space, dir);
}

void led_palette16_from_stops(led_palette16_t *out, const led_gradient_stop_t *stops, size_t n,
                              led_space_t space, led_hue_dir_t dir)
{
    for (unsigned k = 0; k < 16; k++) out->e[k] = sample_stops(stops, n, k * 16u, space, dir);
}

void led_palette256_from_stops(led_rgb16_t out[256], const led_gradient_stop_t *stops, size_t n,
                               led_space_t space, led_hue_dir_t dir)
{
    for (unsigned i = 0; i < 256; i++) out[i] = sample_stops(stops, n, i, space, dir);
}

static led_rgb16_t bright(led_rgb16_t c, uint8_t brightness)
{
    if (brightness == 255) return c;
    c.r = led_scale16by8(c.r, brightness);
    c.g = led_scale16by8(c.g, brightness);
    c.b = led_scale16by8(c.b, brightness);
    return c;
}

led_rgb16_t led_palette16_get16(const led_palette16_t *pal, uint16_t index16, uint8_t brightness,
                                uint8_t flags)
{
    unsigned i = index16 >> 12;
    uint16_t f = (uint16_t)((index16 & 0x0FFFu) << 4);
    unsigned j = (i + 1u) & 15u;
    if (flags & LED_PAL_CLAMP) j = i == 15 ? 15 : i + 1;
    led_rgb16_t c = pal->e[i];
    if (!(flags & LED_PAL_NOBLEND) && f != 0 && j != i) {
        c.r = led_lerp16(pal->e[i].r, pal->e[j].r, f);
        c.g = led_lerp16(pal->e[i].g, pal->e[j].g, f);
        c.b = led_lerp16(pal->e[i].b, pal->e[j].b, f);
    }
    return bright(c, brightness);
}

led_rgb16_t led_palette16_get(const led_palette16_t *pal, uint8_t index, uint8_t brightness,
                              uint8_t flags)
{
    return led_palette16_get16(pal, (uint16_t)((unsigned)index << 8), brightness, flags);
}

led_rgb16_t led_palette256_get(const led_rgb16_t tab[256], uint8_t index, uint8_t brightness)
{
    return bright(tab[index], brightness);
}

/* ----- built-in palettes --------------------------------------------------
 * Rainbow, party, ocean, forest, cloud, lava and heat follow the colour lists of
 * FastLED's palettes of the same names (MIT, lib/ledfx/NOTICE.md), condensed to
 * the stops that carry the shape. Dune and aurora are original. */

static const led_gradient_stop_t pal_rainbow[] = {
    { 0, 255, 0, 0 }, { 43, 171, 171, 0 }, { 85, 0, 255, 0 }, { 128, 0, 171, 85 },
    { 170, 0, 0, 255 }, { 213, 171, 0, 85 }, { 255, 213, 0, 43 },
};
static const led_gradient_stop_t pal_party[] = {
    { 0, 85, 0, 171 }, { 48, 229, 0, 27 }, { 96, 171, 85, 0 }, { 128, 171, 171, 0 },
    { 176, 242, 0, 14 }, { 208, 95, 0, 161 }, { 240, 0, 7, 249 },
};
static const led_gradient_stop_t pal_ocean[] = {
    { 0, 25, 25, 112 }, { 48, 0, 0, 128 }, { 80, 0, 0, 205 }, { 96, 46, 139, 87 },
    { 144, 0, 0, 255 }, { 192, 127, 255, 212 }, { 224, 0, 255, 255 }, { 240, 135, 206, 250 },
};
static const led_gradient_stop_t pal_forest[] = {
    { 0, 0, 100, 0 }, { 32, 85, 107, 47 }, { 64, 0, 128, 0 }, { 96, 107, 142, 35 },
    { 144, 102, 205, 170 }, { 176, 154, 205, 50 }, { 208, 124, 252, 0 }, { 240, 34, 139, 34 },
};
static const led_gradient_stop_t pal_cloud[] = {
    { 0, 0, 0, 255 }, { 16, 0, 0, 139 }, { 112, 0, 0, 139 }, { 128, 0, 0, 255 },
    { 160, 135, 206, 235 }, { 192, 173, 216, 230 }, { 208, 255, 255, 255 }, { 240, 135, 206, 235 },
};
static const led_gradient_stop_t pal_lava[] = {
    { 0, 0, 0, 0 }, { 16, 128, 0, 0 }, { 48, 128, 0, 0 }, { 80, 139, 0, 0 },
    { 144, 255, 0, 0 }, { 160, 255, 165, 0 }, { 176, 255, 255, 255 }, { 208, 255, 0, 0 },
};
static const led_gradient_stop_t pal_heat[] = {
    { 0, 0, 0, 0 }, { 80, 255, 0, 0 }, { 160, 255, 255, 0 }, { 255, 255, 255, 255 },
};
static const led_gradient_stop_t pal_dune[] = {
    { 0, 242, 205, 143 }, { 64, 232, 135, 40 }, { 128, 168, 56, 30 }, { 192, 92, 36, 96 },
    { 255, 18, 22, 64 },
};
static const led_gradient_stop_t pal_aurora[] = {
    { 0, 0, 40, 30 }, { 70, 0, 200, 110 }, { 140, 30, 120, 200 }, { 200, 150, 40, 210 },
    { 255, 0, 40, 30 },
};

#define COUNT_OF(a) (sizeof(a) / sizeof((a)[0]))

size_t led_palette_builtin_stops(led_palette_id_t id, const led_gradient_stop_t **stops)
{
    const led_gradient_stop_t *s = 0;
    size_t n = 0;
    switch (id) {
    case LED_PALETTE_RAINBOW: s = pal_rainbow; n = COUNT_OF(pal_rainbow); break;
    case LED_PALETTE_PARTY:   s = pal_party;   n = COUNT_OF(pal_party);   break;
    case LED_PALETTE_OCEAN:   s = pal_ocean;   n = COUNT_OF(pal_ocean);   break;
    case LED_PALETTE_FOREST:  s = pal_forest;  n = COUNT_OF(pal_forest);  break;
    case LED_PALETTE_CLOUD:   s = pal_cloud;   n = COUNT_OF(pal_cloud);   break;
    case LED_PALETTE_LAVA:    s = pal_lava;    n = COUNT_OF(pal_lava);    break;
    case LED_PALETTE_HEAT:    s = pal_heat;    n = COUNT_OF(pal_heat);    break;
    case LED_PALETTE_DUNE:    s = pal_dune;    n = COUNT_OF(pal_dune);    break;
    case LED_PALETTE_AURORA:  s = pal_aurora;  n = COUNT_OF(pal_aurora);  break;
    default: break;
    }
    if (stops) *stops = s;
    return n;
}

void led_palette16_builtin(led_palette16_t *out, led_palette_id_t id)
{
    const led_gradient_stop_t *s;
    size_t n = led_palette_builtin_stops(id, &s);
    led_palette16_from_stops(out, s, n, LED_SPACE_LINEAR, LED_HUE_SHORTEST);
}
