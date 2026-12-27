/*
 * The SD slot on an SPI bus: sd_card.c and sd_spi.c over hal_spi.h. The bus may be shared with a
 * display and a radio: it is held for one operation of the card (64 sectors at most), never across
 * two.
 */
// First: a board with GPIO expanders defines DUNEOS_GPIO_DIR_INPUT as a macro, which breaks the enum.
#include "duneos/hal_gpio.h"
#include "board_config.h"

/* The defaults of vfs.c. */
#ifndef DUNEOS_HAS_SD
#define DUNEOS_HAS_SD 1
#endif
#ifndef DUNEOS_SD_SDMMC
#define DUNEOS_SD_SDMMC 0
#endif

#if DUNEOS_HAS_SD
#if DUNEOS_SD_SDMMC == 0

#include "duneos/hal_spi.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/liveness_guard.h"
#include "duneos/osal.h"
#include "duneos/sd_card.h"
#include "duneos/sd_ioctl.h"
#include "duneos/sd_slot.h"
#include "duneos/sd_spi.h"
#include "duneos/sd_wake.h"
#include "duneos/vfs.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "duneos/sd";

/* At least what another device may hold the bus for: a transfer of a few milliseconds. */
#define BUS_WAIT_MS   1000u
#define WAKE_HZ       400000u
#define WAKE_WAIT_MS  1000u

_Static_assert(DUNEOS_SD_SPI_TOTAL_MS < DUNEOS_LIVENESS_SD_XFER_MS,
               "a command gives up before the liveness guard reboots the board");

typedef struct {
    duneos_sd_medium_t m;           /* first: what the callers hold */
    duneos_sd_card_t   card;
    duneos_sd_spi_t    spi;
    duneos_sd_host_t   host;
    int                entered;
    bool               read_failed;  /* one line in klog per opened card */
} slot_card_t;

static duneos_hal_spi_t     *s_bus;
static duneos_hal_spi_dev_t *s_dev;

/* ---- the wire ------------------------------------------------------------ */

static int io_xfer(void *ctx, const uint8_t *tx, uint8_t *rx, size_t n)
{
    (void)ctx;
    return duneos_hal_spi_transfer(s_dev, tx, rx, n) == 0 ? 0 : -errno;
}

static void io_select(void *ctx, bool on)
{
    (void)ctx;
    duneos_hal_spi_select(s_dev, on);
}

static uint32_t io_now_us(void *ctx)
{
    (void)ctx;
    return (uint32_t)duneos_hal_monotonic_us();
}

static void io_sleep_ms(void *ctx, uint32_t ms)
{
    (void)ctx;
    osal_delay_ms(ms);
}

static const duneos_sd_spi_io_t s_io = {
    .xfer = io_xfer, .select = io_select, .now_us = io_now_us, .sleep_ms = io_sleep_ms,
};

static int host_begin(void *ctx)
{
    slot_card_t *s = ctx;
    int entered = duneos_vfs_sd_enter();
    if (entered < 0) return entered;
    if (duneos_hal_spi_acquire(s_dev, BUS_WAIT_MS) != 0) {
        duneos_vfs_sd_leave(entered);
        return -ETIMEDOUT;
    }
    s->entered = entered;
    return 0;
}

static void host_end(void *ctx)
{
    slot_card_t *s = ctx;
    int entered = s->entered;
    duneos_hal_spi_release(s_dev);
    duneos_vfs_sd_leave(entered);
}

static int host_command(void *ctx, duneos_sd_cmd_t *cmd)
{
    slot_card_t *s = ctx;
    int live = duneos_liveness_guard_enter("sd/xfer", DUNEOS_LIVENESS_SD_XFER_MS);
    int rc = duneos_sd_spi_command(&s->spi, cmd);
    duneos_liveness_guard_leave(live);
    return rc;
}

static int set_hz(uint32_t hz)
{
    const duneos_hal_spi_dev_config_t cfg = { .cs_pin = DUNEOS_SD_CS_PIN, .mode = 0, .freq_hz = hz };
    return duneos_hal_spi_dev_reconfig(s_dev, &cfg) == 0 ? 0 : -errno;
}

static int host_set_khz(void *ctx, uint32_t khz)
{
    (void)ctx;
    int rc = set_hz(khz * 1000u);
    return rc ? rc : (int)(duneos_hal_spi_dev_hz(s_dev) / 1000u);
}

static uint32_t host_now_ms(void *ctx)
{
    (void)ctx;
    return osal_uptime_ms();
}

/* ---- the medium ---------------------------------------------------------- */

static slot_card_t *slot_of(duneos_sd_medium_t *m)
{
    return (slot_card_t *)m;
}

static int medium_read(duneos_sd_medium_t *m, void *buf, uint64_t lba, uint32_t count)
{
    slot_card_t *s = slot_of(m);
    int rc = duneos_sd_card_read(&s->card, buf, lba, count);
    if (rc != 0 && !s->read_failed) {
        s->read_failed = true;
        klog_w(TAG, "read of %u sectors at %u failed: %d (cmd %u, card status 0x%04x, %u retries, %u recoveries)",
               (unsigned)count, (unsigned)lba, rc, s->card.last.cmd, s->card.last.status,
               (unsigned)s->card.retries, (unsigned)s->spi.recoveries);
    }
    return rc;
}

static int medium_write(duneos_sd_medium_t *m, const void *buf, uint64_t lba, uint32_t count)
{
#ifdef SDSLOT_READ_ONLY
    (void)m; (void)buf; (void)lba; (void)count;
    return -EROFS;
#else
    duneos_sd_card_t *c = &slot_of(m)->card;
    int rc = duneos_sd_card_write(c, buf, lba, count);
    if (rc != 0) duneos_vfs_sd_write_failed(c->last.cmd, rc, c->last.status, c->last.arg);
    return rc;
#endif
}

static int medium_status(duneos_sd_medium_t *m)
{
    return duneos_sd_card_status(&slot_of(m)->card, NULL);
}

/* ---- a card left inside a block by a reset (sd_wake.c) ---------------------- */

static int wake_step(bool select, const uint8_t *tx, size_t tx_len, uint8_t *rx, size_t n)
{
    if (duneos_hal_spi_acquire(s_dev, BUS_WAIT_MS) != 0) return -ETIMEDOUT;
    int live = duneos_liveness_guard_enter("sd/wake", DUNEOS_LIVENESS_SD_XFER_MS);
    if (select) duneos_hal_spi_select(s_dev, true);
    int rc = 0;
    for (size_t off = 0; off < n && rc == 0;) {
        uint8_t b[64];
        size_t c = n - off < sizeof b ? n - off : sizeof b;
        memset(b, 0xFF, c);
        if (tx && off < tx_len) memcpy(b, tx + off, tx_len - off < c ? tx_len - off : c);
        if (duneos_hal_spi_transfer(s_dev, b, b, c) != 0) rc = -EIO;
        else if (rx) memcpy(rx + off, b, c);
        off += c;
    }
    if (select) {
        /* The card lets go of MISO eight clocks after its select rises. */
        static const uint8_t ff = 0xFF;
        duneos_hal_spi_select(s_dev, false);
        if (rc == 0 && duneos_hal_spi_transfer(s_dev, &ff, NULL, 1) != 0) rc = -EIO;
    }
    duneos_liveness_guard_leave(live);
    duneos_hal_spi_release(s_dev);
    return rc;
}

static int wake_clocks(void *ctx, size_t n)
{
    (void)ctx;
    return wake_step(false, NULL, 0, NULL, n);
}

static int wake_xfer(void *ctx, const uint8_t *tx, size_t tx_len, uint8_t *rx, size_t n)
{
    (void)ctx;
    return wake_step(true, tx, tx_len, rx, n);
}

static int wake(bool force_full, sd_wake_result_t *r)
{
    memset(r, 0, sizeof *r);
    int rc = set_hz(WAKE_HZ);
    if (rc != 0) return rc;
    if (duneos_vfs_sd_bus_lock(WAKE_WAIT_MS) != 0) return -ETIMEDOUT;
    const sd_wake_io_t io = { NULL, wake_clocks, wake_xfer };
    rc = sd_wake_run(&io, force_full, r);
    duneos_vfs_sd_bus_unlock();
    if (r->full && rc == 0)
        klog_w(TAG, "card drained and idle (%u bytes at 400 kHz)", (unsigned)r->bytes);
    else if (rc == -EIO || rc == -EBUSY)
        klog_w(TAG, "card %s (%u bytes)",
               rc == -EBUSY ? "stays busy, no command sent" : "answers but does not go idle",
               (unsigned)r->bytes);
    else if (force_full)
        klog_w(TAG, "wake after a failed bring-up: %d (%u bytes)", rc, (unsigned)r->bytes);
    return rc;
}

/* ---- slot ---------------------------------------------------------------- */

int duneos_sd_slot_bus_up(void)
{
    if (s_dev) return 0;
    const duneos_hal_spi_bus_config_t bus = {
        .bus_id   = DUNEOS_SD_SPI_HOST,
        .mosi_pin = DUNEOS_SD_MOSI_PIN,
        .miso_pin = DUNEOS_SD_MISO_PIN,
        .clk_pin  = DUNEOS_SD_CLK_PIN,
    };
    if (!s_bus) s_bus = duneos_hal_spi_bus_init(&bus);
    if (!s_bus) return -errno;
    /* A card does not drive its data-out until the first CMD0: without a pull-up the undriven
     * line may read 0x00, which is the card's busy level. */
    if (duneos_hal_gpio_set_pull(DUNEOS_SD_MISO_PIN, DUNEOS_GPIO_PULL_UP) != 0)
        klog_w(TAG, "MISO: no internal pull-up on this pin, the board needs one");
#if DUNEOS_SD_CD_PIN >= 0
    duneos_hal_gpio_set_dir(DUNEOS_SD_CD_PIN, DUNEOS_GPIO_DIR_INPUT);
    duneos_hal_gpio_set_pull(DUNEOS_SD_CD_PIN, DUNEOS_GPIO_PULL_UP);
#endif
    const duneos_hal_spi_dev_config_t dev = { .cs_pin = DUNEOS_SD_CS_PIN, .mode = 0, .freq_hz = WAKE_HZ };
    s_dev = duneos_hal_spi_dev_add(s_bus, &dev);
    return s_dev ? 0 : -errno;
}

void duneos_sd_slot_bus_down(void)
{
    duneos_hal_spi_dev_remove(s_dev);
    s_dev = NULL;
    duneos_hal_spi_bus_deinit(s_bus);
    s_bus = NULL;
}

static int bring_up(slot_card_t *s)
{
    duneos_sd_spi_init(&s->spi, &s_io);
    return duneos_sd_card_init(&s->card, &s->host, DUNEOS_SD_FREQ_KHZ);
}

int duneos_sd_slot_open(bool powered_now, duneos_sd_medium_t **out)
{
#if DUNEOS_SD_CD_PIN >= 0
    if (duneos_hal_gpio_get_level(DUNEOS_SD_CD_PIN) == 1) return -ENODEV;
#endif
    sd_wake_result_t wr;
    int wrc = wake(false, &wr);
    /* A card busy at the first look may be a CMD18 over zero sectors: the full run's CMD12 frees
     * it. A line that never showed a byte but 0x00 is held low, and nothing frees that. */
    if (wrc == -EBUSY && wr.nonzero) wrc = wake(true, &wr);
    if (!sd_wake_mount_may_proceed(wrc, &wr, powered_now)) {
        klog_e(TAG, "bring-up skipped: the card stays busy, no command sent");
        return -ETIMEDOUT;
    }
    bool wake_again = wrc != -ENODEV && wrc != -EBUSY;
    if (wrc == -EBUSY)
        klog_w(TAG, "the line reads only 0x00 at power-on: card not yet driving, going on");

    slot_card_t *s = calloc(1, sizeof *s);
    if (!s) return -ENOMEM;
    s->host = (duneos_sd_host_t){
        .ctx = s, .begin = host_begin, .end = host_end, .command = host_command,
        .set_khz = host_set_khz, .now_ms = host_now_ms, .sleep_ms = io_sleep_ms,
    };
    int rc = bring_up(s);
    if (rc != 0 && wake_again && wake(true, &wr) == 0) {
        klog_w(TAG, "bring-up failed (%d); card woken, trying once more", rc);
        rc = bring_up(s);
    }
    if (rc != 0) {
        klog_e(TAG, "no usable card: %d", rc);
        free(s);
        return rc == -ENODEV ? -ETIMEDOUT : rc;
    }

    duneos_sd_medium_t *m = &s->m;
    m->sectors       = s->card.sectors;
    m->sector_size   = DUNEOS_SD_SECTOR;
    m->khz           = s->card.khz;
    m->lines         = 1;
    m->write_protect = sdctl_csd_wp_flags(s->card.csd);
    memcpy(m->name, s->card.name, sizeof s->card.name);
    m->read   = medium_read;
    m->write  = medium_write;
    m->status = medium_status;
#ifdef SDSLOT_READ_ONLY
    m->read_only = true;
    klog_w(TAG, "this kernel never writes to the card (read-only build)");
#endif
    *out = m;
    return 0;
}

void duneos_sd_slot_close(duneos_sd_medium_t *m)
{
    free(m);
}

bool duneos_sd_slot_empty(void)
{
    return false;
}

#endif
#endif
