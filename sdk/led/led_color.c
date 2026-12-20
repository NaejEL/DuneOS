/* HSV, sRGB / linear light, gamma and OKLab / OKLCh. */
#include "duneos/led.h"

/* ----- HSV ---------------------------------------------------------------- */

static unsigned mul255(unsigned a, unsigned b)
{
    return (a * b + 127u) / 255u;
}

static led_rgb8_t rainbow_base(uint8_t h)
{
    unsigned offset8 = (unsigned)(h & 0x1Fu) * 8u;
    uint8_t third = led_scale8((uint8_t)offset8, 85);
    uint8_t twothirds = led_scale8((uint8_t)offset8, 170);
    led_rgb8_t c = { 0, 0, 0 };
    switch (h >> 5) {
    case 0: c.r = (uint8_t)(255u - third);     c.g = third;                        c.b = 0; break;
    case 1: c.r = 171;                         c.g = (uint8_t)(85u + third);       c.b = 0; break;
    case 2: c.r = (uint8_t)(171u - twothirds); c.g = (uint8_t)(170u + third);      c.b = 0; break;
    case 3: c.r = 0;                           c.g = (uint8_t)(255u - third);      c.b = third; break;
    case 4: c.r = 0;                           c.g = (uint8_t)(171u - twothirds);  c.b = (uint8_t)(85u + twothirds); break;
    case 5: c.r = third;                       c.g = 0;                            c.b = (uint8_t)(255u - third); break;
    case 6: c.r = (uint8_t)(85u + third);      c.g = 0;                            c.b = (uint8_t)(171u - third); break;
    default: c.r = (uint8_t)(170u + third);    c.g = 0;                            c.b = (uint8_t)(85u - third); break;
    }
    return c;
}

led_rgb8_t led_hsv8_to_rgb8_rainbow(uint8_t h, uint8_t s, uint8_t v)
{
    led_rgb8_t c = rainbow_base(h);
    if (s != 255) {
        uint8_t desat = (uint8_t)(255u - s);
        desat = led_scale8(desat, desat);
        uint8_t satscale = (uint8_t)(255u - desat);
        c.r = led_qadd8(led_scale8(c.r, satscale), desat);
        c.g = led_qadd8(led_scale8(c.g, satscale), desat);
        c.b = led_qadd8(led_scale8(c.b, satscale), desat);
    }
    if (v != 255) {
        c.r = led_scale8(c.r, v);
        c.g = led_scale8(c.g, v);
        c.b = led_scale8(c.b, v);
    }
    return c;
}

led_rgb8_t led_hsv8_to_rgb8_spectrum(uint8_t h, uint8_t s, uint8_t v)
{
    unsigned pos = ((unsigned)h * 1536u + 127u) / 255u;
    unsigned sector = pos >> 8;
    unsigned frac = pos & 255u;
    if (sector >= 6) sector = 0;
    unsigned p = mul255(v, 255u - s);
    unsigned q = mul255(v, 255u - mul255(s, frac));
    unsigned t = mul255(v, 255u - mul255(s, 255u - frac));
    unsigned r, g, b;
    switch (sector) {
    case 0: r = v; g = t; b = p; break;
    case 1: r = q; g = v; b = p; break;
    case 2: r = p; g = v; b = t; break;
    case 3: r = p; g = q; b = v; break;
    case 4: r = t; g = p; b = v; break;
    default: r = v; g = p; b = q; break;
    }
    led_rgb8_t c = { (uint8_t)r, (uint8_t)g, (uint8_t)b };
    return c;
}

static int div_round(int num, int den)
{
    return (num >= 0 ? num + den / 2 : num - den / 2) / den;
}

led_hsv8_t led_rgb8_to_hsv8(led_rgb8_t c)
{
    int mx = c.r, mn = c.r;
    if (c.g > mx) mx = c.g;
    if (c.b > mx) mx = c.b;
    if (c.g < mn) mn = c.g;
    if (c.b < mn) mn = c.b;
    int delta = mx - mn;
    led_hsv8_t out = { 0, 0, (uint8_t)mx };
    if (delta == 0) return out;
    out.s = (uint8_t)((delta * 255 + mx / 2) / mx);

    int pos;
    if (mx == c.r)      pos = div_round(256 * (c.g - c.b), delta);
    else if (mx == c.g) pos = 512 + div_round(256 * (c.b - c.r), delta);
    else                pos = 1024 + div_round(256 * (c.r - c.g), delta);
    pos %= 1536;
    if (pos < 0) pos += 1536;
    int h = (pos * 255 + 768) / 1536;
    out.h = (uint8_t)(h > 255 ? 255 : h);
    return out;
}

static unsigned mul16(unsigned a, unsigned b)
{
    return (unsigned)(((uint32_t)a * b + 32767u) / 65535u);
}

led_rgb16_t led_hsv16_to_rgb16_spectrum(uint16_t h, uint16_t s, uint16_t v)
{
    uint32_t pos = (uint32_t)h * 6u;
    unsigned sector = pos >> 16;
    unsigned frac = pos & 0xFFFFu;
    unsigned p = mul16(v, 65535u - s);
    unsigned q = mul16(v, 65535u - mul16(s, frac));
    unsigned t = mul16(v, 65535u - mul16(s, 65535u - frac));
    unsigned r, g, b;
    switch (sector) {
    case 0: r = v; g = t; b = p; break;
    case 1: r = q; g = v; b = p; break;
    case 2: r = p; g = v; b = t; break;
    case 3: r = p; g = q; b = v; break;
    case 4: r = t; g = p; b = v; break;
    default: r = v; g = p; b = q; break;
    }
    led_rgb16_t c = { (uint16_t)r, (uint16_t)g, (uint16_t)b };
    return c;
}

led_hsv16_t led_rgb16_to_hsv16(led_rgb16_t c)
{
    int32_t mx = c.r, mn = c.r;
    if (c.g > mx) mx = c.g;
    if (c.b > mx) mx = c.b;
    if (c.g < mn) mn = c.g;
    if (c.b < mn) mn = c.b;
    int32_t delta = mx - mn;
    led_hsv16_t out = { 0, 0, (uint16_t)mx };
    if (delta == 0) return out;
    out.s = (uint16_t)(((int64_t)delta * 65535 + mx / 2) / mx);

    int64_t pos;
    int64_t d2 = delta;
    if (mx == c.r)      pos = (int64_t)(c.g - c.b) * 65536;
    else if (mx == c.g) pos = (int64_t)(c.b - c.r) * 65536 + 2 * 65536 * d2;
    else                pos = (int64_t)(c.r - c.g) * 65536 + 4 * 65536 * d2;
    int64_t h = (pos >= 0 ? pos + d2 * 3 : pos - d2 * 3) / (d2 * 6);
    h %= 65536;
    if (h < 0) h += 65536;
    out.h = (uint16_t)h;
    return out;
}

led_rgb16_t led_hsv16_to_rgb16(uint16_t h, uint16_t s, uint16_t v)
{
    unsigned section = h >> 13;
    uint32_t offset16 = (uint32_t)(h & 0x1FFFu) * 8u;
    uint32_t third = offset16 / 3u;
    uint32_t twothirds = (offset16 * 2u) / 3u;
    /* Exact thirds, so that every section ends where the next one starts: the
     * 8-bit table's 171 is one LSB above 170, and that gap would be a step. */
    const uint32_t k85 = 21845u, k170 = 43690u, k171 = 43690u, k255 = 65535u;
    uint32_t r, g, b;
    switch (section) {
    case 0: r = k255 - third;      g = third;          b = 0; break;
    case 1: r = k171;              g = k85 + third;    b = 0; break;
    case 2: r = k171 - twothirds;  g = k170 + third;   b = 0; break;
    case 3: r = 0;                 g = k255 - third;   b = third; break;
    case 4: r = 0;                 g = k171 - twothirds; b = k85 + twothirds; break;
    case 5: r = third;             g = 0;              b = k255 - third; break;
    case 6: r = k85 + third;       g = 0;              b = k171 - third; break;
    default: r = k170 + third;     g = 0;              b = k85 - third; break;
    }
    if (s != 65535) {
        uint32_t desat = 65535u - s;
        desat = mul16(desat, desat);
        uint32_t satscale = 65535u - desat;
        r = mul16(r, satscale) + desat;
        g = mul16(g, satscale) + desat;
        b = mul16(b, satscale) + desat;
    }
    if (v != 65535) {
        r = mul16(r, v);
        g = mul16(g, v);
        b = mul16(b, v);
    }
    led_rgb16_t c = { (uint16_t)(r > 65535u ? 65535u : r), (uint16_t)(g > 65535u ? 65535u : g),
                      (uint16_t)(b > 65535u ? 65535u : b) };
    return c;
}

/* ----- linear light and gamma -------------------------------------------- */

uint16_t led_srgb8_to_linear16(uint8_t x)
{
    return led_tab_srgb_lin16[x];
}

uint8_t led_linear16_to_srgb8(uint16_t x)
{
    unsigned lo = 0, hi = 255;
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        if (led_tab_srgb_lin16[mid] >= x) hi = mid;
        else lo = mid + 1;
    }
    if (lo == 0) return 0;
    unsigned up = (unsigned)led_tab_srgb_lin16[lo] - x;
    unsigned down = (unsigned)x - led_tab_srgb_lin16[lo - 1];
    return (uint8_t)(down <= up ? lo - 1 : lo);
}

uint8_t led_gamma8(uint8_t x)
{
    return led_tab_gamma8[x];
}

led_rgb16_t led_rgb8_to_rgb16(led_rgb8_t c)
{
    led_rgb16_t o = { led_tab_srgb_lin16[c.r], led_tab_srgb_lin16[c.g], led_tab_srgb_lin16[c.b] };
    return o;
}

led_rgb8_t led_rgb16_to_rgb8(led_rgb16_t c)
{
    led_rgb8_t o = { led_linear16_to_srgb8(c.r), led_linear16_to_srgb8(c.g),
                     led_linear16_to_srgb8(c.b) };
    return o;
}

/* ----- OKLab -------------------------------------------------------------- */

static int64_t shr_round(int64_t x, unsigned n)
{
    return (x + ((int64_t)1 << (n - 1))) >> n;
}

/* floor(cbrt(x / 65536) * 65536) for x >= 0. */
static int32_t cbrt_q16(int64_t x)
{
    if (x <= 0) return 0;
    uint64_t n = (uint64_t)x << 32;
    uint64_t y = 0;
    for (int bit = 19; bit >= 0; bit--) {
        uint64_t cand = y | ((uint64_t)1 << bit);
        if (cand * cand * cand <= n) y = cand;
    }
    return (int32_t)y;
}

static int64_t cube_q16(int64_t y)
{
    return shr_round(y * y * y, 32);
}

led_oklab_t led_rgb16_to_oklab(led_rgb16_t c)
{
    int64_t r = c.r, g = c.g, b = c.b;
    int64_t l = shr_round(27015 * r + 35149 * g + 3372 * b, 16);
    int64_t m = shr_round(13887 * r + 44610 * g + 7038 * b, 16);
    int64_t s = shr_round(5787 * r + 18463 * g + 41286 * b, 16);
    int64_t l_ = cbrt_q16(l), m_ = cbrt_q16(m), s_ = cbrt_q16(s);
    led_oklab_t o;
    o.l = (int32_t)shr_round(13792 * l_ + 52011 * m_ - 267 * s_, 16);
    o.a = (int32_t)shr_round(129630 * l_ - 159160 * m_ + 29530 * s_, 16);
    o.b = (int32_t)shr_round(1698 * l_ + 51300 * m_ - 52997 * s_, 16);
    return o;
}

static uint16_t clamp16(int64_t v)
{
    return (uint16_t)(v < 0 ? 0 : (v > 65535 ? 65535 : v));
}

led_rgb16_t led_oklab_to_rgb16(led_oklab_t lab)
{
    int64_t L = lab.l, a = lab.a, b = lab.b;
    int64_t l_ = L + shr_round(25974 * a + 14143 * b, 16);
    int64_t m_ = L + shr_round(-6918 * a - 4185 * b, 16);
    int64_t s_ = L + shr_round(-5864 * a - 84639 * b, 16);
    int64_t l = cube_q16(l_), m = cube_q16(m_), s = cube_q16(s_);
    led_rgb16_t o;
    o.r = clamp16(shr_round(267173 * l - 216774 * m + 15137 * s, 16));
    o.g = clamp16(shr_round(-83128 * l + 171033 * m - 22369 * s, 16));
    o.b = clamp16(shr_round(-275 * l - 46099 * m + 111910 * s, 16));
    return o;
}

static uint32_t isqrt64(uint64_t n)
{
    uint64_t y = 0;
    for (int bit = 31; bit >= 0; bit--) {
        uint64_t cand = y | ((uint64_t)1 << bit);
        if (cand * cand <= n) y = cand;
    }
    return (uint32_t)y;
}

/* atan2(y, x) in 1/65536 of a turn, by CORDIC vectoring. */
static uint16_t atan2_turn(int32_t y, int32_t x)
{
    int32_t angle = 0;
    if (x == 0 && y == 0) return 0;
    if (x < 0) {
        int32_t nx;
        if (y >= 0) { nx = y; y = -x; angle = 16384; }
        else        { nx = -y; y = x; angle = -16384; }
        x = nx;
    }
    x *= 16;
    y *= 16;
    for (unsigned i = 0; i < 14; i++) {
        int32_t dx = y >> i, dy = x >> i;
        if (y >= 0) { x += dx; y -= dy; angle += led_tab_atan_turn[i]; }
        else        { x -= dx; y += dy; angle -= led_tab_atan_turn[i]; }
    }
    return (uint16_t)angle;
}

led_oklch_t led_oklab_to_oklch(led_oklab_t lab)
{
    led_oklch_t o;
    o.l = lab.l;
    o.c = (int32_t)isqrt64((uint64_t)((int64_t)lab.a * lab.a + (int64_t)lab.b * lab.b));
    o.h = atan2_turn(lab.b, lab.a);
    return o;
}

led_oklab_t led_oklch_to_oklab(led_oklch_t lch)
{
    led_oklab_t o;
    o.l = lch.l;
    o.a = (int32_t)shr_round((int64_t)lch.c * led_cos16(lch.h), 15);
    o.b = (int32_t)shr_round((int64_t)lch.c * led_sin16(lch.h), 15);
    return o;
}
