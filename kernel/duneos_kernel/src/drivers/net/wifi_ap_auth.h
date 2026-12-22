#pragma once

#include <stdint.h>

#include "duneos/hal_wifi.h"

/*
 * Maps the security fields of a duneos_wifi_ap_start() request to what the HAL is
 * asked for. Pure: the radio's capabilities come in as hal_wifi_ap_caps() bits.
 *
 * 0 on success. -EINVAL for an impossible combination, -ENOTSUP for a mode the radio
 * or build cannot do (the backend has no AP, SAE or GCMP without their capability).
 * An open AP (open != 0) takes no security field.
 */
int wifi_ap_auth_resolve(unsigned flags, int open, unsigned caps, hal_wifi_ap_sec_t *out);

/* The KM and CIPHER values (shifted down) that duneos_wifi_ap_status_t reports. */
void wifi_ap_auth_report(const hal_wifi_ap_sec_t *sec, uint8_t *key_mgmt, uint8_t *cipher);
