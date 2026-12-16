#pragma once

/*
 * SHOTS-01 capture file: 16-byte little-endian header, then width*height RGB565
 * pixels, rows top to bottom. Pure helpers shared by drv_shot.c and the host
 * suite; the Python reader (tools/dbt/screenshot.py) mirrors the constants.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define SHOT_MAGIC        "DSHT"
#define SHOT_VERSION      1
#define SHOT_FMT_RGB565   1
#define SHOT_ORDER_LE     0
#define SHOT_FLAG_MIRROR  0x0001u
#define SHOT_HEADER_SIZE  16

#define SHOT_STEM_MAX     24
#define SHOT_USED_WORDS   8
#define SHOT_MAX_INDEX    (SHOT_USED_WORDS * 32)

_Static_assert(SHOT_HEADER_SIZE == 16, "the capture header is 16 bytes");

static inline void shot_header_encode(uint8_t out[SHOT_HEADER_SIZE],
                                      uint16_t width, uint16_t height,
                                      uint16_t flags)
{
    memcpy(out, SHOT_MAGIC, 4);
    out[4]  = SHOT_VERSION;
    out[5]  = SHOT_FMT_RGB565;
    out[6]  = SHOT_ORDER_LE;
    out[7]  = 0;
    out[8]  = (uint8_t)(width & 0xFFu);
    out[9]  = (uint8_t)(width >> 8);
    out[10] = (uint8_t)(height & 0xFFu);
    out[11] = (uint8_t)(height >> 8);
    out[12] = (uint8_t)(flags & 0xFFu);
    out[13] = (uint8_t)(flags >> 8);
    out[14] = 0;
    out[15] = 0;
}

static inline bool shot_stem_valid(const char *stem)
{
    if (!stem) return false;
    size_t n = 0;
    for (; stem[n]; n++) {
        char c = stem[n];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok || n >= SHOT_STEM_MAX) return false;
    }
    return n > 0;
}

/* Byte offset of pixel (x, y) in a capture file of the given width. */
static inline uint32_t shot_pixel_offset(uint16_t width, uint16_t x, uint16_t y)
{
    return SHOT_HEADER_SIZE + ((uint32_t)y * width + x) * 2u;
}

/* Set the bit of N when `name` is exactly "<stem>-<N>.shot", N canonical, 1..SHOT_MAX_INDEX. */
static inline void shot_mark_name(uint32_t used[SHOT_USED_WORDS],
                                  const char *stem, const char *name)
{
    size_t sl = strlen(stem);
    if (strncmp(name, stem, sl) != 0 || name[sl] != '-') return;
    const char *p = name + sl + 1;
    if (*p < '1' || *p > '9') return;
    unsigned n = 0;
    while (*p >= '0' && *p <= '9') {
        n = n * 10u + (unsigned)(*p - '0');
        if (n > SHOT_MAX_INDEX) return;
        p++;
    }
    if (strcmp(p, ".shot") != 0) return;
    used[(n - 1) / 32] |= 1u << ((n - 1) % 32);
}

/* Smallest unused N from 1, or 0 when all SHOT_MAX_INDEX are taken. */
static inline unsigned shot_first_free(const uint32_t used[SHOT_USED_WORDS])
{
    for (unsigned i = 0; i < SHOT_MAX_INDEX; i++)
        if (!(used[i / 32] & (1u << (i % 32)))) return i + 1;
    return 0;
}

/* "<stem>-<n>.shot" into out; empty string when cap is too small. */
static inline void shot_format_name(char *out, size_t cap, const char *stem, unsigned n)
{
    size_t sl = strlen(stem);
    if (cap < sl + 12) { if (cap) out[0] = '\0'; return; }
    memcpy(out, stem, sl);
    out[sl++] = '-';
    char digits[12];
    size_t d = 0;
    do { digits[d++] = (char)('0' + n % 10u); n /= 10u; } while (n);
    while (d) out[sl++] = digits[--d];
    memcpy(out + sl, ".shot", 6);
}
