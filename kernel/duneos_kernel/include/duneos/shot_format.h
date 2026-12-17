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

static inline char shot_lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

/* FAT lookups ignore case, so the name scan must too. */
static inline bool shot_ieq(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (shot_lower(a[i]) != shot_lower(b[i]) || a[i] == '\0') return false;
    return true;
}

/* A stem field of a fixed-size ioctl struct: terminated inside SHOT_STEM_MAX + 1 bytes. */
static inline bool shot_stem_field_valid(const char field[SHOT_STEM_MAX + 1])
{
    return field[SHOT_STEM_MAX] == '\0' && shot_stem_valid(field);
}

/* Set the bit of N when `name` is exactly "<stem>-<N>.shot", N canonical, 1..SHOT_MAX_INDEX. */
static inline void shot_mark_name(uint32_t used[SHOT_USED_WORDS],
                                  const char *stem, const char *name)
{
    size_t sl = strlen(stem);
    if (!shot_ieq(name, stem, sl) || name[sl] != '-') return;
    const char *p = name + sl + 1;
    if (*p < '1' || *p > '9') return;
    unsigned n = 0;
    while (*p >= '0' && *p <= '9') {
        n = n * 10u + (unsigned)(*p - '0');
        if (n > SHOT_MAX_INDEX) return;
        p++;
    }
    if (!shot_ieq(p, ".shot", 5) || p[5] != '\0') return;
    used[(n - 1) / 32] |= 1u << ((n - 1) % 32);
}

/* Smallest unused N from 1, or 0 when all SHOT_MAX_INDEX are taken. */
static inline unsigned shot_first_free(const uint32_t used[SHOT_USED_WORDS])
{
    for (unsigned i = 0; i < SHOT_MAX_INDEX; i++)
        if (!(used[i / 32] & (1u << (i % 32)))) return i + 1;
    return 0;
}

/* A capture waits for the mirror to go quiet: while armed, each drawn area is an SD
 * write, so an app is still drawing well after the delay a caller allows and the
 * file would hold a half-drawn screen. Quiet = no area for SHOT_QUIET_MS; the wait
 * ends anyway after SHOT_QUIET_MAX_MS (an animating app never goes quiet). Every
 * area costs sector flushes, so a full launcher frame takes several seconds: the
 * cap must outlast one frame or the last areas drawn (a bottom bar) are lost. */
#define SHOT_QUIET_MS     400u
#define SHOT_QUIET_MAX_MS 20000u

static inline int shot_quiet_done(uint32_t since_last_write_ms, uint32_t waited_ms)
{
    return since_last_write_ms >= SHOT_QUIET_MS || waited_ms >= SHOT_QUIET_MAX_MS;
}

/* On a board with fb0 the app writes the back-buffer with no lock and only the flush
 * is a boundary, so a copy taken at an arbitrary moment holds half a frame. A
 * capture is taken at the end of the next flush; an app that has stopped flushing
 * (a static screen) has a stable back-buffer, so the wait ends after
 * SHOT_FLUSH_WAIT_MS and the buffer is copied as it is. */
#define SHOT_FLUSH_WAIT_MS 500u

static inline int shot_flush_wait_done(uint32_t waited_ms, int flushed)
{
    return flushed || waited_ms >= SHOT_FLUSH_WAIT_MS;
}

/* One capture per arm. While armed every drawn area is an SD write, so a board left
 * armed is slow for every app: a capture ends the arm, and an arm nobody takes
 * within SHOT_ARM_TIMEOUT_MS ends by itself at the next write or state read. */
#define SHOT_ARM_TIMEOUT_MS 90000u

static inline int shot_arm_expired(uint32_t armed_for_ms)
{
    return armed_for_ms >= SHOT_ARM_TIMEOUT_MS;
}

/* What `shot arm` does. Arming again while armed restarts from a blank mirror: the
 * pixels of the app drawn before must not show in the next capture. */
typedef enum { SHOT_ARM_NOOP, SHOT_ARM_OPEN, SHOT_ARM_RESET } shot_arm_action_t;

static inline shot_arm_action_t shot_arm_action(int armed, int fb_present)
{
    if (fb_present) return SHOT_ARM_NOOP;
    return armed ? SHOT_ARM_RESET : SHOT_ARM_OPEN;
}

/* The next contiguous run of an area write: the file offset and the byte count.
 * An area as wide as the display is one run; otherwise one row (or its rest). */
static inline void shot_mirror_run(uint16_t disp_w, uint16_t x, uint16_t y, uint16_t w,
                                   uint32_t done, uint32_t len,
                                   uint32_t *off, uint32_t *n)
{
    uint32_t row_bytes = (uint32_t)w * 2u;
    if (w == disp_w) {
        *off = shot_pixel_offset(disp_w, 0, y) + done;
        *n = len;
        return;
    }
    uint32_t row = done / row_bytes, col = done % row_bytes;
    *off = shot_pixel_offset(disp_w, x, (uint16_t)(y + row)) + col;
    *n = row_bytes - col;
    if (*n > len) *n = len;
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
