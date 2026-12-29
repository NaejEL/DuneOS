/*
 * The SD slot on DuneOS's own SDMMC controller driver: sd_card.c and sd_native.c over duneos/hal_sdmmc.h.
 * In place of sd_slot_sdmmc.c in the builds that choose it in the environment of the configure (sources.cmake).
 */
#include "board_config.h"

#if defined(DUNEOS_SD_SDMMC) && DUNEOS_SD_SDMMC

#include "duneos/klog.h"
#include "duneos/sd_slot.h"

#include <errno.h>

static const char *TAG = "duneos/sd";

#ifdef SDSLOT_UNTOUCHED
/* The companion's slot is tried alone: the card's pads, supply and slot stay as the reset left them. */
int duneos_sd_slot_bus_up(void)
{
    static bool told;
    if (!told) klog_w(TAG, "this kernel leaves the card's slot alone (comparison build)");
    told = true;
    return -ENODEV;
}
void duneos_sd_slot_bus_down(void) {}
int  duneos_sd_slot_open(bool powered_now, duneos_sd_medium_t **out) { (void)powered_now; (void)out; return -ENODEV; }
void duneos_sd_slot_close(duneos_sd_medium_t *m) { (void)m; }
bool duneos_sd_slot_empty(void) { return true; }
#else

#include "duneos/hal_sdmmc.h"
#include "duneos/liveness_guard.h"
#include "duneos/osal.h"
#include "duneos/sd_ioctl.h"
#include "duneos/sd_native.h"
#include "duneos/vfs.h"

#include <stdlib.h>
#include <string.h>

/* One command of sd_card.c: its parts, a last one, and what the card takes to store twice. */
_Static_assert(DUNEOS_SD_NATIVE_PARTS_MS + DUNEOS_SD_NATIVE_XFER_MS + 2u * DUNEOS_SD_NATIVE_BUSY_MS < DUNEOS_LIVENESS_SD_XFER_MS,
               "a command gives up before the liveness guard reboots the board");

#define POWER_UP_MS 10u

typedef struct {
    duneos_sd_medium_t m;           /* first: what the callers hold */
    duneos_sd_card_t   card;
    duneos_sd_native_t native;
    duneos_sd_host_t   host;
    int                entered;
    bool               read_failed; /* one line in klog per opened card */
} slot_card_t;

static bool s_powered, s_empty;

static int host_begin(void *ctx)
{
    slot_card_t *s = ctx;
    int entered = duneos_vfs_sd_enter();
    if (entered < 0) return entered;
    s->entered = entered;
    return 0;
}

static void host_end(void *ctx) { duneos_vfs_sd_leave(((slot_card_t *)ctx)->entered); }

static int host_command(void *ctx, duneos_sd_cmd_t *cmd)
{
    slot_card_t *s = ctx;
    int live = duneos_liveness_guard_enter("sd/xfer", DUNEOS_LIVENESS_SD_XFER_MS);
    int rc = s->native.host.command(&s->native, cmd);
    duneos_liveness_guard_leave(live);
    return rc;
}

static int      host_khz(void *ctx, uint32_t khz)     { slot_card_t *s = ctx; return s->native.host.set_khz(&s->native, khz); }
static int      host_lines(void *ctx, unsigned lines) { slot_card_t *s = ctx; return s->native.host.set_lines(&s->native, lines); }
static uint32_t host_now(void *ctx)                   { (void)ctx; return osal_uptime_ms(); }
static void     host_sleep(void *ctx, uint32_t ms)    { (void)ctx; osal_delay_ms(ms); }

static int medium_read(duneos_sd_medium_t *m, void *buf, uint64_t lba, uint32_t count)
{
    slot_card_t *s = (slot_card_t *)m;
    int rc = duneos_sd_card_read(&s->card, buf, lba, count);
    if (rc != 0 && !s->read_failed) {
        s->read_failed = true;
        klog_w(TAG, "read of %u sectors at %u failed: %d (cmd %u, card status 0x%04x, %u retries)", (unsigned)count,
               (unsigned)lba, rc, s->card.last.cmd, s->card.last.status, (unsigned)s->card.retries);
    }
    return rc;
}

static int medium_write(duneos_sd_medium_t *m, const void *buf, uint64_t lba, uint32_t count)
{
#ifdef SDSLOT_READ_ONLY
    (void)m; (void)buf; (void)lba; (void)count;
    return -EROFS;
#else
    duneos_sd_card_t *c = &((slot_card_t *)m)->card;
    int rc = duneos_sd_card_write(c, buf, lba, count);
    if (rc != 0) duneos_vfs_sd_write_failed(c->last.cmd, rc, c->last.status, c->last.arg);
    return rc;
#endif
}

static int medium_status(duneos_sd_medium_t *m) { return duneos_sd_card_status(&((slot_card_t *)m)->card, NULL); }

int duneos_sd_slot_bus_up(void)
{
    if (s_powered) return 0;
    int rc = duneos_hal_sd_power_on();
    if (rc != 0) {
        klog_e(TAG, "no supply for the card: %d", rc);
        return rc;
    }
    s_powered = true;
    osal_delay_ms(POWER_UP_MS);
    return 0;
}

/* The supply is never taken away. */
void duneos_sd_slot_bus_down(void) {}

int duneos_sd_slot_open(bool powered_now, duneos_sd_medium_t **out)
{
    (void)powered_now;
    static const duneos_sdmmc_slot_t cfg = {
        .clk = DUNEOS_SD_CLK_PIN, .cmd = DUNEOS_SD_CMD_PIN,
#if DUNEOS_SD_BUS_WIDTH == 4
        .d = { DUNEOS_SD_D0_PIN, DUNEOS_SD_D1_PIN, DUNEOS_SD_D2_PIN, DUNEOS_SD_D3_PIN },
#else
        .d = { DUNEOS_SD_D0_PIN, -1, -1, -1 },
#endif
        .lines = DUNEOS_SD_BUS_WIDTH,
#ifdef SDSLOT_READ_ONLY
        .allowed = DUNEOS_SD_READ_COMMANDS,
#else
        .allowed = DUNEOS_SD_ALL_COMMANDS,
#endif
    };
    slot_card_t *s = calloc(1, sizeof *s);
    if (!s) return -ENOMEM;
    duneos_hal_sdmmc_close(DUNEOS_SD_SDMMC_SLOT);
    int rc = duneos_hal_sdmmc_open(DUNEOS_SD_SDMMC_SLOT, &cfg);
    if (rc == 0) {
        duneos_sd_native_init(&s->native, DUNEOS_SD_SDMMC_SLOT, DUNEOS_SD_BUS_WIDTH);
        s->host = (duneos_sd_host_t){
            .ctx = s, .begin = host_begin, .end = host_end, .command = host_command, .set_khz = host_khz,
            .now_ms = host_now, .sleep_ms = host_sleep, .set_lines = host_lines, .lines = DUNEOS_SD_BUS_WIDTH,
        };
        rc = duneos_sd_card_init(&s->card, &s->host, DUNEOS_SD_FREQ_KHZ);
    }
    s_empty = rc == -ENODEV;
    if (rc != 0) {
        if (!s_empty) klog_e(TAG, "no usable card: %d", rc);
        free(s);
        return s_empty ? -ETIMEDOUT : rc;
    }

    duneos_sd_medium_t *m = &s->m;
    m->sectors       = s->card.sectors;
    m->sector_size   = DUNEOS_SD_SECTOR;
    m->khz           = s->card.khz;
    m->lines         = s->card.lines;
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

void duneos_sd_slot_close(duneos_sd_medium_t *m) { free(m); }

/* A board with no card-detect line learns "no card" from the silence. */
bool duneos_sd_slot_empty(void) { return s_empty; }

#endif
#endif
