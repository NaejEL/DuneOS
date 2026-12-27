#include "duneos/sd_card.h"

#include <errno.h>
#include <string.h>

#define ID_KHZ             400u
#define DEFAULT_SPEED_KHZ  25000u
#define HIGH_SPEED_KHZ     50000u
#define IF_COND            0x1AAu        /* 2.7-3.6 V and the check pattern of CMD8 */
#define OCR_CCS            0x40000000u
#define OCR_READY          0x80000000u
#define R1_IDLE            0x01u
#define ST_LOCKED          0x0100u
#define ST_WP_VIOLATION    0x2000u
#define ST_OUT_OF_RANGE    0x8000u
#define ST_HOPELESS        (ST_LOCKED | ST_WP_VIOLATION | ST_OUT_OF_RANGE)

#define TRIES              3u
/* Past this a failed command is not sent again: the caller waits, and so does the shared bus. */
#define RETRY_WINDOW_MS    1000u
#define READY_MS           2000u         /* ACMD41; the specification allows one second */
#define READY_POLL_MS      5u
#define ERASE_CHUNK        8192u

/* ---- commands -------------------------------------------------------------- */

static int command(duneos_sd_card_t *c, duneos_sd_cmd_t *cmd)
{
    cmd->r1 = 0xFF;
    cmd->value = 0;
    cmd->done = 0;
    return c->host->command(c->host->ctx, cmd);
}

static int simple(duneos_sd_card_t *c, uint8_t index, uint32_t arg, duneos_sd_rsp_t rsp, uint32_t *value,
                  uint8_t *r1)
{
    duneos_sd_cmd_t cmd = { .index = index, .arg = arg, .rsp = rsp };
    int rc = command(c, &cmd);
    if (value) *value = cmd.value;
    if (r1) *r1 = cmd.r1;
    return rc;
}

static int app_command(duneos_sd_card_t *c, uint8_t index, uint32_t arg, uint8_t *r1)
{
    int rc = simple(c, 55, 0, DUNEOS_SD_R1, NULL, r1);
    return rc ? rc : simple(c, index, arg, DUNEOS_SD_R1, NULL, r1);
}

/* CMD9, CMD10 and CMD6: a short block. It is read again on a bad CRC. */
static int read_register(duneos_sd_card_t *c, uint8_t index, uint32_t arg, uint8_t *buf, uint16_t len)
{
    int rc = 0;
    for (unsigned i = 0; i < TRIES; i++) {
        duneos_sd_cmd_t cmd = { .index = index, .arg = arg, .data = buf, .blklen = len, .blocks = 1 };
        rc = command(c, &cmd);
        if (rc == 0 || rc == -ENODEV || rc == -EOPNOTSUPP) break;
    }
    return rc;
}

/* The card answers CMD13 once it is no longer busy, and its error bits clear by being read. A card
 * that says "idle" was reset since: it knows nothing of the initialisation any more. */
static int status_locked(duneos_sd_card_t *c, uint16_t *status)
{
    uint8_t r1;
    uint32_t second;
    int rc = simple(c, 13, 0, DUNEOS_SD_R2, &second, &r1);
    *status = 0;
    if (rc == -ENODEV || rc == -ETIMEDOUT) return rc;
    *status = (uint16_t)(r1 | (second & 0xFFu) << 8);
    return r1 & R1_IDLE ? -ENODEV : rc;
}

/* ---- identification -------------------------------------------------------- */

int duneos_sd_csd_sectors(const uint8_t csd[16], uint64_t *sectors)
{
    switch (csd[0] >> 6) {
    case 0: {
        unsigned bl   = csd[5] & 0x0Fu;
        uint32_t size = (uint32_t)(csd[6] & 0x03u) << 10 | (uint32_t)csd[7] << 2 | csd[8] >> 6;
        unsigned mult = (csd[9] & 0x03u) << 1 | csd[10] >> 7;
        if (bl < 9 || bl > 11) return -EOPNOTSUPP;
        *sectors = (uint64_t)(size + 1) << (mult + 2 + bl - 9);
        return 0;
    }
    case 1:
        *sectors = ((uint64_t)((uint32_t)(csd[7] & 0x3Fu) << 16 | (uint32_t)csd[8] << 8 | csd[9]) + 1) * 1024u;
        return 0;
    default:
        return -EOPNOTSUPP;
    }
}

static int go_idle(duneos_sd_card_t *c)
{
    int rc = -ENODEV;
    for (unsigned i = 0; i < TRIES; i++) {
        uint8_t r1;
        rc = simple(c, 0, 0, DUNEOS_SD_R1, NULL, &r1);
        if (rc == 0 && r1 == R1_IDLE) return 0;
        if (rc == 0) rc = -EIO;
    }
    return rc;
}

static int wait_operational(duneos_sd_card_t *c, uint32_t arg)
{
    uint32_t t0 = c->host->now_ms(c->host->ctx);
    unsigned errors = 0;
    for (;;) {
        uint8_t r1;
        int rc = app_command(c, 41, arg, &r1);
        if (rc == 0 && !(r1 & R1_IDLE)) return 0;
        if (rc != 0 && ++errors == TRIES) return rc;
        if (c->host->now_ms(c->host->ctx) - t0 >= READY_MS) return -ETIMEDOUT;
        c->host->sleep_ms(c->host->ctx, READY_POLL_MS);
    }
}

/* CMD6 to the high-speed function. A card that lacks it stays at 25 MHz, which is no error. */
static bool switch_high_speed(duneos_sd_card_t *c)
{
    uint8_t st[64];
    if (!(c->csd[4] & 0x40u)) return false;              /* command class 10 */
    if (read_register(c, 6, 0x80FFFFF1u, st, sizeof st) != 0) return false;
    return (st[16] & 0x0Fu) == 1;
}

static int identify(duneos_sd_card_t *c, uint32_t max_khz)
{
    const duneos_sd_host_t *h = c->host;
    int rc = h->set_khz(h->ctx, ID_KHZ);
    if (rc < 0) return rc;
    if ((rc = go_idle(c)) != 0) return rc;

    /* A card of version 1 refuses CMD8, or does not answer it. */
    uint32_t word;
    bool v2 = false;
    rc = simple(c, 8, IF_COND, DUNEOS_SD_R3, &word, NULL);
    if (rc == 0) {
        if ((word & 0xFFFu) != IF_COND) return -EIO;
        v2 = true;
    } else if (rc != -EOPNOTSUPP && rc != -ENODEV) {
        return rc;
    }

    /* CRC on: what makes a half-received block harmless (see sd_card.h). */
    if ((rc = simple(c, 59, 1, DUNEOS_SD_R1, NULL, NULL)) != 0) return rc;
    if ((rc = wait_operational(c, v2 ? OCR_CCS : 0)) != 0) return rc;
    if ((rc = simple(c, 58, 0, DUNEOS_SD_R3, &word, NULL)) != 0) return rc;
    c->high_capacity = v2 && (word & OCR_READY) && (word & OCR_CCS);

    uint8_t cid[16];
    if ((rc = read_register(c, 10, 0, cid, sizeof cid)) != 0) return rc;
    memcpy(c->name, cid + 3, 5);
    c->name[5] = '\0';
    if ((rc = read_register(c, 9, 0, c->csd, sizeof c->csd)) != 0) return rc;
    if ((rc = duneos_sd_csd_sectors(c->csd, &c->sectors)) != 0) return rc;
    c->erase_unit = c->csd[10] & 0x40u ? 1u : ((c->csd[10] & 0x3Fu) << 1 | c->csd[11] >> 7) + 1u;
    if (!c->high_capacity && (rc = simple(c, 16, DUNEOS_SD_SECTOR, DUNEOS_SD_R1, NULL, NULL)) != 0) return rc;

    uint32_t khz = DEFAULT_SPEED_KHZ;
    if (max_khz > DEFAULT_SPEED_KHZ && switch_high_speed(c)) khz = HIGH_SPEED_KHZ;
    rc = h->set_khz(h->ctx, khz < max_khz ? khz : max_khz);
    if (rc < 0) return rc;
    c->khz = (uint32_t)rc;

    /* The registers must read the same at full speed. */
    uint8_t again[16];
    if ((rc = read_register(c, 10, 0, again, sizeof again)) != 0) return rc;
    return memcmp(cid, again, sizeof cid) == 0 ? 0 : -EIO;
}

int duneos_sd_card_init(duneos_sd_card_t *c, const duneos_sd_host_t *host, uint32_t max_khz)
{
    memset(c, 0, sizeof *c);
    c->host = host;
    int rc = host->begin(host->ctx);
    if (rc != 0) return rc;
    rc = identify(c, max_khz);
    host->end(host->ctx);
    return rc;
}

/* ---- sectors --------------------------------------------------------------- */

static int range_ok(const duneos_sd_card_t *c, uint64_t lba, uint64_t count)
{
    return count <= c->sectors && lba <= c->sectors - count ? 0 : -EINVAL;
}

static uint32_t address(const duneos_sd_card_t *c, uint64_t lba)
{
    return (uint32_t)(c->high_capacity ? lba : lba * DUNEOS_SD_SECTOR);
}

/* One chunk, and what follows a failure: the status, which waits for the card to be ready and
 * clears its error bits, then the command again. A write restarts from its first sector, since a
 * sector the card took may still have failed to be stored; a read from the last good one. */
static int move_chunk(duneos_sd_card_t *c, uint8_t *buf, uint64_t lba, uint32_t n, bool write)
{
    uint32_t t0 = c->host->now_ms(c->host->ctx);
    for (unsigned attempt = 1;; attempt++) {
        duneos_sd_cmd_t cmd = {
            .index  = (uint8_t)((write ? 24 : 17) + (n > 1)),
            .arg    = address(c, lba),
            .write  = write,
            .data   = buf,
            .blocks = n,
            .blklen = DUNEOS_SD_SECTOR,
        };
        int err = command(c, &cmd);
        if (err == 0 && !write) return 0;

        uint16_t status;
        int alive = status_locked(c, &status);
        if (err == 0 && alive == 0 && status == 0) return 0;
        if (alive != 0) err = alive;
        else if (err == 0) err = -EIO;
        c->last = (duneos_sd_failure_t){ cmd.index, err, status, cmd.arg };

        if (alive == -ENODEV || alive == -ETIMEDOUT || attempt == TRIES || (status & ST_HOPELESS) ||
            c->host->now_ms(c->host->ctx) - t0 >= RETRY_WINDOW_MS)
            return err;
        c->retries++;
        if (!write) {
            buf += cmd.done * DUNEOS_SD_SECTOR;
            lba += cmd.done;
            n   -= cmd.done;
            if (n == 0) return 0;
        }
    }
}

static int move(duneos_sd_card_t *c, uint8_t *buf, uint64_t lba, uint32_t count, bool write)
{
    int rc = range_ok(c, lba, count);
    while (rc == 0 && count) {
        uint32_t n = count < DUNEOS_SD_CHUNK ? count : DUNEOS_SD_CHUNK;
        rc = c->host->begin(c->host->ctx);
        if (rc != 0) break;
        rc = move_chunk(c, buf, lba, n, write);
        c->host->end(c->host->ctx);
        buf += n * DUNEOS_SD_SECTOR;
        lba += n;
        count -= n;
    }
    return rc;
}

int duneos_sd_card_read(duneos_sd_card_t *c, void *buf, uint64_t lba, uint32_t count)
{
    return move(c, buf, lba, count, false);
}

int duneos_sd_card_write(duneos_sd_card_t *c, const void *buf, uint64_t lba, uint32_t count)
{
    return move(c, (uint8_t *)(uintptr_t)buf, lba, count, true);
}

static int erase_chunk(duneos_sd_card_t *c, uint64_t lba, uint32_t n)
{
    int rc = simple(c, 32, address(c, lba), DUNEOS_SD_R1, NULL, NULL);
    if (rc == 0) rc = simple(c, 33, address(c, lba + n - 1), DUNEOS_SD_R1, NULL, NULL);
    if (rc == 0) rc = simple(c, 38, 0, DUNEOS_SD_R1B, NULL, NULL);
    uint16_t status;
    int alive = status_locked(c, &status);
    if (alive != 0) rc = alive;
    else if (rc == 0 && status != 0) rc = -EIO;
    if (rc != 0) c->last = (duneos_sd_failure_t){ 38, rc, status, address(c, lba) };
    return rc;
}

int duneos_sd_card_erase(duneos_sd_card_t *c, uint64_t lba, uint64_t count)
{
    int rc = range_ok(c, lba, count);
    if (rc == 0 && (lba % c->erase_unit || count % c->erase_unit)) rc = -EINVAL;
    uint32_t step = ERASE_CHUNK / c->erase_unit * c->erase_unit;
    while (rc == 0 && count) {
        uint32_t n = count < step ? (uint32_t)count : step;
        rc = c->host->begin(c->host->ctx);
        if (rc != 0) break;
        rc = erase_chunk(c, lba, n);
        c->host->end(c->host->ctx);
        lba += n;
        count -= n;
    }
    return rc;
}

int duneos_sd_card_status(duneos_sd_card_t *c, uint16_t *status)
{
    uint16_t st = 0;
    int rc = c->host->begin(c->host->ctx);
    if (rc == 0) {
        rc = status_locked(c, &st);
        c->host->end(c->host->ctx);
    }
    if (status) *status = st;
    return rc;
}
