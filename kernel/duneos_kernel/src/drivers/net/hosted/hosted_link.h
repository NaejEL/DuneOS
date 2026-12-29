#pragma once
/*
 * hosted_link.h — frames over the registers of a companion that is an SDIO card (Espressif's "SDIO
 * slave"): how much it has sent, how much it can take, and its flow control. No OS and no chip: the
 * transfers go through hosted_bus_t, one task at a time.
 *
 * What the companion says is counted since its start, never "there is a packet": a lost interrupt, or a
 * packet that comes while the last one is acknowledged, costs a look at the counters, not a frame. The
 * counters are also what gives away a companion that has restarted by itself.
 */
#include "hosted_frame.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* One transfer with function 1 of the card, bounded: 0 or -errno. `n` may be any length; a data buffer has
 * room for `n` rounded up to HOSTED_BUS_BLOCK: the transport may move whole blocks, the companion ignores
 * and pads what passes the end. */
typedef struct {
    void *ctx;
    int (*reg_read)  (void *ctx, uint32_t reg, void *buf, size_t n);
    int (*reg_write) (void *ctx, uint32_t reg, const void *buf, size_t n);
    int (*data_read) (void *ctx, uint32_t addr, void *buf, size_t n);
    int (*data_write)(void *ctx, uint32_t addr, const void *buf, size_t n);
} hosted_bus_t;

#define HOSTED_BUS_BLOCK  512u
#define HOSTED_BUS_ALIGN  64u       /* what DMA and cache ask of a buffer, on the chips that have both */
#define HOSTED_READ_CHUNK 4096u

typedef struct {
    const hosted_bus_t *bus;
    uint32_t rx_bytes;              /* read since the companion's start, modulo 2^20 */
    uint32_t tx_buffers;            /* filled since then, modulo 2^12 */
    uint32_t credits;               /* of its receive buffers, known free */
    uint8_t  rx_buffers;            /* how many it has: hosted_hello_t */
    bool     held;                  /* it asked us to stop sending WiFi frames */
    uint8_t  failures;              /* data transfers that failed, in a row */
    uint8_t  empty_looks;           /* that found an interrupt and nothing to read, in a row */
    /* Counted, for who looks. */
    uint32_t bad_reads, no_credit;
} hosted_link_t;

/* Working memory of the reads, aligned to HOSTED_BUS_ALIGN: a chunk, and in front of it the place for the
 * beginning of a frame that the chunk before cut. */
#define HOSTED_RX_BUF (HOSTED_FRAME_MAX + HOSTED_READ_CHUNK)
_Static_assert(HOSTED_FRAME_MAX % HOSTED_BUS_ALIGN == 0, "the chunk is aligned as the buffer is");

/* The companion was just reset. */
void hosted_link_begin(hosted_link_t *l, const hosted_bus_t *bus);

typedef enum { HOSTED_TELL_OPEN = 0, HOSTED_TELL_CLOSE = 1 } hosted_tell_t;
int  hosted_link_tell(hosted_link_t *l, hosted_tell_t what);

/* Takes what the companion has sent and gives each frame to `on_frame`, whose data is valid for the
 * call. 1: look again, more may have come meanwhile; 0: there was nothing. -EPIPE: the counters or the
 * frames make no sense any more (it restarted, or a transfer was lost), the link must begin again; so it
 * must for any other -errno, the bus's. One data transfer that fails is a loss of its frames, no more. */
typedef void (*hosted_on_frame_t)(void *ctx, const hosted_frame_t *f);
int  hosted_link_read(hosted_link_t *l, uint8_t buf[HOSTED_RX_BUF], hosted_on_frame_t on_frame, void *ctx);

/* One frame, head and payload in `frame` (its buffer rounded up to HOSTED_BUS_BLOCK). -EAGAIN: it has no
 * buffer free, or it holds WiFi frames back; -EPIPE as above. */
int  hosted_link_write(hosted_link_t *l, const uint8_t *frame, size_t n);
