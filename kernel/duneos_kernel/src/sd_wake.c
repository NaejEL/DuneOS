#include "duneos/sd_wake.h"

#include <errno.h>
#include <string.h>

#define PREAMBLE_BYTES  10u
#define DRAIN_BYTES     528u
#define BUSY_CHUNK      64u
#define BUSY_CHUNKS     200u
#define CMD0_TRIES      8u
#define R1_IDLE         0x01u
#define STOP_TOKEN      0xFDu
#define RESP_BYTES      8u

typedef struct {
    const sd_wake_io_t *io;
    sd_wake_result_t   *res;
} wake_t;

static int clocks_high(wake_t *w, size_t n)
{
    if (w->res->bytes + n > SD_WAKE_MAX_BYTES) return -ETIMEDOUT;
    w->res->bytes += (uint32_t)n;
    return w->io->clocks_cs_high(w->io->ctx, n);
}

static int xfer(wake_t *w, const uint8_t *tx, uint8_t *rx, size_t n)
{
    if (w->res->bytes + n > SD_WAKE_MAX_BYTES) return -ETIMEDOUT;
    w->res->bytes += (uint32_t)n;
    int rc = w->io->xfer(w->io->ctx, tx, rx, n);
    if (rc == 0 && rx) {
        for (size_t i = 0; i < n; i++)
            if (rx[i] != 0xFF) { w->res->heard = true; break; }
    }
    return rc;
}

/* The R1 of a command is the first byte with bit 7 clear in the bytes after it. */
static int command(wake_t *w, uint8_t idx, uint8_t crc, int *r1)
{
    uint8_t tx[6 + RESP_BYTES], rx[6 + RESP_BYTES];
    tx[0] = 0x40u | idx;
    memset(&tx[1], 0, 4);
    tx[5] = crc;
    memset(&tx[6], 0xFF, RESP_BYTES);
    int rc = xfer(w, tx, rx, sizeof tx);
    if (rc != 0) return rc;
    *r1 = -1;
    for (size_t i = 6; i < sizeof rx; i++)
        if (!(rx[i] & 0x80u)) { *r1 = rx[i]; break; }
    return 0;
}

/* The line reads 0x00 while the card is busy and 0xFF once it lets go. */
static int busy_wait(wake_t *w, const uint8_t *first)
{
    uint8_t rx[BUSY_CHUNK];
    for (unsigned i = 0; i < BUSY_CHUNKS; i++) {
        uint8_t tx[BUSY_CHUNK];
        memset(tx, 0xFF, sizeof tx);
        if (i == 0 && first) tx[0] = *first;
        int rc = xfer(w, tx, rx, sizeof rx);
        if (rc != 0) return rc;
        if (rx[BUSY_CHUNK - 1] == 0xFF) return 0;
    }
    return 0;
}

static int cmd0_idle(wake_t *w, int *r1)
{
    int rc = clocks_high(w, PREAMBLE_BYTES);
    if (rc != 0) return rc;
    return command(w, 0, 0x95, r1);
}

int sd_wake_run(const sd_wake_io_t *io, bool force_full, sd_wake_result_t *out)
{
    sd_wake_result_t local = {0};
    wake_t w = { io, out ? out : &local };
    memset(w.res, 0, sizeof *w.res);

    if (!force_full) {
        int seen = 0;
        for (int i = 0; i < 2; i++) {
            int r1 = -1;
            int rc = cmd0_idle(&w, &r1);
            if (rc != 0) return rc;
            if (r1 == (int)R1_IDLE) seen++;
        }
        if (seen == 2) return 0;
    }

    w.res->full = true;
    int rc = clocks_high(&w, PREAMBLE_BYTES);
    if (rc != 0) return rc;

    uint8_t sink[BUSY_CHUNK];
    for (size_t left = DRAIN_BYTES; left; ) {
        size_t n = left < sizeof sink ? left : sizeof sink;
        rc = xfer(&w, NULL, sink, n);
        if (rc != 0) return rc;
        left -= n;
    }

    int r1 = -1;
    rc = command(&w, 12, 0x61, &r1);
    if (rc != 0) return rc;
    rc = busy_wait(&w, NULL);
    if (rc != 0) return rc;

    const uint8_t stop = STOP_TOKEN;
    rc = busy_wait(&w, &stop);
    if (rc != 0) return rc;

    for (unsigned i = 0; i < CMD0_TRIES; i++) {
        rc = cmd0_idle(&w, &r1);
        if (rc != 0) return rc;
        if (r1 == (int)R1_IDLE) return 0;
    }
    return w.res->heard ? -EIO : -ENODEV;
}
