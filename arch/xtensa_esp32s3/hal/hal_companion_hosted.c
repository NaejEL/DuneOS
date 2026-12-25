/*
 * Companion firmware HAL backend — the chip is an ESP32-C6 running the esp_hosted slave, reached
 * over the SDIO link hal_wifi_hosted.c owns (PORT-P4-10, ADR 076). Same duneos/hal_companion.h
 * any other backend implements; esp_hosted types stay inside this translation unit.
 *
 * What the slave does with the RPCs, read in the esp-hosted-mcu source at the 2.3.2 commit
 * ddf88781 (firmware/esp_hosted_slave_c6/README.md has the file:line quotes):
 *   - OTA begin / write / end are RPC 272 / 273 / 274 in both 2.3.2 and 2.11.7.
 *   - There is no activate RPC in 2.3.2. Its OTA end handler validates the image
 *     (esp_ota_end), sets the boot partition and restarts the chip on a 5 s timer: END is the
 *     switch. Activate (RPC 266) appears in 2.6.0, where END only validates.
 *   - Neither version has an abort RPC: the next begin starts over.
 * The decision to send activate belongs to the driver (companion_activate_needed()); this file
 * sends what it is asked to. An older slave may report a failed write as a success (the 2.7.x
 * fixes), so the caller verifies an update by the version the chip reports after its restart.
 */
#include "board_config.h"
#include "duneos/hal_companion.h"
#include "duneos/klog.h"

#include "esp_hosted.h"
#include "esp_err.h"
#include "hal_wifi_hosted.h"

#include <errno.h>

static const char *TAG = "duneos/hal_companion_hosted";

static int errno_of(esp_err_t err)
{
    switch (err) {
    case ESP_OK:                return 0;
    case ESP_ERR_TIMEOUT:       return -ETIMEDOUT;
    case ESP_ERR_NO_MEM:        return -ENOMEM;
    case ESP_ERR_INVALID_ARG:   return -EINVAL;
    case ESP_ERR_INVALID_STATE: return -EBUSY;
    case ESP_ERR_NOT_SUPPORTED: return -ENOTSUP;
    default:                    return -EIO;
    }
}

/* The link is brought up on first use: the update path must work with wpa_supplicant stopped,
 * and on a board whose WiFi never started. */
static int ready(unsigned idx)
{
    if (idx >= DUNEOS_COMPANION_COUNT)
        return -ENODEV;
    return hal_wifi_hosted_link_up();
}

int hal_companion_get_version(unsigned idx, bool *valid, uint16_t *major, uint16_t *minor,
                              uint16_t *patch)
{
    int rc = ready(idx);
    if (rc != 0)
        return rc;

    esp_hosted_coprocessor_fwver_t fw = {0};
    *valid = false;
    if (esp_hosted_get_coprocessor_fwversion(&fw) != ESP_OK) {
        klog_w(TAG, "the companion answers no version request");
        return 0;
    }
    *valid = true;
    *major = (uint16_t)fw.major1;
    *minor = (uint16_t)fw.minor1;
    *patch = (uint16_t)fw.patch1;
    return 0;
}

/* esp_hosted_slave_ota_begin() takes no size: the slave erases its whole passive slot
 * (esp_ota_begin with OTA_SIZE_UNKNOWN), which is why BEGIN has the longest budget. */
int hal_companion_update_begin(unsigned idx, uint32_t size)
{
    (void)size;
    int rc = ready(idx);
    return rc != 0 ? rc : errno_of(esp_hosted_slave_ota_begin());
}

int hal_companion_update_write(unsigned idx, const void *data, size_t len)
{
    int rc = ready(idx);
    if (rc != 0)
        return rc;
    return errno_of(esp_hosted_slave_ota_write((uint8_t *)data, (uint32_t)len));
}

int hal_companion_update_end(unsigned idx)
{
    int rc = ready(idx);
    return rc != 0 ? rc : errno_of(esp_hosted_slave_ota_end());
}

int hal_companion_update_activate(unsigned idx)
{
    int rc = ready(idx);
    return rc != 0 ? rc : errno_of(esp_hosted_slave_ota_activate());
}

int hal_companion_update_abort(unsigned idx)
{
    return idx < DUNEOS_COMPANION_COUNT ? 0 : -ENODEV;
}

/* Resetting the slave with WiFi up drops the radio's state on the chip: the board restarts
 * afterwards (fwupd does). */
int hal_companion_reset(unsigned idx)
{
    int rc = ready(idx);
    return rc != 0 ? rc : errno_of(esp_hosted_connect_to_slave());
}
