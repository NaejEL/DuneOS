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
#define KLOG_RING_VERSION  1u

/* The check word covers magic, version and capacity, not write_abs: a write
 * torn by a panic loses at most that write, never the whole ring. */
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t capacity;
    uint32_t check;
    uint32_t write_abs;
} klog_ring_hdr_t;

typedef struct {
    klog_ring_hdr_t *hdr;
    char            *data;
    uint32_t         capacity;   /* any value > 0, not only a power of two */
} klog_ring_t;

bool   klog_ring_hdr_ok(const klog_ring_hdr_t *h, uint32_t capacity);
void   klog_ring_hdr_reset(klog_ring_hdr_t *h, uint32_t capacity);

/* True when the header was valid and the contents are kept; false when it was
 * cold and the ring was reset to empty. */
bool   klog_ring_attach(const klog_ring_t *r);

void   klog_ring_put(const klog_ring_t *r, char c);
void   klog_ring_append(const klog_ring_t *r, const char *data, size_t len);

size_t klog_ring_pos_oldest(const klog_ring_t *r);
size_t klog_ring_pos_write(const klog_ring_t *r);

/* Copy up to max_len bytes from *abs_pos, clamped to the oldest byte kept. */
size_t klog_ring_copy(const klog_ring_t *r, size_t *abs_pos, char *buf,
                      size_t max_len);
