#pragma once

/*
 * The descriptor rings of the EMAC's DMA (ESP32 technical reference manual 5.9, section 24.8):
 * eight-word descriptors, each with one buffer and the address of the next. No LL and no SDK
 * header, so the host suite runs the shipped rings against a model of the DMA
 * (tests/host/test_emac_ring.c).
 *
 * The buffers of a ring are one block in ring order, so a received frame is contiguous except
 * across the end of the ring: it is handed over as one span, or two, without a copy.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct {
    volatile uint32_t status;   /* RDES0, TDES0 */
    uint32_t          ctrl;     /* RDES1, TDES1 */
    uint32_t          buf;
    uint32_t          next;
    uint32_t          ext[4];   /* RDES4 is written by the receive checksum engine */
} emac_desc_t;

_Static_assert(sizeof(emac_desc_t) == 32, "the DMA reads eight-word descriptors");

/* The manual's names. */
#define DES0_OWN     0x80000000u   /* the DMA's */
#define RDES0_FL(s)  ((s) >> 16 & 0x3fffu)
#define RDES0_ES     0x00008000u   /* the OR of the others, descriptor error included */
#define RDES0_FS     0x00000200u
#define RDES0_LS     0x00000100u
#define RDES1_RCH    0x00004000u   /* RDES1 */
#define TDES0_LS     0x20000000u
#define TDES0_FS     0x10000000u
#define TDES0_TCH    0x00100000u   /* TDES0 */
#define FCS_LEN      4u

typedef struct {
    emac_desc_t *desc;
    uint8_t     *buf;
    uint16_t     count;
    uint16_t     size;          /* of one buffer: a multiple of 4 */
    uint16_t     at;            /* receive: the next frame; transmit: the next free descriptor */
} emac_ring_t;

typedef struct {
    const uint8_t *head, *tail;
    size_t         head_len, tail_len;   /* tail_len 0: one span */
    uint16_t       descs;
} emac_frame_t;

static inline uint32_t emac_dma_addr(const void *p)
{
    return (uint32_t)(uintptr_t)p;
}

static inline uint16_t emac_ring_next(const emac_ring_t *r, uint16_t i)
{
    return (uint16_t)(i + 1u) < r->count ? (uint16_t)(i + 1u) : 0;
}

/* With the DMA stopped only. */
static inline void emac_ring_reset(emac_ring_t *r, bool rx)
{
    r->at = 0;
    for (uint16_t i = 0; i < r->count; i++) {
        emac_desc_t *d = &r->desc[i];
        d->ctrl   = rx ? RDES1_RCH | r->size : 0;
        d->buf    = emac_dma_addr(r->buf + (size_t)i * r->size);
        d->next   = emac_dma_addr(&r->desc[emac_ring_next(r, i)]);
        d->status = rx ? DES0_OWN : TDES0_TCH;
    }
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

static inline void emac_rx_release(emac_ring_t *r, uint16_t descs)
{
    /* The reader is done with the buffers before the DMA may write them. */
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    while (descs--) {
        r->desc[r->at].status = DES0_OWN;
        r->at = emac_ring_next(r, r->at);
    }
}

/* The oldest frame: 1 with *f filled (give it back with emac_rx_release(r, f->descs)), 0 when
 * no whole frame is there, -1 when a damaged one was dropped. */
static inline int emac_rx_frame(emac_ring_t *r, emac_frame_t *f)
{
    uint16_t i = r->at, n = 0;
    uint32_t s;
    do {
        s = r->desc[i].status;
        if (s & DES0_OWN) return 0;
        n++;
        /* A frame that starts here ends the one that never finished. */
        if (n > 1 && (s & RDES0_FS)) {
            emac_rx_release(r, (uint16_t)(n - 1u));
            return -1;
        }
        i = emac_ring_next(r, i);
    } while (!(s & RDES0_LS) && n < r->count);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);

    const size_t len = RDES0_FL(s);
    if (!(s & RDES0_LS) || (s & RDES0_ES) || !(r->desc[r->at].status & RDES0_FS) ||
        len <= FCS_LEN || len > (size_t)n * r->size) {
        emac_rx_release(r, n);
        return -1;
    }
    const size_t body = len - FCS_LEN, room = (size_t)(r->count - r->at) * r->size;
    f->head     = r->buf + (size_t)r->at * r->size;
    f->head_len = body < room ? body : room;
    f->tail     = r->buf;
    f->tail_len = body - f->head_len;
    f->descs    = n;
    return 1;
}

/* Copy one frame into the ring and give it to the DMA. False, with nothing written, when the
 * ring has no room for it. */
static inline bool emac_tx_frame(emac_ring_t *r, const uint8_t *frame, size_t len)
{
    const size_t n = (len + r->size - 1u) / r->size;
    if (len == 0 || n > r->count) return false;
    uint16_t i = r->at;
    for (size_t k = 0; k < n; k++, i = emac_ring_next(r, i))
        if (r->desc[i].status & DES0_OWN) return false;

    i = r->at;
    for (size_t k = 0; k < n; k++, i = emac_ring_next(r, i)) {
        const size_t part = len - k * r->size < r->size ? len - k * r->size : r->size;
        memcpy(r->buf + (size_t)i * r->size, frame + k * r->size, part);
        r->desc[i].ctrl = (uint32_t)part;
    }
    const uint16_t end = i;
    /* Last descriptor first: the DMA may start as soon as it owns the first one (TDES0[31]). */
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    for (size_t k = n; k-- > 0;) {
        i = (uint16_t)((r->at + k) % r->count);
        r->desc[i].status = DES0_OWN | TDES0_TCH | (k == 0 ? TDES0_FS : 0) |
                            (k == n - 1u ? TDES0_LS : 0);
    }
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    r->at = end;
    return true;
}
