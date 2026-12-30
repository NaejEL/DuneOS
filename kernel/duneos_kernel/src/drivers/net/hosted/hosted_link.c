#include "hosted_link.h"

#include <errno.h>
#include <string.h>

/* Registers of the companion's function 1. */
#define REG_BUFFERS     0x44u       /* bits 16-27: receive buffers it has loaded since its start */
#define REG_INT_RAW     0x50u
#define REG_LENGTH      0x60u       /* bits 0-19: bytes it has sent since its start */
#define REG_TELL        0x8cu
#define REG_INT_CLEAR   0xd4u

#define INT_PACKET      (1u << 23)
#define INT_STOP        (1u << 7)
#define INT_GO          (1u << 6)
#define INT_OURS        (INT_PACKET | INT_STOP | INT_GO)

/* A transfer of n bytes begins at DATA_END - n: the companion knows it is over at DATA_END. */
#define DATA_END        0x1f800u

#define BYTES_MOD       0x100000u
#define BUFFERS_MOD     0x1000u

/* More than its queue can hold (at most 255 frames), so not a length. */
#define LENGTH_MAX      (255u * HOSTED_FRAME_MAX)

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

void hosted_link_begin(hosted_link_t *l, const hosted_bus_t *bus)
{
    *l = (hosted_link_t){ .bus = bus, .bad_reads = l->bad_reads, .no_credit = l->no_credit };
}

int hosted_link_tell(hosted_link_t *l, hosted_tell_t what)
{
    uint8_t bit = (uint8_t)(1u << what);
    return l->bus->reg_write(l->bus->ctx, REG_TELL, &bit, 1);
}

/* ---- receive --------------------------------------------------------------------- */

#define FAILURES_MAX    3
#define EMPTY_LOOKS_MAX 4

typedef struct {
    uint8_t          *chunk;        /* what precedes it is ours too, HOSTED_FRAME_MAX bytes */
    size_t            kept;         /* the beginning of a cut frame, right before the chunk */
    hosted_on_frame_t on_frame;
    void             *ctx;
} rx_t;

/* The whole length a frame's head announces, 0 for a head that is none. */
static size_t frame_len(const uint8_t *h)
{
    size_t n = HOSTED_HEAD + (size_t)(h[2] | h[3] << 8);
    return n > HOSTED_HEAD && n <= HOSTED_FRAME_MAX ? n : 0;
}

static int split(rx_t *rx, size_t got)
{
    const uint8_t *p = rx->chunk - rx->kept;
    size_t         left = rx->kept + got;
    hosted_frame_t f;
    rx->kept = 0;
    while (left) {
        if (left >= HOSTED_HEAD && frame_len(p) == 0) return -EPIPE;
        if (left < HOSTED_HEAD || frame_len(p) > left) {
            memmove(rx->chunk - left, p, left);
            rx->kept = left;
            return 0;
        }
        if (hosted_frame_next(&p, &left, &f) != 1) return -EPIPE;
        rx->on_frame(rx->ctx, &f);
    }
    return 0;
}

static int read_all(hosted_link_t *l, rx_t *rx, uint32_t len)
{
    for (uint32_t left = len; left;) {
        uint32_t n  = left < HOSTED_READ_CHUNK ? left : HOSTED_READ_CHUNK;
        int      rc = l->bus->data_read(l->bus->ctx, DATA_END - left, rx->chunk, n);
        if (rc < 0) return rc;
        if (split(rx, n) < 0) return -EPIPE;
        left -= n;
    }
    return rx->kept ? -EPIPE : 0;       /* it only ever sends whole frames */
}

int hosted_link_read(hosted_link_t *l, uint8_t buf[HOSTED_RX_BUF], hosted_on_frame_t on_frame, void *ctx)
{
    /* INT_RAW to LENGTH in one transfer */
    uint8_t *reg = buf;
    int      rc  = l->bus->reg_read(l->bus->ctx, REG_INT_RAW, reg, REG_LENGTH + 4 - REG_INT_RAW);
    if (rc < 0) return rc;
    uint32_t raised = get32(reg);
    uint32_t len    = (get32(reg + REG_LENGTH - REG_INT_RAW) - l->rx_bytes) % BYTES_MOD;
    if (raised) {
        rc = l->bus->reg_write(l->bus->ctx, REG_INT_CLEAR, reg, 4);
        if (rc < 0) return rc;
    }
    /* Both since the last look: which came last is not known, and going on is safe, the credits count. */
    if (raised & INT_GO)        l->held = false;
    else if (raised & INT_STOP) l->held = true;
    if (len > LENGTH_MAX) {
        l->bad_reads++;
        return -EPIPE;
    }
    /* An interrupt that never goes away must not keep us here: the caller comes back by the clock. */
    if (len == 0) {
        bool again = (raised & INT_OURS) && l->empty_looks < EMPTY_LOOKS_MAX;
        l->empty_looks = again ? (uint8_t)(l->empty_looks + 1) : 0;
        return again;
    }
    l->empty_looks = 0;

    rx_t rx = { .chunk = buf + HOSTED_FRAME_MAX, .on_frame = on_frame, .ctx = ctx };
    rc = read_all(l, &rx, len);
    if (rc < 0) l->bad_reads++;
    if (rc == -EPIPE) return rc;
    l->failures = rc < 0 ? (uint8_t)(l->failures + 1) : 0;
    if (l->failures >= FAILURES_MAX) return rc;
    l->rx_bytes = (l->rx_bytes + len) % BYTES_MOD;
    return 1;
}

/* ---- transmit -------------------------------------------------------------------- */

static int look_for_credit(hosted_link_t *l)
{
    uint8_t reg[4];
    int     rc = l->bus->reg_read(l->bus->ctx, REG_BUFFERS, reg, sizeof reg);
    if (rc < 0) return rc;
    uint32_t loaded = get32(reg) >> 16 & (BUFFERS_MOD - 1);
    uint32_t free_n = (loaded - l->tx_buffers) % BUFFERS_MOD;
    if (l->rx_buffers && free_n > l->rx_buffers) return -EPIPE;     /* more than it has */
    l->credits = free_n;
    return 0;
}

int hosted_link_write(hosted_link_t *l, const uint8_t *frame, size_t n)
{
    bool wifi = frame[0] == HOSTED_IF_STA || frame[0] == HOSTED_IF_AP;
    if (n > HOSTED_FRAME_MAX) return -EINVAL;
    if (wifi && l->held) return -EAGAIN;
    if (l->credits == 0) {
        int rc = look_for_credit(l);
        if (rc < 0) return rc;
        if (l->credits == 0) {
            l->no_credit++;
            return -EAGAIN;
        }
    }
    int rc = l->bus->data_write(l->bus->ctx, DATA_END - (uint32_t)n, frame, n);
    if (rc < 0) rc = l->bus->data_write(l->bus->ctx, DATA_END - (uint32_t)n, frame, n);
    if (rc < 0) return rc;
    l->credits--;
    l->tx_buffers = (l->tx_buffers + 1) % BUFFERS_MOD;
    return 0;
}
