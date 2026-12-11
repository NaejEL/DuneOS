/*
 * apps/user/wifiscan/wifiscan_model.c — the wifiscan app's pure half, compiled
 * from the shipped source: blob parsing, freshness, sorting, channel view,
 * labels.
 */

#include <stdint.h>

#include "wifiscan_model.h"
#include "tassert.h"

static duneos_wifi_bss_t ap(const char *ssid, uint8_t last, int8_t rssi,
                            uint8_t channel)
{
    duneos_wifi_bss_t r;
    memset(&r, 0, sizeof(r));
    snprintf(r.ssid, sizeof(r.ssid), "%s", ssid);
    r.bssid[0] = 0x02;
    r.bssid[5] = last;
    r.rssi = rssi;
    r.channel = channel;
    r.auth = DUNEOS_WIFI_AUTH_WPA2_PSK;
    return r;
}

static size_t blob(uint8_t *buf, uint8_t seq, uint8_t count,
                   const duneos_wifi_bss_t *recs, int nrecs)
{
    buf[0] = seq;
    buf[1] = count;
    memcpy(buf + 2, recs, (size_t)nrecs * sizeof(*recs));
    return 2 + (size_t)nrecs * sizeof(*recs);
}

static void test_parse(void)
{
    static uint8_t buf[2 + (WS_MAX_AP + 4) * sizeof(duneos_wifi_bss_t)];
    duneos_wifi_bss_t in[WS_MAX_AP + 4], out[WS_MAX_AP];
    uint8_t seq = 0;

    for (int i = 0; i < WS_MAX_AP + 4; i++) in[i] = ap("net", (uint8_t)i, -50, 6);

    CHECK_INT(ws_parse(buf, 0, &seq, out, WS_MAX_AP), -1);
    CHECK_INT(ws_parse(buf, 1, &seq, out, WS_MAX_AP), -1);

    size_t len = blob(buf, 7, 0, in, 0);
    CHECK_INT(ws_parse(buf, len, &seq, out, WS_MAX_AP), 0);
    CHECK_INT(seq, 7);

    len = blob(buf, 9, 3, in, 3);
    seq = 0;
    CHECK_INT(ws_parse(buf, len, &seq, out, WS_MAX_AP), 3);
    CHECK_INT(seq, 9);
    CHECK_INT(out[2].bssid[5], 2);

    /* Body one byte short of the announced records: a torn read. */
    seq = 0;
    CHECK_INT(ws_parse(buf, len - 1, &seq, out, WS_MAX_AP), -1);
    CHECK_INT(seq, 0);
    len = blob(buf, 9, 3, in, 2);
    CHECK_INT(ws_parse(buf, len, &seq, out, WS_MAX_AP), -1);

    /* A count above the cap is clamped to the cap. */
    len = blob(buf, 1, WS_MAX_AP + 4, in, WS_MAX_AP + 4);
    CHECK_INT(ws_parse(buf, len, &seq, out, WS_MAX_AP), WS_MAX_AP);
    len = blob(buf, 1, WS_MAX_AP + 4, in, WS_MAX_AP);
    CHECK_INT(ws_parse(buf, len, &seq, out, WS_MAX_AP), WS_MAX_AP);
    CHECK_INT(ws_parse(buf, len, &seq, out, 4), 4);

    /* An unterminated SSID is terminated on the way in. */
    duneos_wifi_bss_t raw = ap("", 1, -40, 1);
    memset(raw.ssid, 'x', sizeof(raw.ssid));
    len = blob(buf, 2, 1, &raw, 1);
    CHECK_INT(ws_parse(buf, len, &seq, out, WS_MAX_AP), 1);
    CHECK_INT(strlen(out[0].ssid), sizeof(out[0].ssid) - 1);
}

static void test_freshness(void)
{
    CHECK(ws_is_new(255, 0));
    CHECK(ws_is_new(3, 4));
    CHECK(!ws_is_new(5, 5));
    CHECK(!ws_is_new(0, 0));
}

static void test_sort(void)
{
    duneos_wifi_bss_t a[6];
    a[0] = ap("beta", 1, -70, 11);
    a[1] = ap("", 2, -30, 1);
    a[2] = ap("Alpha", 3, -60, 6);
    a[3] = ap("alpha", 4, -50, 6);
    a[4] = ap("Gamma", 5, -80, 1);
    a[5] = ap("BETA", 6, -40, 11);

    ws_sort(a, 6, WS_SORT_RSSI);
    for (int i = 1; i < 6; i++) CHECK(a[i - 1].rssi >= a[i].rssi);
    CHECK_INT(a[0].rssi, -30);
    CHECK_INT(a[5].rssi, -80);

    /* Case-insensitive, equal names by RSSI, hidden last. */
    ws_sort(a, 6, WS_SORT_SSID);
    CHECK_INT(a[0].bssid[5], 4);    /* alpha -50 */
    CHECK_INT(a[1].bssid[5], 3);    /* Alpha -60 */
    CHECK_INT(a[2].bssid[5], 6);    /* BETA  -40 */
    CHECK_INT(a[3].bssid[5], 1);    /* beta  -70 */
    CHECK_INT(a[4].bssid[5], 5);    /* Gamma     */
    CHECK_STR(a[5].ssid, "");

    /* Channel ascending, RSSI descending within a channel. */
    ws_sort(a, 6, WS_SORT_CHANNEL);
    CHECK_INT(a[0].bssid[5], 2);    /* ch1 -30 */
    CHECK_INT(a[1].bssid[5], 5);    /* ch1 -80 */
    CHECK_INT(a[2].bssid[5], 4);    /* ch6 -50 */
    CHECK_INT(a[3].bssid[5], 3);    /* ch6 -60 */
    CHECK_INT(a[4].bssid[5], 6);    /* ch11 -40 */
    CHECK_INT(a[5].bssid[5], 1);    /* ch11 -70 */

    for (int k = 0; k < WS_SORT_COUNT; k++)
        CHECK(ws_sort_label(k)[0] != '\0');
}

static void test_channels(void)
{
    duneos_wifi_bss_t a[4];
    a[0] = ap("a", 1, -70, 6);
    a[1] = ap("b", 2, -40, 6);
    a[2] = ap("c", 3, -80, 6);
    a[3] = ap("d", 4, -20, 14);

    ws_chan_t ch[WS_CHANNELS];
    memset(ch, 0x5a, sizeof(ch));
    ws_channels(a, 4, ch);

    CHECK_INT(ch[6 - 1].count, 3);
    CHECK_INT(ch[6 - 1].max_rssi, -40);
    CHECK_INT(ch[1 - 1].count, 0);
    CHECK_INT(ch[13 - 1].count, 0);
    int total = 0;
    for (int i = 0; i < WS_CHANNELS; i++) total += ch[i].count;
    CHECK_INT(total, 3);
}

static void test_bssid(void)
{
    const uint8_t b[6] = { 0xAA, 0xBB, 0xCC, 0x01, 0x02, 0x03 };
    char s[WS_BSSID_STR];
    ws_format_bssid(b, s);
    CHECK_STR(s, "aa:bb:cc:01:02:03");

    duneos_wifi_bss_t a[2] = { ap("x", 1, -50, 1), ap("y", 2, -50, 1) };
    CHECK_INT(ws_find_bssid(a, 2, a[1].bssid), 1);
    CHECK_INT(ws_find_bssid(a, 2, b), -1);
}

static void test_reselect(void)
{
    duneos_wifi_bss_t a[4] = { ap("a", 1, -40, 1), ap("b", 2, -50, 6),
                               ap("c", 3, -60, 11), ap("d", 4, -70, 6) };
    uint8_t keep[6];
    memcpy(keep, a[1].bssid, sizeof(keep));

    /* Selection on "b" (index 1); a fresh result puts it last. */
    duneos_wifi_bss_t t = a[1];
    a[1] = a[3];
    a[3] = t;
    CHECK_INT(ws_reselect(a, 4, keep, 1), 3);

    /* Selected BSSID gone from the fresh result: index kept, then clamped. */
    const uint8_t gone[6] = { 0x02, 0, 0, 0, 0, 0x99 };
    CHECK_INT(ws_reselect(a, 4, gone, 2), 2);
    CHECK_INT(ws_reselect(a, 2, gone, 3), 1);
    CHECK_INT(ws_reselect(a, 4, NULL, -3), 0);
    CHECK_INT(ws_reselect(a, 0, keep, 2), 0);
}

static void test_reveal(void)
{
    CHECK_INT(ws_reveal(0, 0, 5, 20), 0);
    CHECK_INT(ws_reveal(3, 0, 5, 20), 0);
    CHECK_INT(ws_reveal(12, 0, 5, 20), 8);
    CHECK_INT(ws_reveal(2, 8, 5, 20), 2);
    CHECK_INT(ws_reveal(9, 8, 5, 20), 8);
    /* The list shrank under a scrolled view: no blank rows below the last. */
    CHECK_INT(ws_reveal(3, 8, 5, 6), 1);
    CHECK_INT(ws_reveal(0, 4, 5, 3), 0);
    CHECK_INT(ws_reveal(4, 0, 0, 20), 4);
}

static void test_labels(void)
{
    for (int i = 0; i < DUNEOS_WIFI_AUTH_COUNT; i++) {
        const char *l = ws_auth_label(i);
        CHECK(l != NULL && l[0] != '\0');
    }
    CHECK(ws_auth_label(DUNEOS_WIFI_AUTH_OTHER)[0] != '\0');
    CHECK(ws_auth_label(DUNEOS_WIFI_AUTH_COUNT + 7)[0] != '\0');

    CHECK_STR(ws_ssid_label(""), "<hidden>");
    CHECK_STR(ws_ssid_label("home"), "home");
}

int main(void)
{
    test_parse();
    test_freshness();
    test_sort();
    test_channels();
    test_bssid();
    test_reselect();
    test_reveal();
    test_labels();
    return t_report("test_wifiscan_model");
}
