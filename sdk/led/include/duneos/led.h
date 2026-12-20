#pragma once

/*
 * DuneOS LED colour maths (LED-01). Pure C17: no allocation, no floating point,
 * no writable static data. Every function works on explicit buffers; randomness
 * takes an explicit led_rng_t; animation takes now_ms. docs/dev/sdk/led.md gives
 * each function's exact definition and its measured error bound.
 *
 * Pipeline: sRGB8 or HSV -> linear 16-bit (led_rgb16_t) -> blend / fade / scale
 * there -> led_output() applies brightness and temporal dither -> the 8-bit
 * linear PWM bytes /dev/ledstrip<N> takes.
 */

#include <stddef.h>
#include <stdint.h>

/* ----- types -------------------------------------------------------------- */

typedef struct { uint8_t r, g, b; } led_rgb8_t;       /* sRGB, or linear PWM at the output */
typedef struct { uint16_t r, g, b; } led_rgb16_t;     /* linear light, 65535 = full */
typedef struct { uint8_t h, s, v; } led_hsv8_t;
typedef struct { uint16_t h, s, v; } led_hsv16_t;     /* h: 65536 = one turn */
typedef struct { int32_t l, a, b; } led_oklab_t;      /* Q16: 65536 = 1.0 */
typedef struct { int32_t l, c; uint16_t h; } led_oklch_t; /* l, c Q16; h: 65536 = one turn */

typedef enum {
    LED_SPACE_SRGB = 0,
    LED_SPACE_LINEAR,
    LED_SPACE_OKLAB,
    LED_SPACE_OKLCH,
    LED_SPACE_HSV,
} led_space_t;

typedef enum {
    LED_HUE_SHORTEST = 0,
    LED_HUE_LONGEST,
    LED_HUE_FORWARD,
    LED_HUE_BACKWARD,
} led_hue_dir_t;

/* ----- 8-bit and 16-bit arithmetic --------------------------------------- */

uint8_t led_scale8(uint8_t x, uint8_t s);            /* (x * (s + 1)) >> 8 */
uint8_t led_scale8_video(uint8_t x, uint8_t s);      /* never turns a non-zero x into 0 */
uint8_t led_qadd8(uint8_t a, uint8_t b);
uint8_t led_qsub8(uint8_t a, uint8_t b);
uint16_t led_scale16(uint16_t x, uint16_t s);        /* (x * (s + 1)) >> 16 */
uint16_t led_scale16by8(uint16_t x, uint8_t s);      /* (x * (s + 1)) >> 8 */
uint8_t led_map8(uint8_t x, uint8_t lo, uint8_t hi); /* 0 -> lo, 255 -> hi, exact */
/* v clamped to [in_lo, in_hi], mapped onto [out_lo, out_hi], rounded to nearest. */
uint16_t led_remap16(uint16_t v, uint16_t in_lo, uint16_t in_hi,
                     uint16_t out_lo, uint16_t out_hi);

/* a + (b - a) * f / 255 rounded: f = 0 gives a, f = 255 gives b, monotonic in f. */
uint8_t led_lerp8(uint8_t a, uint8_t b, uint8_t f);
/* The same over 0..65535 for f. */
uint16_t led_lerp16(uint16_t a, uint16_t b, uint16_t f);

/* ----- easing and waves -------------------------------------------------- */

uint8_t led_ease8_in_out_quad(uint8_t x);
uint8_t led_ease8_in_out_cubic(uint8_t x);
uint8_t led_ease8_in_out_sine(uint8_t x);
uint16_t led_ease16_in_out_quad(uint16_t x);
uint16_t led_ease16_in_out_cubic(uint16_t x);
uint16_t led_ease16_in_out_sine(uint16_t x);
uint16_t led_smoothstep16(uint16_t x);               /* 3t^2 - 2t^3 */

uint8_t led_triwave8(uint8_t x);
uint8_t led_quadwave8(uint8_t x);
uint8_t led_cubicwave8(uint8_t x);
uint8_t led_sin8(uint8_t theta);                     /* 128 + 127.5 sin(2 pi theta / 256) */
uint8_t led_cos8(uint8_t theta);
int16_t led_sin16(uint16_t theta);                   /* 32767 sin(2 pi theta / 65536) */
int16_t led_cos16(uint16_t theta);

/* bpm88 is beats per minute in 8.8 fixed point (60 BPM = 60 << 8). The output
 * at now_ms is the one a zero phase gives at now_ms + phase_ms. now_ms is
 * 32-bit: at the 2^32 ms wrap (49.7 days) the phase jumps unless the beat
 * period divides 2^32 ms. */
uint16_t led_beat16(uint16_t bpm88, uint32_t now_ms, uint32_t phase_ms);
uint8_t led_beat8(uint16_t bpm88, uint32_t now_ms, uint32_t phase_ms);
uint8_t led_beatsin8(uint16_t bpm88, uint8_t lo, uint8_t hi, uint32_t now_ms, uint32_t phase_ms);
uint16_t led_beatsin16(uint16_t bpm88, uint16_t lo, uint16_t hi, uint32_t now_ms, uint32_t phase_ms);

/* ----- HSV --------------------------------------------------------------- */

/* The "rainbow" mapping: hue 0 red, 64 yellow, 96 green, 160 blue. Even
 * brightness across hues; this is the default for effects. */
led_rgb8_t led_hsv8_to_rgb8_rainbow(uint8_t h, uint8_t s, uint8_t v);
/* The classical six-sector hue circle over 0..255: hue 0 / 85 / 170 = R / G / B. */
led_rgb8_t led_hsv8_to_rgb8_spectrum(uint8_t h, uint8_t s, uint8_t v);
/* Inverse of the spectrum mapping. */
led_hsv8_t led_rgb8_to_hsv8(led_rgb8_t c);
/* The rainbow mapping at 16-bit precision; h = hue8 << 8 matches the 8-bit one. */
led_rgb16_t led_hsv16_to_rgb16(uint16_t h, uint16_t s, uint16_t v);
/* Six-sector hue circle over 65536, and its inverse (used by LED_SPACE_HSV). */
led_rgb16_t led_hsv16_to_rgb16_spectrum(uint16_t h, uint16_t s, uint16_t v);
led_hsv16_t led_rgb16_to_hsv16(led_rgb16_t c);

/* ----- linear light and gamma -------------------------------------------- */

uint16_t led_srgb8_to_linear16(uint8_t x);           /* IEC 61966-2-1, table */
uint8_t led_linear16_to_srgb8(uint16_t x);           /* nearest; inverts the table exactly */
uint8_t led_gamma8(uint8_t x);                       /* round(255 (x/255)^2.8) */
led_rgb16_t led_rgb8_to_rgb16(led_rgb8_t srgb);
led_rgb8_t led_rgb16_to_rgb8(led_rgb16_t lin);

extern const uint16_t led_tab_srgb_lin16[256];
extern const uint8_t led_tab_gamma8[256];
extern const uint16_t led_tab_sin_quarter[65];
extern const uint16_t led_tab_atan_turn[14];

/* ----- OKLab / OKLCh ----------------------------------------------------- */

led_oklab_t led_rgb16_to_oklab(led_rgb16_t lin);
led_rgb16_t led_oklab_to_rgb16(led_oklab_t lab);     /* clamps to the gamut */
led_oklch_t led_oklab_to_oklch(led_oklab_t lab);
led_oklab_t led_oklch_to_oklab(led_oklch_t lch);

/* ----- gradients --------------------------------------------------------- */

/* One hue step of f16 (0..65535) from h0 to h1, along the arc dir picks. */
uint16_t led_hue_lerp16(uint16_t h0, uint16_t h1, uint16_t f16, led_hue_dir_t dir);
/* a at f16 = 0 and b at f16 = 65535, exactly, in the chosen space. */
led_rgb16_t led_mix(led_rgb16_t a, led_rgb16_t b, uint16_t f16, led_space_t space, led_hue_dir_t dir);

#define LED_GRADIENT_MAX_STOPS 4

/* nstops 2..4 evenly spaced colours over out[0, n); first and last pixel equal
 * the first and last stop. Writes exactly out[0, n). */
void led_fill_gradient(led_rgb16_t *out, size_t n, const led_rgb16_t *stops, uint8_t nstops,
                       led_space_t space, led_hue_dir_t dir);
/* The same sampled `offset256` / 256 pixels further along, wrapping around n. */
void led_fill_gradient_offset(led_rgb16_t *out, size_t n, const led_rgb16_t *stops, uint8_t nstops,
                              led_space_t space, led_hue_dir_t dir, uint32_t offset256);
/* Pixel i has hue start + i * delta (16-bit hue, full saturation and value). */
void led_fill_rainbow(led_rgb16_t *out, size_t n, uint16_t start_hue, uint16_t delta_hue);

/* ----- palettes ---------------------------------------------------------- */

/* The 4-byte layout of the common gradient-palette arrays. */
typedef struct { uint8_t pos, r, g, b; } led_gradient_stop_t;
typedef struct { led_rgb16_t e[16]; } led_palette16_t;

#define LED_PAL_WRAP    0x01u   /* indices 240..255 blend toward entry 0 */
#define LED_PAL_CLAMP   0x02u   /* they stay on entry 15 */
#define LED_PAL_NOBLEND 0x04u   /* no interpolation between entries */

/* Stop colours are sRGB8; positions need not be sorted-checked but must ascend.
 * Entry k of a 16-palette is the gradient at position 16 k; palette256 entry
 * i is the gradient at position i. */
/* The gradient at position pos: before the first stop the first colour, after the
 * last the last, an exact stop colour at a stop's own position. */
led_rgb16_t led_gradient_sample(const led_gradient_stop_t *stops, size_t n, uint8_t pos,
                                led_space_t space, led_hue_dir_t dir);
void led_palette16_from_stops(led_palette16_t *out, const led_gradient_stop_t *stops, size_t n,
                              led_space_t space, led_hue_dir_t dir);
void led_palette256_from_stops(led_rgb16_t out[256], const led_gradient_stop_t *stops, size_t n,
                               led_space_t space, led_hue_dir_t dir);
led_rgb16_t led_palette16_get(const led_palette16_t *pal, uint8_t index, uint8_t brightness,
                              uint8_t flags);
led_rgb16_t led_palette16_get16(const led_palette16_t *pal, uint16_t index16, uint8_t brightness,
                                uint8_t flags);
led_rgb16_t led_palette256_get(const led_rgb16_t tab[256], uint8_t index, uint8_t brightness);

typedef enum {
    LED_PALETTE_RAINBOW = 0,
    LED_PALETTE_PARTY,
    LED_PALETTE_OCEAN,
    LED_PALETTE_FOREST,
    LED_PALETTE_CLOUD,
    LED_PALETTE_LAVA,
    LED_PALETTE_HEAT,
    LED_PALETTE_DUNE,
    LED_PALETTE_AURORA,
    LED_PALETTE_COUNT,
} led_palette_id_t;

/* The stop list of a built-in palette (constant data), and its length. */
size_t led_palette_builtin_stops(led_palette_id_t id, const led_gradient_stop_t **stops);
void led_palette16_builtin(led_palette16_t *out, led_palette_id_t id);

/* ----- blending and fading ----------------------------------------------- */

led_rgb8_t led_blend_rgb8(led_rgb8_t a, led_rgb8_t b, uint8_t amount);
led_rgb16_t led_blend_rgb16(led_rgb16_t a, led_rgb16_t b, uint16_t amount);
led_rgb16_t led_blend_oklab(led_rgb16_t a, led_rgb16_t b, uint16_t amount);
void led_nblend_rgb8(led_rgb8_t *dst, led_rgb8_t src, uint8_t amount);
void led_nblend_rgb16(led_rgb16_t *dst, led_rgb16_t src, uint16_t amount);

led_rgb8_t led_add_sat_rgb8(led_rgb8_t a, led_rgb8_t b);
led_rgb16_t led_add_sat_rgb16(led_rgb16_t a, led_rgb16_t b);
led_rgb8_t led_sub_sat_rgb8(led_rgb8_t a, led_rgb8_t b);
led_rgb16_t led_sub_sat_rgb16(led_rgb16_t a, led_rgb16_t b);
/* 255 - (255 - a)(255 - b) / 255 and a b / 255, rounded; the 16-bit forms use 65535. */
led_rgb8_t led_screen_rgb8(led_rgb8_t a, led_rgb8_t b);
led_rgb16_t led_screen_rgb16(led_rgb16_t a, led_rgb16_t b);
led_rgb8_t led_multiply_rgb8(led_rgb8_t a, led_rgb8_t b);
led_rgb16_t led_multiply_rgb16(led_rgb16_t a, led_rgb16_t b);

/* Scales every channel by (255 - fade); the 16-bit form is gamma-correct. */
void led_fade_to_black_by_rgb8(led_rgb8_t *px, size_t n, uint8_t fade);
void led_fade_to_black_by_rgb16(led_rgb16_t *px, size_t n, uint8_t fade);
/* As scale8_video does: a non-zero channel stays non-zero. */
void led_fade_light_by_rgb8(led_rgb8_t *px, size_t n, uint8_t fade);
void led_fade_light_by_rgb16(led_rgb16_t *px, size_t n, uint8_t fade);
/* Each pixel gives amount/512 of itself to each neighbour; light that would
 * leave the ends is lost, so the channel sum never increases. */
void led_blur1d_rgb8(led_rgb8_t *px, size_t n, uint8_t amount);
void led_blur1d_rgb16(led_rgb16_t *px, size_t n, uint8_t amount);

/* ----- randomness and noise ---------------------------------------------- */

typedef struct { uint32_t s; } led_rng_t;

void led_rng_seed(led_rng_t *rng, uint32_t seed);    /* every seed, 0 included, is valid */
uint32_t led_random32(led_rng_t *rng);
uint16_t led_random16(led_rng_t *rng);
uint8_t led_random8(led_rng_t *rng);
uint8_t led_random8_range(led_rng_t *rng, uint8_t lo, uint8_t hi); /* [lo, hi); lo if hi <= lo */

/* Gradient noise on a hashed lattice; no permutation table. Coordinates are
 * 8.8 fixed point: one lattice cell is 256 units. */
uint16_t led_noise16_1d(uint32_t x, uint32_t seed);
uint16_t led_noise16_2d(uint32_t x, uint32_t y, uint32_t seed);
uint8_t led_noise8_1d(uint32_t x, uint32_t seed);
uint8_t led_noise8_2d(uint32_t x, uint32_t y, uint32_t seed);

/* ----- output stage ------------------------------------------------------ */

/* v * (brightness16 + 1) >> 16: 65535 is the identity. */
uint16_t led_apply_brightness16(uint16_t v, uint16_t brightness16);
/* High byte of v plus one when the bit-reversed threshold of (frame, pixel,
 * channel) is below the low byte: over any 256 consecutive frames the outputs
 * sum to exactly 256 v / 256. Saturates at 255. */
uint8_t led_dither8(uint16_t v, uint32_t pixel, uint32_t channel, uint32_t frame);
/* brightness, then dither, into n R,G,B triplets of linear PWM bytes. */
void led_output(const led_rgb16_t *in, uint8_t *out_rgb, size_t n, uint16_t brightness16,
                uint32_t frame);
/* The same without dither: the high byte, rounded to nearest. */
void led_output_nodither(const led_rgb16_t *in, uint8_t *out_rgb, size_t n, uint16_t brightness16);
/* FastLED's current model; identical to the kernel's budget (lib/ledstrip). */
uint32_t led_power_estimate_ma(const uint8_t *rgb, size_t n);

/* ----- 2-D --------------------------------------------------------------- */

#define LED_XY_SERPENTINE 0x01u   /* odd rows run backwards */
#define LED_XY_TRANSPOSE  0x02u   /* column-major: index = x * h + y */
#define LED_XY_INVALID    0xFFFFu /* x >= w or y >= h */

uint16_t led_xy(uint8_t x, uint8_t y, uint8_t w, uint8_t h, uint8_t flags);
