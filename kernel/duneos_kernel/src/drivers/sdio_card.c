#include "duneos/sdio_card.h"

#include "duneos/hal_sdmmc.h"
#include "duneos/osal.h"

#include <errno.h>

#define ID_KHZ            400u
#define DEFAULT_SPEED_KHZ 25000u
#define HIGH_SPEED_KHZ    50000u
#define COMMAND_MS        100u
#define DATA_MS           500u
#define READY_MS          200u          /* the caller tries again */
#define POLL_MS           10u

/* Registers of function 0. */
#define R_FN_ENABLE   0x02u
#define R_FN_READY    0x03u
#define R_INT_ENABLE  0x04u
#define R_CONTROL     0x06u
#define   CONTROL_RESET     0x08u
#define R_BUS_CONTROL 0x07u
#define   FOUR_LINES        0x02u
#define R_CAPABILITY  0x08u
#define   LOW_SPEED         0x40u
#define   LOW_SPEED_4_LINES 0x80u
#define R_BLOCK_SIZE(fn) (0x100u * (fn) + 0x10u)
#define R_HIGH_SPEED  0x13u
#define   HS_BOTH           0x03u           /* it has it, and it is on */
#define   HS_ON             0x02u

#define OCR_READY     0x80000000u
#define OCR_VOLTAGES  0x00FF8000u           /* 2.7 to 3.6 V */
#define R5_ERRORS     0xCB00u

static int command(const duneos_sdio_card_t *c, uint8_t index, uint32_t arg, duneos_sdmmc_answer_t answer, uint32_t *reply)
{
    duneos_sdmmc_xfer_t t = { .index = index, .arg = arg, .answer = (uint8_t)answer, .ms = COMMAND_MS };
    int rc = duneos_hal_sdmmc_transfer(c->slot, &t);
    if (reply) *reply = t.reply[0];
    return rc;
}

int duneos_sdio_card_byte(duneos_sdio_card_t *c, unsigned fn, uint32_t reg, bool write, uint8_t *v)
{
    uint32_t r;
    /* a write brings back what the register holds after it */
    uint32_t arg = (write ? 1u << 31 | 1u << 27 | *v : 0) | fn << 28 | (reg & 0x1FFFFu) << 9;
    int rc = command(c, 52, arg, DUNEOS_SDMMC_SHORT, &r);
    if (rc == 0 && r & R5_ERRORS) rc = -EIO;
    if (rc == 0) *v = (uint8_t)r;
    return rc;
}

int duneos_sdio_card_move(duneos_sdio_card_t *c, unsigned fn, uint32_t addr, bool write, void *buf, size_t n)
{
    bool blocks = n % DUNEOS_SDIO_BLOCK == 0;
    if (n == 0 || n % 4 || (!blocks && n > DUNEOS_SDIO_BLOCK) || n > DUNEOS_SDMMC_BYTES_MAX) return -EINVAL;
    uint32_t count = blocks ? (uint32_t)(n / DUNEOS_SDIO_BLOCK) : (uint32_t)n;
    duneos_sdmmc_xfer_t t = {
        .index  = 53,
        .answer = DUNEOS_SDMMC_SHORT,
        .write  = write,
        .arg    = (write ? 1u << 31 : 0) | fn << 28 | (blocks ? 1u << 27 : 0) | 1u << 26 | (addr & 0x1FFFFu) << 9 | count,
        .data   = buf,
        .blocks = blocks ? count : 1,
        .blklen = blocks ? DUNEOS_SDIO_BLOCK : (uint32_t)n,
        .ms     = DATA_MS,
    };
    int rc = duneos_hal_sdmmc_transfer(c->slot, &t);
    return t.reply[0] & R5_ERRORS ? -EIO : rc;
}

static int set(duneos_sdio_card_t *c, uint32_t reg, uint8_t v)
{
    return duneos_sdio_card_byte(c, 0, reg, true, &v);
}

int duneos_sdio_card_init(duneos_sdio_card_t *c, unsigned slot, unsigned lines, uint32_t khz)
{
    *c = (duneos_sdio_card_t){ .slot = slot, .lines = 1 };
    int rc = duneos_hal_sdmmc_set_lines(slot, 1);
    if (rc == 0) rc = duneos_hal_sdmmc_set_khz(slot, ID_KHZ);
    if (rc < 0) return rc;
    (void)set(c, R_CONTROL, CONTROL_RESET);         /* a card that was just powered does not answer it */
    if ((rc = command(c, 0, 0, DUNEOS_SDMMC_NONE, NULL)) != 0) return rc;

    uint32_t ocr, r;
    if ((rc = command(c, 5, 0, DUNEOS_SDMMC_SHORT_PLAIN, &ocr)) != 0) return rc;
    if ((ocr >> 28 & 7u) == 0 || !(ocr & OCR_VOLTAGES)) return -EOPNOTSUPP;
    for (uint32_t t0 = osal_uptime_ms();;) {
        if ((rc = command(c, 5, ocr & OCR_VOLTAGES, DUNEOS_SDMMC_SHORT_PLAIN, &r)) != 0) return rc;
        if (r & OCR_READY) break;
        if (osal_uptime_ms() - t0 >= READY_MS) return -ETIMEDOUT;
        osal_delay_ms(POLL_MS);
    }
    if ((rc = command(c, 3, 0, DUNEOS_SDMMC_SHORT, &r)) != 0) return rc;
    if ((rc = command(c, 7, r & 0xFFFF0000u, DUNEOS_SDMMC_SHORT, NULL)) != 0) return rc;

    uint8_t can, v;
    if ((rc = duneos_sdio_card_byte(c, 0, R_CAPABILITY, false, &can)) != 0) return rc;
    if (khz > DEFAULT_SPEED_KHZ) {
        v = HS_ON;
        rc = duneos_sdio_card_byte(c, 0, R_HIGH_SPEED, true, &v);
        if (rc != 0) return rc;
        if ((v & HS_BOTH) != HS_BOTH) khz = DEFAULT_SPEED_KHZ;
        else if (khz > HIGH_SPEED_KHZ) khz = HIGH_SPEED_KHZ;
    }
    if (lines == 4 && (!(can & LOW_SPEED) || can & LOW_SPEED_4_LINES)) {
        if ((rc = set(c, R_BUS_CONTROL, FOUR_LINES)) != 0 || (rc = duneos_hal_sdmmc_set_lines(slot, 4)) != 0) return rc;
        c->lines = 4;
    }
    rc = duneos_hal_sdmmc_set_khz(slot, khz);
    if (rc < 0) return rc;
    c->khz = (uint32_t)rc;
    if ((rc = duneos_sdio_card_byte(c, 0, R_CAPABILITY, false, &v)) != 0) return rc;
    return v == can ? 0 : -EIO;
}

int duneos_sdio_card_enable(duneos_sdio_card_t *c, unsigned fn, uint32_t ms)
{
    if (fn == 0 || fn > 7) return -EINVAL;
    int rc = set(c, R_FN_ENABLE, (uint8_t)(1u << fn));
    for (uint32_t t0 = osal_uptime_ms(); rc == 0;) {
        uint8_t ready = 0;
        rc = duneos_sdio_card_byte(c, 0, R_FN_READY, false, &ready);
        if (rc == 0 && ready & 1u << fn) break;
        if (osal_uptime_ms() - t0 > ms) return -ETIMEDOUT;
        osal_delay_ms(1);
    }
    if (rc == 0) rc = set(c, R_INT_ENABLE, (uint8_t)(1u | 1u << fn));
    for (unsigned f = 0; f <= fn && rc == 0; f += fn) {
        rc = set(c, R_BLOCK_SIZE(f), (uint8_t)DUNEOS_SDIO_BLOCK);
        if (rc == 0) rc = set(c, R_BLOCK_SIZE(f) + 1, DUNEOS_SDIO_BLOCK >> 8);
    }
    return rc;
}
