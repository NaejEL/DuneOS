#pragma once

/*
 * The klog ring as a pure unit: header validation, append and read over a
 * storage the caller owns (memory a warm reset keeps where the chip has some, DRAM elsewhere).
 * No ESP-IDF, no lock: klog.c supplies both.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define KLOG_RING_MAGIC    0x4B4C4F47u
#define KLOG_RING_VERSION  2u

/* The check word covers magic, version and capacity, not write_abs: a write
 * torn by a panic loses at most that write, never the whole ring. boot_abs is where
 * the current boot's lines start, prev_abs where the boot before it did. */
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t capacity;
    uint32_t check;
    uint32_t write_abs;
    uint32_t boot_abs;
    uint32_t prev_abs;
} klog_ring_hdr_t;

typedef struct {
    klog_ring_hdr_t *hdr;
    char            *data;
    uint32_t         capacity;   /* any value > 0, not only a power of two */
} klog_ring_t;

bool   klog_ring_hdr_ok(const klog_ring_hdr_t *h, uint32_t capacity);
void   klog_ring_hdr_reset(klog_ring_hdr_t *h, uint32_t capacity);

/* Opens a boot. True when the header was valid: the contents are kept and become the
 * previous boot's. False when it was cold and the ring was reset to empty. */
bool   klog_ring_attach(const klog_ring_t *r);

void   klog_ring_put(const klog_ring_t *r, char c);
void   klog_ring_append(const klog_ring_t *r, const char *data, size_t len);

size_t klog_ring_pos_oldest(const klog_ring_t *r);
size_t klog_ring_pos_write(const klog_ring_t *r);

/* Copy up to max_len bytes from *abs_pos, clamped to the oldest byte kept. */
size_t klog_ring_copy(const klog_ring_t *r, size_t *abs_pos, char *buf,
                      size_t max_len);

/*
 * A line is "[L]<ms>[tag] text\n", <ms> the decimal milliseconds since boot at which
 * klog_write() wrote it, or the SDK's own "L (<ms>) tag: text\n". ROM panic output has no head: it is text only.
 */
typedef struct {
    char     level;                 /* 'I' for a line with no head */
    bool     timed;
    uint64_t ms;
    uint16_t tag, tag_len;          /* offsets into the line */
    uint16_t text;
} klog_head_t;

/* The head of the line whose first `n` bytes are `line` (the newline is not needed). */
void   klog_head_parse(const char *line, size_t n, klog_head_t *out);

/* The time of the line that starts at `pos`, in ms: its own, else that of the nearest line
 * before it down to `floor` that has one, else 0. */
uint64_t klog_ring_line_ms(const klog_ring_t *r, size_t pos, size_t floor);

/* False inside a line, and at the oldest byte of a wrapped ring, which may be. */
bool   klog_ring_is_line_start(const klog_ring_t *r, size_t pos);

/* The start of the first whole line at or after `pos`, or `end`. */
size_t klog_ring_line_start(const klog_ring_t *r, size_t pos, size_t end);

/* The previous boot's lines still in the ring: false when there is none. */
bool   klog_ring_prev(const klog_ring_t *r, size_t *start, size_t *end);

/* The previous boot's lines as a console shows them, "[    1.234000] tag: text\n", one piece
 * per call from the cursor *at (0 to begin): its length, 0 at the end. `n` is at least 64. */
size_t klog_ring_prev_piece(const klog_ring_t *r, uint32_t *at, char *buf, size_t n);
