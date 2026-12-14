/*
 * drv_usb_msc_io.c — the USB MSC sector callbacks (USB-04).
 *
 * esp_tinyusb's own callbacks wait on its storage mutex without a limit and
 * defer every write to a later function that can only log a failure, so a stuck
 * or failing card left the host without an answer. These run in the TinyUSB task,
 * take the SD command-stream lock with a bound (DUNEOS_MSC_BUS_WAIT_MS) and
 * answer the host with a CHECK CONDITION when the bus or the card fails.
 */

#include "drv_usb_msc_priv.h"

#include "duneos/klog.h"
#include "duneos/msc_guard.h"
#include "duneos/vfs.h"

#include "tinyusb.h"
#include "sdmmc_cmd.h"

#include <errno.h>

static const char *TAG = "duneos/usb";

#define MSC_FAIL_LOG_MAX 8

#define SCSI_ASC_MEDIUM_NOT_PRESENT 0x3A
#define SCSI_ASC_INVALID_FIELD      0x24

typedef struct {
    sdmmc_card_t *card;
    uint32_t      lba;
    void         *buf;
    uint32_t      bytes;
    bool          write;
} msc_xfer_t;

static bool bus_lock(void *ctx, uint32_t timeout_ms)
{
    (void)ctx;
    return duneos_vfs_sd_bus_lock(timeout_ms) == 0;
}

static void bus_unlock(void *ctx)
{
    (void)ctx;
    duneos_vfs_sd_bus_unlock();
}

static int sd_io(void *ctx)
{
    msc_xfer_t *x = ctx;
    size_t count = x->bytes / (size_t)x->card->csd.sector_size;
    esp_err_t err = x->write ? sdmmc_write_sectors(x->card, x->buf, x->lba, count)
                             : sdmmc_read_sectors(x->card, x->buf, x->lba, count);
    return err == ESP_OK ? 0 : -EIO;
}

static int32_t msc_xfer(uint8_t lun, uint32_t lba, uint32_t offset, void *buf,
                        uint32_t bytes, bool write)
{
    sdmmc_card_t *card = duneos_vfs_get_sd_card();
    if (!card || !drv_usb_msc_storage_ready()) {
        tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, SCSI_ASC_MEDIUM_NOT_PRESENT, 0);
        return -1;
    }
    drv_usb_msc_host_event(DUNEOS_MSC_EV_SECTOR_IO);

    uint32_t sector = (uint32_t)card->csd.sector_size;
    if (offset != 0 || sector == 0 || bytes % sector != 0) {
        tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, SCSI_ASC_INVALID_FIELD, 0);
        return -1;
    }

    msc_xfer_t x = { .card = card, .lba = lba, .buf = buf, .bytes = bytes,
                     .write = write };
    duneos_msc_ops_t ops = { bus_lock, bus_unlock, sd_io, &x };
    duneos_msc_sense_t sense;

    int32_t ret = duneos_msc_guarded_io(&ops, write, bytes, &sense);
    if (ret < 0) {
        static int s_logged;
        if (s_logged < MSC_FAIL_LOG_MAX) {
            s_logged++;
            klog_w(TAG, "MSC %s lba %u failed (sense %02x/%02x)",
                   write ? "write" : "read", (unsigned)lba,
                   (unsigned)sense.key, (unsigned)sense.asc);
        }
        tud_msc_set_sense(lun, sense.key, sense.asc, sense.ascq);
    }
    return ret;
}

int32_t __wrap_tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset,
                                 void *buffer, uint32_t bufsize)
{
    return msc_xfer(lun, lba, offset, buffer, bufsize, false);
}

int32_t __wrap_tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset,
                                  uint8_t *buffer, uint32_t bufsize)
{
    return msc_xfer(lun, lba, offset, buffer, bufsize, true);
}
