#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * USB-04: one USB MSC sector transfer, bounded and serialised.
 *
 * Pure: no ESP-IDF, no FreeRTOS. The bus lock and the SD transfer are injected,
 * so the host suite runs the shipped code (tests/host/test_msc_guard.c).
 */

/* The most an MSC sector transfer waits for the SD bus before it answers the
 * host with a CHECK CONDITION. The SD commands themselves have their own bounds
 * (sd_spi.h), and BRICK-01's "sd/xfer" section reboots the board past those. */
#define DUNEOS_MSC_BUS_WAIT_MS 1000u

#define DUNEOS_SCSI_SENSE_NOT_READY      0x02
#define DUNEOS_SCSI_SENSE_MEDIUM_ERROR   0x03
#define DUNEOS_SCSI_ASC_NOT_READY        0x04 /* logical unit not ready */
#define DUNEOS_SCSI_ASC_READ_ERROR       0x11 /* unrecovered read error */
#define DUNEOS_SCSI_ASC_WRITE_ERROR      0x0C /* write error */

typedef struct {
    uint8_t key;
    uint8_t asc;
    uint8_t ascq;
} duneos_msc_sense_t;

typedef struct {
    /* True when the bus was taken within timeout_ms. */
    bool (*lock)(void *ctx, uint32_t timeout_ms);
    void (*unlock)(void *ctx);
    /* The SD transfer: 0 on success, negative on any error. Called once. */
    int  (*io)(void *ctx);
    void *ctx;
} duneos_msc_ops_t;

/* Returns `bytes` on success. On a bus timeout or an SD error returns -1 with
 * *sense filled (the value tud_msc_read10_cb/write10_cb return and the triple
 * they pass to tud_msc_set_sense). A transfer that fails is never retried. */
int32_t duneos_msc_guarded_io(const duneos_msc_ops_t *ops, bool is_write,
                              uint32_t bytes, duneos_msc_sense_t *sense);

/* Who owns the card's sectors. A cable into a PC does not take the medium: the
 * host owns it from its first sector transfer until the bus is gone (an eject
 * is not seen: the START STOP UNIT callback cannot be wrapped), so a CardPuter
 * that is merely plugged in keeps reading /sd. */
typedef enum {
    DUNEOS_MSC_EV_SECTOR_IO, /* read10 / write10 reached the device */
    DUNEOS_MSC_EV_DETACH,    /* the bus is not configured any more */
} duneos_msc_event_t;

typedef struct {
    bool owned;
} duneos_msc_host_t;

void duneos_msc_host_event(duneos_msc_host_t *h, duneos_msc_event_t ev);
bool duneos_msc_host_owns(const duneos_msc_host_t *h);

/* True for "/sd" and anything below it, not for "/sdx". */
bool duneos_msc_path_on_sd(const char *path);

/* Q3: -EBUSY for a device-side access to /sd while the host owns the medium,
 * 0 otherwise (any other path, or the medium is the device's). */
int duneos_msc_path_gate(const char *path, bool host_owns_medium);
