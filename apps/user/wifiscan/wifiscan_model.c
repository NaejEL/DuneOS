#include "wifiscan_model.h"

#include <stdio.h>
#include <string.h>

int ws_from_rows(const wpa_bss_row_t *rows, int n, duneos_wifi_bss_t *out, int cap)
{
    if (!rows || cap < 0) return -1;
    if (n > cap) n = cap;
    for (int i = 0; i < n; i++) {
        memset(&out[i], 0, sizeof(out[i]));
        memcpy(out[i].ssid, rows[i].ssid, sizeof(out[i].ssid) - 1);
        memcpy(out[i].bssid, rows[i].bssid, sizeof(out[i].bssid));
        out[i].rssi = rows[i].rssi;
        out[i].channel = rows[i].channel;
        out[i].auth = rows[i].auth < DUNEOS_WIFI_AUTH_COUNT ? (duneos_wifi_auth_t)rows[i].auth
                                                           : DUNEOS_WIFI_AUTH_OTHER;
    }
    return n;
}

bool ws_is_new(uint8_t prev, uint8_t seq)
{
    return seq != prev;
}

static int lower(int c)
{
    return (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c;
}

static int ssid_cmp(const char *a, const char *b)
{
    bool ha = a[0] == '\0', hb = b[0] == '\0';
    if (ha != hb) return ha ? 1 : -1;
    for (;; a++, b++) {
        int d = lower((unsigned char)*a) - lower((unsigned char)*b);
        if (d || !*a) return d;
    }
}

static int cmp(const duneos_wifi_bss_t *a, const duneos_wifi_bss_t *b, int key)
{
    int d = 0;
    if (key == WS_SORT_SSID)
        d = ssid_cmp(a->ssid, b->ssid);
    else if (key == WS_SORT_CHANNEL)
        d = (int)a->channel - (int)b->channel;
    if (d) return d;
    d = (int)b->rssi - (int)a->rssi;
    if (d) return d;
    return memcmp(a->bssid, b->bssid, sizeof(a->bssid));
}

/* Insertion sort: at most 32 records, and qsort is not in the export table. */
void ws_sort(duneos_wifi_bss_t *aps, int n, int key)
{
    for (int i = 1; i < n; i++) {
        duneos_wifi_bss_t v = aps[i];
        int j = i;
        while (j > 0 && cmp(&aps[j - 1], &v, key) > 0) {
            aps[j] = aps[j - 1];
            j--;
        }
        aps[j] = v;
    }
}

const char *ws_sort_label(int key)
{
    switch (key) {
    case WS_SORT_SSID:    return "SSID";
    case WS_SORT_CHANNEL: return "channel";
    default:              return "RSSI";
    }
}

void ws_channels(const duneos_wifi_bss_t *aps, int n, ws_chan_t ch[WS_CHANNELS])
{
    memset(ch, 0, WS_CHANNELS * sizeof(ch[0]));
    for (int i = 0; i < n; i++) {
        int c = aps[i].channel;
        if (c < 1 || c > WS_CHANNELS) continue;
        ws_chan_t *e = &ch[c - 1];
        if (e->count == 0 || aps[i].rssi > e->max_rssi) e->max_rssi = aps[i].rssi;
        e->count++;
    }
}

void ws_format_bssid(const uint8_t b[6], char out[WS_BSSID_STR])
{
    snprintf(out, WS_BSSID_STR, "%02x:%02x:%02x:%02x:%02x:%02x",
             b[0], b[1], b[2], b[3], b[4], b[5]);
}

const char *ws_auth_label(int auth)
{
    switch (auth) {
    case DUNEOS_WIFI_AUTH_OPEN:          return "open";
    case DUNEOS_WIFI_AUTH_WEP:           return "WEP";
    case DUNEOS_WIFI_AUTH_WPA_PSK:       return "WPA";
    case DUNEOS_WIFI_AUTH_WPA2_PSK:      return "WPA2";
    case DUNEOS_WIFI_AUTH_WPA_WPA2_PSK:  return "WPA/2";
    case DUNEOS_WIFI_AUTH_WPA3_PSK:      return "WPA3";
    case DUNEOS_WIFI_AUTH_WPA2_WPA3_PSK: return "WPA2/3";
    case DUNEOS_WIFI_AUTH_ENTERPRISE:    return "EAP";
    case DUNEOS_WIFI_AUTH_OWE:           return "OWE";
    default:                             return "?";
    }
}

const char *ws_ssid_label(const char *ssid)
{
    return (ssid && ssid[0]) ? ssid : "<hidden>";
}

int ws_find_bssid(const duneos_wifi_bss_t *aps, int n, const uint8_t bssid[6])
{
    for (int i = 0; i < n; i++)
        if (memcmp(aps[i].bssid, bssid, sizeof(aps[i].bssid)) == 0) return i;
    return -1;
}

int ws_reselect(const duneos_wifi_bss_t *aps, int n, const uint8_t bssid[6],
                int old_sel)
{
    if (n <= 0) return 0;
    if (bssid) {
        int k = ws_find_bssid(aps, n, bssid);
        if (k >= 0) return k;
    }
    if (old_sel < 0) return 0;
    return old_sel < n ? old_sel : n - 1;
}

int ws_reveal(int sel, int top, int visible, int n)
{
    if (visible < 1) visible = 1;
    if (sel < top) top = sel;
    else if (sel >= top + visible) top = sel - visible + 1;
    int max_top = n > visible ? n - visible : 0;
    if (top > max_top) top = max_top;
    return top < 0 ? 0 : top;
}
