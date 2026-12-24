#include "duneos/wpa_scan.h"

#include <stdlib.h>
#include <string.h>

#define AUTH_COUNT 10

static const char *const k_flags[AUTH_COUNT] = {
    "[ESS]",
    "[WEP][ESS]",
    "[WPA-PSK-TKIP][ESS]",
    "[WPA2-PSK-CCMP][ESS]",
    "[WPA-PSK-CCMP+TKIP][WPA2-PSK-CCMP+TKIP][ESS]",
    "[SAE-CCMP][ESS]",
    "[WPA2-PSK-CCMP][SAE-CCMP][ESS]",
    "[WPA2-EAP-CCMP][ESS]",
    "[OWE][ESS]",
    "[ESS]",
};

const char *wpa_scan_flags(uint8_t auth)
{
    return auth < AUTH_COUNT ? k_flags[auth] : k_flags[0];
}

uint8_t wpa_scan_auth(const char *flags, size_t len)
{
    for (uint8_t a = 1; a < AUTH_COUNT - 1; a++)
        if (strlen(k_flags[a]) == len && memcmp(k_flags[a], flags, len) == 0) return a;
    return 0;
}

int wpa_scan_freq(int channel)
{
    if (channel >= 1 && channel <= 13) return 2407 + 5 * channel;
    if (channel == 14) return 2484;
    return 0;
}

int wpa_scan_channel(int mhz)
{
    if (mhz == 2484) return 14;
    if (mhz >= 2412 && mhz <= 2472 && (mhz - 2407) % 5 == 0) return (mhz - 2407) / 5;
    return 0;
}

static int hex2(const char *s)
{
    int v = 0;
    for (int i = 0; i < 2; i++) {
        char c = s[i];
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
              : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) return -1;
        v = v * 16 + d;
    }
    return v;
}

static int parse_row(const char *line, size_t len, wpa_bss_row_t *r)
{
    const char *f[5];
    size_t fl[5];
    const char *p = line, *end = line + len;
    for (int i = 0; i < 5; i++) {
        f[i] = p;
        const char *t = memchr(p, '\t', (size_t)(end - p));
        if (i < 4 && !t) return -1;
        fl[i] = (size_t)((t ? t : end) - p);
        if (t) p = t + 1;
    }
    if (fl[0] != 17) return -1;
    memset(r, 0, sizeof *r);
    for (int i = 0; i < 6; i++) {
        int b = hex2(f[0] + i * 3);
        if (b < 0) return -1;
        r->bssid[i] = (uint8_t)b;
    }
    char num[12];
    if (fl[1] >= sizeof num || fl[2] >= sizeof num) return -1;
    memcpy(num, f[1], fl[1]);
    num[fl[1]] = '\0';
    r->channel = (uint8_t)wpa_scan_channel(atoi(num));
    memcpy(num, f[2], fl[2]);
    num[fl[2]] = '\0';
    r->rssi = (int8_t)atoi(num);
    r->auth = wpa_scan_auth(f[3], fl[3]);
    if (fl[4] >= sizeof r->ssid) fl[4] = sizeof r->ssid - 1;
    memcpy(r->ssid, f[4], fl[4]);
    return 0;
}

int wpa_scan_parse(const char *reply, wpa_bss_row_t *rows, int max, int by_ssid)
{
    int n = 0;
    const char *nl = strchr(reply, '\n');
    const char *line = nl ? nl + 1 : reply + strlen(reply);
    while (*line && n < max) {
        const char *e = strchr(line, '\n');
        size_t len = e ? (size_t)(e - line) : strlen(line);
        wpa_bss_row_t row;
        if (parse_row(line, len, &row) == 0) {
            int keep = 1;
            if (by_ssid) {
                if (!row.ssid[0]) keep = 0;
                for (int i = 0; keep && i < n; i++)
                    if (strcmp(rows[i].ssid, row.ssid) == 0) keep = 0;
            }
            if (keep) rows[n++] = row;
        }
        line = e ? e + 1 : line + len;
    }
    return n;
}
