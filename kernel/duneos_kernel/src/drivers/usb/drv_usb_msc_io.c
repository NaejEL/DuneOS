/*
 * drv_usb_msc_io.c — the USB MSC callbacks of TinyUSB (USB-04): the card of
 * duneos_vfs_get_sd_card() as one disk.
 *
 * They run in the TinyUSB task, take the SD command-stream lock with a bound
 * (DUNEOS_MSC_BUS_WAIT_MS), and answer the host with a CHECK CONDITION when the bus
 * or the card fails: a write is on the card before the host is told so. Every
 * callback TinyUSB asks for is here, so esp_tinyusb's own storage layer, which waits
 * without a limit and defers its writes, is not linked.
 */

#include "drv_usb_msc_priv.h"

#include "duneos/klog.h"
#include "duneos/msc_guard.h"
#include "duneos/vfs.h"

#include "tinyusb.h"
#include "tusb.h"

#include <errno.h>
#include <string.h>

static const char *TAG = "duneos/usb";

#define MSC_FAIL_LOG_MAX 8

#define SCSI_ASC_MEDIUM_NOT_PRESENT 0x3A
#define SCSI_ASC_INVALID_FIELD      0x24
#define SCSI_ASC_INVALID_COMMAND    0x20
#define SCSI_PREVENT_ALLOW_REMOVAL  0x1E

typedef struct {
    duneos_sd_medium_t *card;
    uint32_t            lba;
    void               *buf;
    uint32_t            bytes;
    bool                write;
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
    uint32_t count = x->bytes / x->card->sector_size;
    return x->write ? x->card->write(x->card, x->buf, x->lba, count)
                    : x->card->read(x->card, x->buf, x->lba, count);
}

static bool medium_present(uint8_t lun)
{
    if (duneos_vfs_get_sd_card() && drv_usb_msc_storage_ready()) return true;
    tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, SCSI_ASC_MEDIUM_NOT_PRESENT, 0);
    return false;
}

static int32_t msc_xfer(uint8_t lun, uint32_t lba, uint32_t offset, void *buf,
                        uint32_t bytes, bool write)
{
    if (!medium_present(lun)) return -1;
    duneos_sd_medium_t *card = duneos_vfs_get_sd_card();
    drv_usb_msc_host_event(DUNEOS_MSC_EV_SECTOR_IO);

    uint32_t sector = card->sector_size;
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

int32_t tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset,
                          void *buffer, uint32_t bufsize)
{
    return msc_xfer(lun, lba, offset, buffer, bufsize, false);
}

int32_t tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset,
                           uint8_t *buffer, uint32_t bufsize)
{
    return msc_xfer(lun, lba, offset, buffer, bufsize, true);
}

static void inquiry_field(uint8_t *field, size_t n, const char *text)
{
    memset(field, ' ', n);
    memcpy(field, text, strlen(text));
}

void tud_msc_inquiry_cb(uint8_t lun, uint8_t vendor_id[8], uint8_t product_id[16],
                        uint8_t product_rev[4])
{
    (void)lun;
    inquiry_field(vendor_id, 8, "DuneOS");
    inquiry_field(product_id, 16, "SD card");
    inquiry_field(product_rev, 4, "1.0");
}

bool tud_msc_test_unit_ready_cb(uint8_t lun)
{
    return medium_present(lun);
}

void tud_msc_capacity_cb(uint8_t lun, uint32_t *block_count, uint16_t *block_size)
{
    bool here = medium_present(lun);
    duneos_sd_medium_t *card = duneos_vfs_get_sd_card();
    *block_count = here ? (uint32_t)card->sectors : 0;
    *block_size  = here ? (uint16_t)card->sector_size : 0;
}

int32_t tud_msc_scsi_cb(uint8_t lun, uint8_t const scsi_cmd[16], void *buffer, uint16_t bufsize)
{
    (void)buffer; (void)bufsize;
    if (scsi_cmd[0] == SCSI_PREVENT_ALLOW_REMOVAL) return 0;
    tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, SCSI_ASC_INVALID_COMMAND, 0);
    return -1;
}
