#pragma once

/*
 * wifiscan_model — the pure half of the wifiscan app: the survey rows, their
 * freshness, the sort orders, the per-channel view and the labels. No fd, no
 * gfx, no libdune, so tests/host compiles it with the host CC
 * (test_wifiscan_model).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/wifi.h"
#include "duneos/wpa_scan.h"

#define WS_MAX_AP     DUNEOS_WIFI_SURVEY_MAX
#define WS_CHANNELS   13              /* 2.4 GHz 1-13; 14 is out of scope */
#define WS_BSSID_STR  18              /* "aa:bb:cc:dd:ee:ff" + NUL */

enum { WS_SORT_RSSI = 0, WS_SORT_SSID, WS_SORT_CHANNEL, WS_SORT_COUNT };

typedef struct {
    int    count;
    int8_t max_rssi;                  /* meaningless when count == 0 */
} ws_chan_t;

/* The rows of a SCAN_RESULTS reply (wpa_scan_parse) as survey records, at most cap of
 * them. Returns how many, or -1 for no rows array. */
int ws_from_rows(const wpa_bss_row_t *rows, int n, duneos_wifi_bss_t *out, int cap);

/* Whether seq is a result newer than prev. Seq wraps, so any change is new. */
bool ws_is_new(uint8_t prev, uint8_t seq);

void        ws_sort(duneos_wifi_bss_t *aps, int n, int key);
const char *ws_sort_label(int key);

/* ch[i] describes channel i + 1. APs outside 1..WS_CHANNELS are not counted. */
void ws_channels(const duneos_wifi_bss_t *aps, int n, ws_chan_t ch[WS_CHANNELS]);

void        ws_format_bssid(const uint8_t bssid[6], char out[WS_BSSID_STR]);
const char *ws_auth_label(int auth);
const char *ws_ssid_label(const char *ssid);

/* Index of the record with this BSSID, or -1. */
int ws_find_bssid(const duneos_wifi_bss_t *aps, int n, const uint8_t bssid[6]);

/* The row to select after the list was replaced or re-sorted: the record with
 * the BSSID that was selected before, or old_sel clamped to the new list when
 * that BSSID is gone (or bssid is NULL). 0 for an empty list. */
int ws_reselect(const duneos_wifi_bss_t *aps, int n, const uint8_t bssid[6],
                int old_sel);

/* The first visible row of a list of n rows showing `visible` at a time that
 * keeps sel on screen, moving top as little as possible from its old value. */
int ws_reveal(int sel, int top, int visible, int n);
