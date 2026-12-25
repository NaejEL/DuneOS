#include "duneos/sd_wake.h"

#include <errno.h>
#include <string.h>

#define PREAMBLE_BYTES  10u
#define DRAIN_BYTES     528u
#define BLOCK_BYTES     515u
#define CMD0_TRIES      8u
#define R1_IDLE         0x01u
#define STOP_TOKEN      0xFDu
#define BLOCK_TOKEN     0xFEu
#define GATE_BYTES      8u
#define GATE_TAIL       4u
#define RESP_BYTES      8u

typedef struct {
    const sd_wake_io_t *io;
    sd_wake_result_t   *res;
    unsigned            busy_left;
} wake_t;

static int clocks_high(wake_t *w, size_t n)
{
    if (w->res->bytes + n > SD_WAKE_MAX_BYTES) return -ETIMEDOUT;
    w->res->bytes += (uint32_t)n;
    return w->io->clocks_cs_high(w->io->ctx, n);
}

static int xfer(wake_t *w, const uint8_t *tx, size_t tx_len, uint8_t *rx, size_t n)
{
    if (w->res->bytes + n > SD_WAKE_MAX_BYTES) return -ETIMEDOUT;
    w->res->bytes += (uint32_t)n;
    int rc = w->io->xfer(w->io->ctx, tx, tx_len, rx, n);
    if (rc == 0 && rx) {
        for (size_t i = 0; i < n; i++) {
            if (rx[i] != 0xFF) w->res->heard = true;
            if (rx[i] != 0x00) w->res->nonzero = true;
        }
    }
    return rc;
}

/* The R1 of a command is the first byte with bit 7 clear in the bytes after it. */
static int command(wake_t *w, uint8_t idx, uint8_t crc, int *r1)
{
    uint8_t tx[6], rx[6 + RESP_BYTES];
    tx[0] = 0x40u | idx;
    memset(&tx[1], 0, 4);
    tx[5] = crc;
    int rc = xfer(w, tx, sizeof tx, rx, sizeof rx);
    if (rc != 0) return rc;
    *r1 = -1;
    for (size_t i = 6; i < sizeof rx; i++)
        if (!(rx[i] & 0x80u)) { *r1 = rx[i]; break; }
    return 0;
}

/* The line reads 0x00 while the card is busy and 0xFF once it lets go. The budget is
 * shared by every wait of the run, so the whole run stays inside SD_WAKE_MAX_BYTES. */
static int busy_wait(wake_t *w, const uint8_t *first)
{
    uint8_t rx[SD_WAKE_BUSY_CHUNK];
    while (w->busy_left) {
        w->busy_left--;
        int rc = xfer(w, first, first ? 1 : 0, rx, sizeof rx);
        first = NULL;
        if (rc != 0) return rc;
        if (rx[SD_WAKE_BUSY_CHUNK - 1] == 0xFF) return 0;
    }
    return -EBUSY;
}

/* Never let a command reach a card that signals busy: a CMD0 there aborts a
 * programming cycle. The last four of eight bytes at 0x00 mean busy (or a line held
 * low); a card that pulls the line low a byte or two late still shows it there. */
static int gate(wake_t *w)
{
    uint8_t rx[GATE_BYTES];
    int rc = xfer(w, NULL, 0, rx, sizeof rx);
    if (rc != 0) return rc;
    for (size_t i = sizeof rx - GATE_TAIL; i < sizeof rx; i++)
        if (rx[i]) return 0;
    return busy_wait(w, NULL);
}

static int cmd0_idle(wake_t *w, int *r1)
{
    int rc = clocks_high(w, PREAMBLE_BYTES);
    if (rc == 0) rc = gate(w);
    if (rc != 0) return rc;
    return command(w, 0, 0x95, r1);
}

static int cmd0_until_idle(wake_t *w)
{
    int r1 = -1;
    for (unsigned i = 0; i < CMD0_TRIES; i++) {
        int rc = cmd0_idle(w, &r1);
        if (rc != 0) return rc;
        if (r1 == (int)R1_IDLE) return 0;
    }
    return -EIO;
}

bool sd_wake_mount_may_proceed(int rc, const sd_wake_result_t *r, bool power_on_boot)
{
    if (rc != -EBUSY) return true;
    return power_on_boot && !r->nonzero;
}

int sd_wake_run(const sd_wake_io_t *io, bool force_full, sd_wake_result_t *out)
{
    sd_wake_result_t local = {0};
    wake_t w = { io, out ? out : &local, SD_WAKE_BUSY_CHUNKS };
    memset(w.res, 0, sizeof *w.res);
    int rc, r1 = -1;

    if (!force_full) {
        /* Some healthy cards miss the first CMD0 after a long idle: only the second counts. */
        for (int i = 0; i < 2; i++) {
            rc = cmd0_idle(&w, &r1);
            if (rc != 0) return rc;
        }
        if (r1 == (int)R1_IDLE) return 0;
    }

    w.res->full = true;
    rc = clocks_high(&w, PREAMBLE_BYTES);
    if (rc != 0) return rc;
    rc = xfer(&w, NULL, 0, NULL, DRAIN_BYTES);
    if (rc != 0) return rc;

    rc = command(&w, 12, 0x61, &r1);
    if (rc != 0) return rc;
    rc = gate(&w);
    if (rc != 0) return rc;

    const uint8_t stop = STOP_TOKEN;
    rc = busy_wait(&w, &stop);
    if (rc != 0) return rc;

    rc = cmd0_until_idle(&w);
    if (rc == -EIO && !w.res->heard) {
        /* Last resort: the line never left 0xFF and CMD0 got no answer. A card that answered
         * CMD24 and waits for its token takes this block, and its CRC16 rejects it. */
        const uint8_t token = BLOCK_TOKEN;
        rc = xfer(&w, &token, 1, NULL, BLOCK_BYTES);
        if (rc != 0) return rc;
        rc = cmd0_until_idle(&w);
    }
    return rc == -EIO && !w.res->heard ? -ENODEV : rc;
}
