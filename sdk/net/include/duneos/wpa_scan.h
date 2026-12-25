#pragma once

/*
 * The text of SCAN_RESULTS, in wpa_supplicant's own table:
 *
 *   bssid / frequency / signal level / flags / ssid
 *   aa:bb:cc:dd:ee:ff<TAB>2437<TAB>-52<TAB>[WPA2-PSK-CCMP][ESS]<TAB>HomeNet
 *
 * The daemon writes it (wpa_scan_flags names an authentication mode), the clients read it
 * back into rows (wpa_scan_parse). Pure: no I/O, host-tested.
 */

#include <stddef.h>
#include <stdint.h>

#define WPA_SSID_ROW_CAP 33

typedef struct {
    uint8_t bssid[6];
    uint8_t channel;
    int8_t  rssi;
    uint8_t auth;       /* duneos_wifi_auth_t */
    char    ssid[WPA_SSID_ROW_CAP];
} wpa_bss_row_t;

/* The flags column of an authentication mode (duneos_wifi_auth_t). */
const char *wpa_scan_flags(uint8_t auth);

/* The authentication mode a flags column names; open when it names none. */
uint8_t wpa_scan_auth(const char *flags, size_t len);

/* The 2.4 GHz channel of a frequency in MHz, 0 for an unknown one. */
int wpa_scan_channel(int mhz);

/* The frequency of a 2.4 GHz channel, 0 for an unknown one. */
int wpa_scan_freq(int channel);

/* Parses a SCAN_RESULTS reply (the header line is skipped) into at most `max` rows, in the
 * order given. With by_ssid, a hidden network (empty ssid) and a second row of an ssid already
 * listed are dropped, which turns a per-BSSID table into the one-row-per-network list a
 * network picker wants. Returns the number of rows. */
int wpa_scan_parse(const char *reply, wpa_bss_row_t *rows, int max, int by_ssid);
