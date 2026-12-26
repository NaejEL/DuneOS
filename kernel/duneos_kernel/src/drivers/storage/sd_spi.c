#include "duneos/sd_spi.h"

#include <errno.h>
#include <string.h>

#define TOKEN_BLOCK        0xFEu
#define TOKEN_MULTI_WRITE  0xFCu
#define TOKEN_STOP_WRITE   0xFDu
#define R1_NONE            0x80u
#define R1_CRC             0x08u
#define R1_ILLEGAL         0x04u
#define R1_ERRORS          0x7Eu

#define FRAME       6u
#define R1_WITHIN   8u                 /* bytes after the frame */
#define POLL        8u
#define SCAN        (R1_WITHIN + POLL)
/* A block, its CRC16 and its answer: what completes any block the card is inside of. */
#define DRAIN       528u
/* How long a wait looks at the line before it sleeps, a millisecond at a time. A card takes much
 * the same time to find a sector, or to store one, each time, and it is one to three milliseconds:
 * such a wait sleeps the time the last ones took, then looks, so it neither misses the end by a
 * tick nor holds the core. */
#define SPIN_US         300u
#define SPIN_HABIT_US   1500u
#define HABIT_MAX_US    20000u
#define STUCK_MS    100u
/* The first byte of a block; the specification says 100 ms. */
#define ACCESS_MS   500u

enum { CUT_NONE, CUT_OTHER, CUT_WRITE, CUT_MULTI_WRITE };

uint8_t duneos_sd_crc7(const uint8_t *p, size_t n)
{
    uint32_t crc = 0;
    while (n--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++) crc = (crc << 1 ^ (crc & 0x80u ? 0x12u : 0)) & 0xFFu;
    }
    return (uint8_t)(crc >> 1);
}

uint16_t duneos_sd_crc16(const uint8_t *p, size_t n)
{
    uint32_t crc = 0;
    while (n--) {
        uint32_t x = (crc >> 8 ^ *p++) & 0xFFu;
        x ^= x >> 4;
        crc = (crc << 8 ^ x << 12 ^ x << 5 ^ x) & 0xFFFFu;
    }
    return (uint16_t)crc;
}

void duneos_sd_spi_init(duneos_sd_spi_t *s, const duneos_sd_spi_io_t *io)
{
    memset(s, 0, sizeof *s);
    s->io = io;
}

/* ---- the wire -------------------------------------------------------------- */

static int xfer(duneos_sd_spi_t *s, const uint8_t *tx, uint8_t *rx, size_t n)
{
    return s->io->xfer(s->io->ctx, tx, rx, n);
}

/* n bytes from the card. What it sends lands on what it is sent: 0xFF. */
static int receive(duneos_sd_spi_t *s, uint8_t *buf, size_t n)
{
    memset(buf, 0xFF, n);
    return xfer(s, buf, buf, n);
}

static uint32_t elapsed_us(const duneos_sd_spi_t *s, uint32_t since)
{
    return s->io->now_us(s->io->ctx) - since;
}

/* Between two looks at the card. -ETIMEDOUT when this wait, or the whole command, is over. */
static int still_time(duneos_sd_spi_t *s, uint32_t since, uint32_t limit_ms, uint32_t spin_us)
{
    uint32_t waited = elapsed_us(s, since);
    if (waited >= limit_ms * 1000u || elapsed_us(s, s->t0_us) >= DUNEOS_SD_SPI_TOTAL_MS * 1000u)
        return -ETIMEDOUT;
    if (waited >= spin_us) s->io->sleep_ms(s->io->ctx, 1);
    return 0;
}

/* What a wait took, for the next one of its kind. One that was over after the sleep took less than
 * expected, by an unknown time; one stall says little of the next wait. */
static void learn(uint16_t *habit, uint32_t us, bool looked)
{
    uint32_t h = *habit;
    if (!looked) h = h * 3u / 4u;
    else if (us < h) h = (h + us) / 2u;
    else h += (us - h < 1000u ? us - h : 1000u) / 2u;
    *habit = (uint16_t)(h < HABIT_MAX_US ? h : HABIT_MAX_US);
}

/* The line is low while the card stores, high when it takes a command again. habit: the kind of
 * wait it is, NULL for one that is usually over at once. */
static int wait_ready(duneos_sd_spi_t *s, uint16_t *habit)
{
    uint8_t b[POLL];
    uint32_t since = s->io->now_us(s->io->ctx);
    uint32_t limit = s->stuck ? STUCK_MS : DUNEOS_SD_SPI_WAIT_MS;
    uint32_t doze = habit ? *habit / 1000u : 0;
    uint32_t spin = habit ? doze * 1000u + SPIN_HABIT_US : SPIN_US;
    for (unsigned looks = 0;; looks++) {
        int rc = receive(s, b, sizeof b);
        if (rc != 0) return rc;
        if (b[POLL - 1] == 0xFF) {
            s->stuck = false;
            if (habit) learn(habit, elapsed_us(s, since), looks != 1 || !doze);
            return 0;
        }
        if (looks == 0 && doze) s->io->sleep_ms(s->io->ctx, doze);
        if ((rc = still_time(s, since, limit, spin)) != 0) {
            s->stuck = true;
            return rc;
        }
    }
}

/* ---- commands -------------------------------------------------------------- */

/* Sends the frame and finds R1. What followed R1 in the same transfer is left in rest[]. */
static int frame(duneos_sd_spi_t *s, uint8_t index, uint32_t arg, uint8_t *r1, uint8_t rest[SCAN], size_t *have)
{
    uint8_t b[FRAME + SCAN];
    memset(b, 0xFF, sizeof b);
    b[0] = (uint8_t)(0x40u | index);
    b[1] = (uint8_t)(arg >> 24);
    b[2] = (uint8_t)(arg >> 16);
    b[3] = (uint8_t)(arg >> 8);
    b[4] = (uint8_t)arg;
    b[5] = (uint8_t)(duneos_sd_crc7(b, 5) << 1 | 1u);
    int rc = xfer(s, b, b, sizeof b);
    if (rc != 0) return rc;

    /* CMD12: the byte after the frame is the end of the block it interrupts. */
    size_t first = index == 12 ? FRAME + 1 : FRAME;
    for (size_t i = first; i < FRAME + R1_WITHIN + 1; i++) {
        if (b[i] & R1_NONE) continue;
        *r1 = b[i];
        *have = sizeof b - i - 1;
        memcpy(rest, b + i + 1, *have);
        return 0;
    }
    return -ENODEV;
}

static int judge(uint8_t r1)
{
    if (!(r1 & R1_ERRORS)) return 0;
    if (r1 & R1_CRC) return -EILSEQ;
    return r1 & R1_ILLEGAL ? -EOPNOTSUPP : -EIO;
}

/* ---- data ------------------------------------------------------------------ */

/* Leaves the first bytes of the block in b[0..have). */
static int find_token(duneos_sd_spi_t *s, uint8_t b[SCAN], size_t *have, bool first)
{
    uint32_t since = s->io->now_us(s->io->ctx);
    uint32_t doze = first ? s->access_us / 1000u : 0;
    unsigned looks = 0;
    for (;; looks++) {
        for (size_t i = 0; i < *have; i++) {
            if (b[i] == 0xFF) continue;
            /* 0000xxxx is the card's error token; anything else is not a card in step with us. */
            if (b[i] != TOKEN_BLOCK) return b[i] & 0xF0u ? -EILSEQ : -EIO;
            *have -= i + 1;
            memmove(b, b + i + 1, *have);
            if (first) learn(&s->access_us, elapsed_us(s, since), looks != 1 || !doze);
            return 0;
        }
        if (looks == 0 && doze) s->io->sleep_ms(s->io->ctx, doze);
        int rc = still_time(s, since, ACCESS_MS, doze * 1000u + SPIN_HABIT_US);
        if (rc == 0) rc = receive(s, b, POLL);
        if (rc != 0) return rc;
        *have = POLL;
    }
}

static int read_blocks(duneos_sd_spi_t *s, duneos_sd_cmd_t *c, uint8_t b[SCAN], size_t have)
{
    for (; c->done < c->blocks; c->done++) {
        uint8_t *dst = c->data + c->done * c->blklen;
        int rc = find_token(s, b, &have, c->done == 0);
        if (rc != 0) return rc;
        memcpy(dst, b, have);
        if ((rc = receive(s, dst + have, c->blklen - have)) != 0) return rc;

        /* The CRC16, and a look at the next token when a block follows. */
        size_t tail = c->done + 1 < c->blocks ? POLL : 2;
        if ((rc = receive(s, b, tail)) != 0) return rc;
        if (s->crc_on && duneos_sd_crc16(dst, c->blklen) != (uint16_t)(b[0] << 8 | b[1])) return -EILSEQ;
        have = tail - 2;
        memmove(b, b + 2, have);
    }
    if (c->blocks == 1) return 0;
    uint8_t r1;
    int rc = frame(s, 12, 0, &r1, b, &have);
    return rc ? rc : wait_ready(s, &s->stop_us);
}

static int write_blocks(duneos_sd_spi_t *s, duneos_sd_cmd_t *c)
{
    bool multi = c->blocks > 1;
    for (; c->done < c->blocks; c->done++) {
        const uint8_t *src = c->data + c->done * c->blklen;
        const uint8_t start[2] = { 0xFF, multi ? TOKEN_MULTI_WRITE : TOKEN_BLOCK };
        uint16_t crc = duneos_sd_crc16(src, c->blklen);
        uint8_t end[6] = { (uint8_t)(crc >> 8), (uint8_t)crc, 0xFF, 0xFF, 0xFF, 0xFF };
        int rc = xfer(s, start, NULL, sizeof start);
        if (rc == 0) rc = xfer(s, src, NULL, c->blklen);
        if (rc == 0) rc = xfer(s, end, end, sizeof end);
        if (rc != 0) return rc;

        size_t i = 2;
        while (i < sizeof end && (end[i] & 0x11u) != 0x01u) i++;
        if (i == sizeof end) return -EILSEQ;
        switch (end[i] >> 1 & 0x07u) {
        case 2:  break;
        case 5:  return -EILSEQ;       /* the card saw a bad CRC16 */
        default: return -EIO;
        }
        if (end[sizeof end - 1] != 0xFF && (rc = wait_ready(s, multi ? NULL : &s->store_us)) != 0) return rc;
    }
    if (!multi) return 0;
    const uint8_t stop[2] = { TOKEN_STOP_WRITE, 0xFF };
    int rc = xfer(s, stop, NULL, sizeof stop);
    return rc ? rc : wait_ready(s, &s->store_us);
}

/* ---- recovery -------------------------------------------------------------- */

static int filler(duneos_sd_spi_t *s, size_t n)
{
    static const uint8_t ff[48] = { [0 ... 47] = 0xFF };
    int rc = 0;
    while (rc == 0 && n) {
        size_t k = n < sizeof ff ? n : sizeof ff;
        rc = xfer(s, ff, NULL, k);
        n -= k;
    }
    return rc;
}

static int probe(duneos_sd_spi_t *s)
{
    uint8_t rest[SCAN], r1;
    size_t have;
    int rc = frame(s, 13, 0, &r1, rest, &have);
    if (rc == 0) s->held |= (uint16_t)(r1 | rest[0] << 8);
    return rc;
}

static int end_block(duneos_sd_spi_t *s)
{
    int rc = filler(s, DRAIN);
    if (rc != 0) return rc;
    if (s->cut == CUT_MULTI_WRITE) {
        /* A card that is storing the last block does not see the token. */
        if ((rc = wait_ready(s, NULL)) != 0) return rc;
        const uint8_t stop[2] = { TOKEN_STOP_WRITE, 0xFF };
        rc = xfer(s, stop, NULL, sizeof stop);
    } else if (s->cut == CUT_OTHER) {
        uint8_t rest[SCAN], r1;
        size_t have;
        rc = frame(s, 12, 0, &r1, rest, &have);
        if (rc == -ENODEV) rc = 0;
    }
    return rc ? rc : wait_ready(s, NULL);
}

static int recover(duneos_sd_spi_t *s)
{
    s->recoveries++;
    int rc = end_block(s);
    if (rc == 0) rc = probe(s);
    if (rc == -ENODEV && s->crc_on && s->cut != CUT_OTHER) {
        /* It took the write command, whose answer was lost, and waits for a block: give it one it
         * rejects. The CRC16 of 512 bytes of 0xFF is not 0xFFFF. */
        const uint8_t token = s->cut == CUT_MULTI_WRITE ? TOKEN_MULTI_WRITE : TOKEN_BLOCK;
        rc = xfer(s, &token, NULL, 1);
        if (rc == 0) rc = end_block(s);
        if (rc == 0) rc = probe(s);
    }
    if (rc == 0) s->cut = CUT_NONE;
    return rc;
}

/* ---- one command ----------------------------------------------------------- */

static int run(duneos_sd_spi_t *s, duneos_sd_cmd_t *c)
{
    uint8_t rest[SCAN];
    size_t have;
    int rc = frame(s, c->index, c->arg, &c->r1, rest, &have);
    if (rc != 0) return rc;
    if (c->rsp == DUNEOS_SD_R2) {
        c->value = rest[0];
        if (s->held) {
            c->r1    |= (uint8_t)s->held;
            c->value |= s->held >> 8;
            s->held = 0;
        }
        return 0;
    }
    if ((rc = judge(c->r1)) != 0) return rc;
    if (c->rsp == DUNEOS_SD_R3)
        c->value = (uint32_t)rest[0] << 24 | (uint32_t)rest[1] << 16 | (uint32_t)rest[2] << 8 | rest[3];
    if (c->rsp == DUNEOS_SD_R1B) return wait_ready(s, NULL);
    if (!c->blocks) return 0;
    return c->write ? write_blocks(s, c) : read_blocks(s, c, rest, have);
}

static uint8_t cut_by(const duneos_sd_cmd_t *c, int rc)
{
    if (rc == 0 || (!c->blocks && (rc == -EOPNOTSUPP || rc == -EIO || rc == -ENODEV))) return CUT_NONE;
    if (!c->write) return CUT_OTHER;
    return c->blocks > 1 ? CUT_MULTI_WRITE : CUT_WRITE;
}

int duneos_sd_spi_command(duneos_sd_spi_t *s, duneos_sd_cmd_t *c)
{
    static const uint8_t ff = 0xFF;
    int rc = 0;
    s->t0_us = s->io->now_us(s->io->ctx);
    if (c->index == 0) {
        s->cut = CUT_NONE;
        s->crc_on = false;
        s->held = 0;
        s->io->select(s->io->ctx, false);
        rc = filler(s, 10);
    }
    s->io->select(s->io->ctx, true);
    if (rc == 0 && s->cut != CUT_NONE) rc = recover(s);
    /* A card just powered does not drive the line before its first CMD0: nothing to wait for. */
    if (rc == 0 && c->index != 0) rc = wait_ready(s, NULL);
    if (rc == 0) {
        rc = run(s, c);
        if (rc == -ENODEV && c->index == 13) {
            /* Not gone yet: a multi-block write whose stop token was damaged hears no command. */
            s->cut = s->wrote != CUT_NONE ? s->wrote : CUT_OTHER;
            rc = recover(s);
            if (rc == 0) rc = run(s, c);
        } else {
            s->cut = cut_by(c, rc);
        }
        s->wrote = !c->write ? CUT_NONE : c->blocks > 1 ? CUT_MULTI_WRITE : CUT_WRITE;
        if (rc == 0 && c->index == 59) s->crc_on = c->arg & 1u;
    }
    s->io->select(s->io->ctx, false);
    (void)xfer(s, &ff, NULL, 1);       /* the card lets go of the line eight clocks after */
    return rc;
}
