#include "duneos/sd_native.h"

#include "duneos/hal_sdmmc.h"
#include "duneos/osal.h"

#include <errno.h>
#include <string.h>

/* The card's status word, as every R1 brings it. */
#define STATUS_OUT_OF_RANGE  (1u << 31)
#define STATUS_ADDRESS       (1u << 30)
#define STATUS_BLOCK_LEN     (1u << 29)
#define STATUS_ERASE_SEQ     (1u << 28)
#define STATUS_ERASE_PARAM   (1u << 27)
#define STATUS_WP_VIOLATION  (1u << 26)
#define STATUS_LOCKED        (1u << 25)
#define STATUS_LOCK_FAILED   (1u << 24)
#define STATUS_CRC           (1u << 23)
#define STATUS_ILLEGAL       (1u << 22)
#define STATUS_ECC           (1u << 21)
#define STATUS_CONTROLLER    (1u << 20)
#define STATUS_ERROR         (1u << 19)
#define STATUS_CSD_OVERWRITE (1u << 16)
#define STATUS_WP_SKIP       (1u << 15)
#define STATUS_ERASE_RESET   (1u << 13)
#define STATUS_STATE(s)      ((s) >> 9 & 0xFu)
#define STATUS_READY         (1u << 8)
#define STATUS_APP           (1u << 5)
#define STATUS_ERRORS        (0xFFF90000u | STATUS_WP_SKIP | STATUS_ERASE_RESET)    /* not CARD_ECC_DISABLED, nor the state */
enum { ST_IDLE, ST_READY, ST_IDENT, ST_STANDBY, ST_TRANSFER, ST_DATA, ST_RECEIVE, ST_PROGRAM };

#define R1_IDLE     0x01u
#define R1_ILLEGAL  0x04u
#define R1_CRC      0x08u

#define QUICK_LOOKS 4u          /* at a busy card before it is left alone for a millisecond */

/* The same faults in SPI mode's bits, which sd_card.c judges by. */
static uint8_t r1_of(uint32_t cs)
{
    return (uint8_t)((cs & STATUS_ERASE_RESET ? 0x02u : 0) | (cs & STATUS_ILLEGAL ? R1_ILLEGAL : 0) | (cs & STATUS_CRC ? R1_CRC : 0) |
                     (cs & STATUS_ERASE_SEQ ? 0x10u : 0) | (cs & STATUS_ADDRESS ? 0x20u : 0) | (cs & STATUS_BLOCK_LEN ? 0x40u : 0));
}

static uint32_t second_of(uint32_t cs)
{
    return (cs & STATUS_LOCKED ? 0x01u : 0) | (cs & (STATUS_WP_SKIP | STATUS_LOCK_FAILED) ? 0x02u : 0) | (cs & STATUS_ERROR ? 0x04u : 0) |
           (cs & STATUS_CONTROLLER ? 0x08u : 0) | (cs & STATUS_ECC ? 0x10u : 0) | (cs & STATUS_WP_VIOLATION ? 0x20u : 0) |
           (cs & STATUS_ERASE_PARAM ? 0x40u : 0) | (cs & (STATUS_OUT_OF_RANGE | STATUS_CSD_OVERWRITE) ? 0x80u : 0);
}

static int plain(duneos_sd_native_t *s, uint8_t index, uint32_t arg, duneos_sdmmc_answer_t answer, uint32_t reply[4])
{
    duneos_sdmmc_xfer_t t = { .index = index, .arg = arg, .answer = (uint8_t)answer, .ms = 100 };
    int rc = duneos_hal_sdmmc_transfer(s->slot, &t);
    memcpy(reply, t.reply, sizeof t.reply);
    return rc;
}

/* CMD13 until the card has stored what it took, and stopped sending what nobody reads any more. Its error
 * bits are cleared by the reading: they are collected. */
static int settle(duneos_sd_native_t *s, uint32_t *status)
{
    uint32_t t0 = s->host.now_ms(s), errors = 0, r[4];
    for (unsigned look = 0;; look++) {
        int rc = plain(s, 13, s->rca, DUNEOS_SDMMC_SHORT, r);
        if (rc != 0) return rc;
        errors |= r[0] & STATUS_ERRORS;
        unsigned state = STATUS_STATE(r[0]);
        if (state != ST_DATA && state != ST_RECEIVE && state != ST_PROGRAM && (r[0] & STATUS_READY || state < ST_TRANSFER)) break;
        if (state == ST_DATA || state == ST_RECEIVE) (void)plain(s, 12, 0, DUNEOS_SDMMC_SHORT, r);
        if (s->host.now_ms(s) - t0 >= DUNEOS_SD_NATIVE_BUSY_MS) return -ETIMEDOUT;
        if (look >= QUICK_LOOKS) s->host.sleep_ms(s, 1);
    }
    *status = errors | (r[0] & ~STATUS_ERRORS);
    return 0;
}

static int judge(duneos_sd_cmd_t *cmd, uint32_t cs)
{
    cmd->r1 = r1_of(cs);
    if (cmd->r1 & R1_ILLEGAL) return -EOPNOTSUPP;
    if (cmd->r1 & R1_CRC) return -EILSEQ;
    return cs & STATUS_ERRORS & ~STATUS_LOCKED ? -EIO : 0;
}

static int data(duneos_sd_native_t *s, duneos_sd_cmd_t *cmd)
{
    uint32_t total = cmd->blocks, most = DUNEOS_SDMMC_BYTES_MAX / cmd->blklen;
    if (!duneos_hal_sdmmc_direct(cmd->data, (size_t)total * cmd->blklen)) most = DUNEOS_SDMMC_BOUNCE / cmd->blklen;
    bool sectors = cmd->index == 17 || cmd->index == 18 || cmd->index == 24 || cmd->index == 25;
    uint32_t t0 = s->host.now_ms(s);
    while (cmd->done < total) {
        if (s->host.now_ms(s) - t0 > DUNEOS_SD_NATIVE_PARTS_MS) return -ETIMEDOUT;
        uint32_t n = total - cmd->done < most ? total - cmd->done : most;
        duneos_sdmmc_xfer_t t = {
            .index  = sectors ? (uint8_t)((cmd->write ? 24 : 17) + (n > 1)) : cmd->index,
            .answer = DUNEOS_SDMMC_SHORT,
            .write  = cmd->write,
            .stop   = sectors && n > 1,
            .arg    = cmd->arg + (sectors ? cmd->done * (s->by_sector ? 1u : cmd->blklen) : 0),
            .data   = cmd->data + (size_t)cmd->done * cmd->blklen,
            .blocks = n,
            .blklen = cmd->blklen,
            .ms     = DUNEOS_SD_NATIVE_XFER_MS,
        };
        int rc = duneos_hal_sdmmc_transfer(s->slot, &t);
        /* An error met while storing comes with the answer to CMD12, which clears it. After the last sector
         * of the card that answer says "out of range", and means nothing. */
        uint32_t said = t.reply[0] | (rc == 0 && t.stop ? t.reply[1] & ~STATUS_OUT_OF_RANGE : 0);
        int why = judge(cmd, said);
        if (why != 0) {
            s->seen |= said & STATUS_ERRORS;
            rc = why;                   /* the card's reason, rather than what became of the data */
        }
        if (rc != 0) {
            uint32_t cs;                /* it may still be sending, or waiting for more */
            if (rc != -EPERM && settle(s, &cs) == 0) s->seen |= cs & STATUS_ERRORS;
            return rc;
        }
        cmd->done += n;
        /* between two parts of one write the card stores: the caller only waits after the last */
        if (cmd->write && cmd->done < total) {
            uint32_t cs;
            if ((rc = settle(s, &cs)) != 0) return rc;
            s->seen |= cs & STATUS_ERRORS;
            if (s->seen) return -EIO;
        }
    }
    return 0;
}

static int native_command(void *ctx, duneos_sd_cmd_t *cmd)
{
    duneos_sd_native_t *s = ctx;
    bool app = s->app;
    s->app = cmd->index == 55;
    cmd->r1 = 0;
    uint32_t r[4] = { 0 }, cs;
    int rc;
    switch (cmd->index) {
    case 0:
        s->by_sector = false;
        s->rca = s->seen = 0;
        return plain(s, 0, 0, DUNEOS_SDMMC_NONE, r);
    case 2: case 9:                         /* the registers come in the answer */
        rc = plain(s, cmd->index, cmd->arg, DUNEOS_SDMMC_LONG, r);
        for (unsigned i = 0; rc == 0 && i < 16; i++) cmd->data[i] = (uint8_t)(r[3 - i / 4] >> (24 - 8 * (i % 4)));
        return rc;
    case 3: case 8:
        rc = plain(s, cmd->index, cmd->arg, DUNEOS_SDMMC_SHORT, r);
        cmd->value = r[0];
        if (cmd->index == 3 && rc == 0) s->rca = r[0] & 0xFFFF0000u;
        return rc;
    case 13:
        rc = settle(s, &cs);
        if (rc != 0) return rc;
        cs |= s->seen;
        s->seen = 0;
        cmd->r1 = r1_of(cs) | (STATUS_STATE(cs) < ST_STANDBY ? R1_IDLE : 0);
        cmd->value = second_of(cs);
        return 0;
    case 41:
        if (!app) break;
        rc = plain(s, 41, cmd->arg, DUNEOS_SDMMC_SHORT_PLAIN, r);
        cmd->value = r[0];
        s->by_sector = r[0] >> 30 & 1u;
        return rc;
    default:
        break;
    }
    if (cmd->data) return data(s, cmd);
    if (cmd->index == 55) {
        /* it also brings the refusal of a CMD8 the card did not know */
        rc = plain(s, 55, cmd->arg, DUNEOS_SDMMC_SHORT, r);
        return rc != 0 ? rc : r[0] & STATUS_APP ? 0 : -EIO;
    }
    rc = plain(s, cmd->index, cmd->arg, DUNEOS_SDMMC_SHORT, r);
    if (rc == 0) rc = judge(cmd, r[0]);
    return rc;                              /* R1B: sd_card.c asks for the status next, which waits */
}

static int native_begin(void *ctx)
{
    duneos_sd_native_t *s = ctx;
    return s->begin ? s->begin(s->ctx) : 0;
}

static void native_end(void *ctx)
{
    duneos_sd_native_t *s = ctx;
    if (s->end) s->end(s->ctx);
}

static int native_khz(void *ctx, uint32_t khz)       { return duneos_hal_sdmmc_set_khz(((duneos_sd_native_t *)ctx)->slot, khz); }
static int native_lines(void *ctx, unsigned lines)   { return duneos_hal_sdmmc_set_lines(((duneos_sd_native_t *)ctx)->slot, lines); }
static uint32_t native_now(void *ctx)                { (void)ctx; return osal_uptime_ms(); }
static void native_sleep(void *ctx, uint32_t ms)     { (void)ctx; osal_delay_ms(ms); }

void duneos_sd_native_init(duneos_sd_native_t *s, unsigned slot, unsigned lines)
{
    memset(s, 0, sizeof *s);
    s->slot = slot;
    s->host = (duneos_sd_host_t){
        .ctx = s, .begin = native_begin, .end = native_end, .command = native_command, .set_khz = native_khz,
        .now_ms = native_now, .sleep_ms = native_sleep, .set_lines = native_lines, .lines = (uint8_t)lines,
    };
}
