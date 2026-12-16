#include "duneos/klog_ring.h"

#include <string.h>

static uint32_t check_word(uint32_t capacity)
{
    uint32_t h = KLOG_RING_MAGIC * 0x9E3779B1u;
    h ^= (KLOG_RING_VERSION << 7) + 0x85EBCA6Bu;
    h = (h << 13) | (h >> 19);
    h ^= capacity * 0xC2B2AE35u;
    return h ^ 0x5A17C0DEu;
}

bool klog_ring_hdr_ok(const klog_ring_hdr_t *h, uint32_t capacity)
{
    return h->magic == KLOG_RING_MAGIC
        && h->version == KLOG_RING_VERSION
        && h->capacity == capacity
        && h->check == check_word(capacity);
}

void klog_ring_hdr_reset(klog_ring_hdr_t *h, uint32_t capacity)
{
    h->magic     = KLOG_RING_MAGIC;
    h->version   = KLOG_RING_VERSION;
    h->capacity  = capacity;
    h->check     = check_word(capacity);
    h->write_abs = 0;
}

bool klog_ring_attach(const klog_ring_t *r)
{
    if (klog_ring_hdr_ok(r->hdr, r->capacity)) return true;
    klog_ring_hdr_reset(r->hdr, r->capacity);
    return false;
}

void klog_ring_put(const klog_ring_t *r, char c)
{
    r->data[r->hdr->write_abs % r->capacity] = c;
    r->hdr->write_abs++;
}

void klog_ring_append(const klog_ring_t *r, const char *data, size_t len)
{
    for (size_t i = 0; i < len; i++) klog_ring_put(r, data[i]);
}

size_t klog_ring_pos_write(const klog_ring_t *r)
{
    return r->hdr->write_abs;
}

size_t klog_ring_pos_oldest(const klog_ring_t *r)
{
    size_t w = r->hdr->write_abs;
    return (w > r->capacity) ? (w - r->capacity) : 0;
}

size_t klog_ring_copy(const klog_ring_t *r, size_t *abs_pos, char *buf,
                      size_t max_len)
{
    size_t oldest = klog_ring_pos_oldest(r);
    size_t newest = klog_ring_pos_write(r);

    if (*abs_pos < oldest || *abs_pos > newest) *abs_pos = oldest;

    size_t avail = newest - *abs_pos;
    size_t n     = (avail < max_len) ? avail : max_len;
    if (n == 0) return 0;

    size_t start = *abs_pos % r->capacity;
    size_t first = r->capacity - start;
    if (first > n) first = n;
    memcpy(buf, r->data + start, first);
    if (first < n) memcpy(buf + first, r->data, n - first);
    *abs_pos += n;
    return n;
}
