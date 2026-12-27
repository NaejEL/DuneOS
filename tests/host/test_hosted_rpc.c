/*
 * The messages between DuneOS and the WiFi companion (drivers/net/hosted: pb.c, hosted_frame.c,
 * hosted_rpc.c), the shipped sources. The referee is Espressif's own encoder: hosted_vectors.h.
 */
#include "hosted_frame.h"
#include "hosted_rpc.h"
#include "hosted_vectors.h"
#include "tassert.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

/* ---- requests: the same bytes as Espressif's host --------------------------------- */

static void same(const char *what, const hosted_request_t *rq, const uint8_t *want, size_t n)
{
    uint8_t buf[2048];
    size_t  got = hosted_request_encode(buf, sizeof buf, 7, rq);
    CHECK_INT(got, n);
    CHECK(got == n && memcmp(buf, want, n) == 0);
    if (got != n || memcmp(buf, want, n)) fprintf(stderr, "  in %s\n", what);
    for (size_t cap = 0; cap < n; cap++) {          /* never past the buffer, never half a message */
        uint8_t *tight = malloc(cap ? cap : 1);
        CHECK_INT(hosted_request_encode(tight, cap, 7, rq), 0);
        free(tight);
    }
}
#define SAME(vector, ...) same(#vector, &(hosted_request_t){ __VA_ARGS__ }, vector, sizeof vector)

static void test_requests(void)
{
    SAME(req_get_mac, .call = HOSTED_GET_MAC);
    SAME(req_get_mac_ap, .call = HOSTED_GET_MAC, .num = 1);
    SAME(req_set_mode, .call = HOSTED_SET_MODE, .num = HOSTED_MODE_APSTA);
    SAME(req_power_save, .call = HOSTED_SET_POWER_SAVE, .num = 1);
    SAME(req_start, .call = HOSTED_WIFI_START);
    SAME(req_connect, .call = HOSTED_CONNECT);
    SAME(req_records, .call = HOSTED_SCAN_RECORDS, .num = 20);
    SAME(req_storage, .call = HOSTED_SET_STORAGE, .num = 1);
    SAME(req_version, .call = HOSTED_VERSION);
    SAME(req_init, .call = HOSTED_WIFI_INIT, .body = hosted_body_init);

    uint8_t image[300];
    for (size_t i = 0; i < sizeof image; i++) image[i] = (uint8_t)(i * 7);
    SAME(req_update_write, .call = HOSTED_UPDATE_WRITE, .body = hosted_body_update,
         .arg = &(hosted_blob_t){ image, sizeof image });

    SAME(req_station, .call = HOSTED_SET_CONFIG, .body = hosted_body_station,
         .arg = &(hosted_station_t){ "duneos-test", "made-up passphrase 1", 3 });
    SAME(req_station_open, .call = HOSTED_SET_CONFIG, .body = hosted_body_station,
         .arg = &(hosted_station_t){ "a name of thirty-two characters!", NULL, 0 });
    SAME(req_ap, .call = HOSTED_SET_CONFIG, .body = hosted_body_ap,
         .arg = &(hosted_ap_config_t){ .ssid = "duneos-ap", .key = "made-up passphrase 2", .channel = 6, .auth = 3,
                                       .cipher = 4, .stations = 4, .pmf_capable = true });
    SAME(req_scan, .call = HOSTED_SCAN_START, .body = hosted_body_scan, .arg = &(hosted_scan_t){ .plain = true });
    SAME(req_survey, .call = HOSTED_SCAN_START, .body = hosted_body_scan,
         .arg = &(hosted_scan_t){ .hidden = true, .passive = true });
}

/* ---- replies ------------------------------------------------------------------------ */

static hosted_msg_t opened(const uint8_t *p, size_t n, int id)
{
    hosted_msg_t m;
    CHECK_INT(hosted_msg_open(p, n, &m), 0);
    CHECK_INT(m.kind, HOSTED_REPLY);
    CHECK_INT(m.id, id);
    CHECK_INT(m.uid, 7);
    return m;
}
#define OPENED(vector, id) opened(vector, sizeof vector, id)

static const uint8_t k_mac[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 }, k_mac2[6] = { 0x02, 0, 0, 0, 0, 1 };

static void test_replies(void)
{
    hosted_msg_t m = OPENED(resp_ok, HOSTED_WIFI_START);
    CHECK_INT(hosted_reply_status(&m), 0);
    m = OPENED(resp_not_connected, HOSTED_STATION_AP);
    CHECK_INT(hosted_reply_status(&m), -ENOTCONN);
    m = OPENED(resp_failed, HOSTED_WIFI_START);         /* a negative number is ten bytes long */
    CHECK_INT(hosted_reply_status(&m), -EIO);
    m = OPENED(resp_unknown, 0);
    CHECK_INT(hosted_reply_status(&m), -ENOTSUP);

    uint8_t mac[6];
    m = OPENED(resp_mac, HOSTED_GET_MAC);
    CHECK_INT(hosted_reply_status(&m), 0);
    CHECK_INT(hosted_reply_mac(&m, mac), 0);
    CHECK(memcmp(mac, k_mac, 6) == 0);
    m = OPENED(resp_channel, HOSTED_GET_CHANNEL);
    CHECK_INT(hosted_reply_int(&m, 2), 11);
    m = OPENED(resp_count, HOSTED_SCAN_COUNT);
    CHECK_INT(hosted_reply_int(&m, 2), 3);
    m = OPENED(resp_version, HOSTED_VERSION);
    CHECK_INT(hosted_reply_int(&m, 2), 2);
    CHECK_INT(hosted_reply_int(&m, 3), 3);
    CHECK_INT(hosted_reply_int(&m, 4), 2);
}

static void test_access_points(void)
{
    hosted_ap_t  ap[4];
    hosted_msg_t m = OPENED(resp_records, HOSTED_SCAN_RECORDS);
    CHECK_INT(hosted_reply_aps(&m, ap, 4), 3);
    CHECK_STR(ap[0].ssid, "duneos-test");
    CHECK(memcmp(ap[0].bssid, k_mac, 6) == 0);
    CHECK_INT(ap[0].rssi, -41);
    CHECK_INT(ap[0].channel, 6);
    CHECK_INT(ap[0].auth, 3);
    CHECK_STR(ap[1].ssid, "");
    CHECK_INT(ap[1].auth, 0);
    CHECK_STR(ap[2].ssid, "a name of thirty-two characters!");
    CHECK_INT(ap[2].channel, 13);
    CHECK_INT(hosted_reply_aps(&m, ap, 2), 2);
    CHECK_INT(hosted_reply_aps(&m, ap, 0), 0);

    m = OPENED(resp_station_ap, HOSTED_STATION_AP);
    CHECK_INT(hosted_reply_aps(&m, ap, 1), 1);
    CHECK_STR(ap[0].ssid, "duneos-test");
    m = OPENED(resp_not_connected, HOSTED_STATION_AP);
    CHECK_INT(hosted_reply_aps(&m, ap, 1), 0);

    uint8_t macs[8][6];
    m = OPENED(resp_stations, HOSTED_AP_STATIONS);
    CHECK_INT(hosted_reply_stations(&m, macs, 8), 2);   /* four in the table, two that count */
    CHECK(memcmp(macs[0], k_mac, 6) == 0 && memcmp(macs[1], k_mac2, 6) == 0);
    CHECK_INT(hosted_reply_stations(&m, macs, 1), 1);
}

static hosted_event_t event(const uint8_t *p, size_t n, int id)
{
    hosted_msg_t   m;
    hosted_event_t e = { 0 };
    CHECK_INT(hosted_msg_open(p, n, &m), 0);
    CHECK_INT(m.kind, HOSTED_EVENT);
    CHECK_INT(m.id, id);
    CHECK_INT(hosted_event_parse(&m, &e), 0);
    return e;
}
#define EVENT(vector, id) event(vector, sizeof vector, id)

static void test_events(void)
{
    CHECK_INT(EVENT(event_scan_broken_off, HOSTED_EV_SCAN_DONE).status, 1);
    (void)EVENT(event_connected, HOSTED_EV_CONNECTED);
    CHECK_INT(EVENT(event_disconnected, HOSTED_EV_DISCONNECTED).reason, 201);
    CHECK_INT(EVENT(event_wifi, HOSTED_EV_WIFI).wifi, 2);
    CHECK(memcmp(EVENT(event_joined, HOSTED_EV_AP_JOINED).mac, k_mac, 6) == 0);
    CHECK(memcmp(EVENT(event_left, HOSTED_EV_AP_LEFT).mac, k_mac2, 6) == 0);
}

/* ---- damage: every vector cut short and with each byte changed ----------------------- */

static void swallow(const uint8_t *p, size_t n)
{
    hosted_msg_t m;
    if (hosted_msg_open(p, n, &m) != 0) return;
    hosted_ap_t    ap[4];
    uint8_t        macs[4][6];
    hosted_event_t e;
    (void)hosted_reply_status(&m);
    for (unsigned f = 1; f < 5; f++) (void)hosted_reply_int(&m, f);
    (void)hosted_reply_mac(&m, macs[0]);
    int k = hosted_reply_aps(&m, ap, 4);
    CHECK(k >= 0 && k <= 4);
    for (int i = 0; i < k; i++) CHECK(memchr(ap[i].ssid, 0, sizeof ap[i].ssid) != NULL);
    k = hosted_reply_stations(&m, macs, 4);
    CHECK(k >= 0 && k <= 4);
    (void)hosted_event_parse(&m, &e);
}

static void damage(const uint8_t *p, size_t n)
{
    for (size_t cut = 0; cut <= n; cut++) {
        uint8_t *c = malloc(cut ? cut : 1);             /* exact, for AddressSanitizer */
        memcpy(c, p, cut);
        swallow(c, cut);
        free(c);
    }
    uint8_t *c = malloc(n);
    for (size_t i = 0; i < n; i++)
        for (int v = 0; v < 256; v += 5) {
            memcpy(c, p, n);
            c[i] = (uint8_t)v;
            swallow(c, n);
        }
    free(c);
}

static void test_damage(void)
{
    damage(resp_records, sizeof resp_records);
    damage(resp_stations, sizeof resp_stations);
    damage(resp_mac, sizeof resp_mac);
    damage(resp_unknown, sizeof resp_unknown);
    damage(event_disconnected, sizeof event_disconnected);
    damage(event_joined, sizeof event_joined);

    static const uint8_t endless[] = { 0x10, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x01 };
    hosted_msg_t m;
    CHECK_INT(hosted_msg_open(endless, sizeof endless, &m), -EBADMSG);
    static const uint8_t request[] = { 0x08, 0x01, 0x10, 0x98, 0x02 };      /* ours come back: not a reply */
    CHECK_INT(hosted_msg_open(request, sizeof request, &m), -EBADMSG);
}

/* ---- frames --------------------------------------------------------------------------- */

static void test_frames(void)
{
    uint8_t stream[4000];
    size_t  n = 0;
    static const uint16_t lens[] = { 1, HOSTED_PAYLOAD_MAX, 60 };
    for (int i = 0; i < 3; i++) {
        hosted_frame_t f = { .ifc = HOSTED_IF_STA, .flags = i == 1 ? HOSTED_MORE_FRAGMENTS : 0, .len = lens[i] };
        hosted_frame_head(stream + n, &f);
        memset(stream + n + HOSTED_HEAD, 'a' + i, lens[i]);
        n += HOSTED_HEAD + lens[i];
    }
    const uint8_t *p = stream;
    size_t         left = n;
    hosted_frame_t f;
    for (int i = 0; i < 3; i++) {
        CHECK_INT(hosted_frame_next(&p, &left, &f), 1);
        CHECK_INT(f.ifc, HOSTED_IF_STA);
        CHECK_INT(f.len, lens[i]);
        CHECK_INT(f.data[f.len - 1], 'a' + i);
        CHECK_INT(f.flags, i == 1);
    }
    CHECK_INT(left, 0);
    CHECK_INT(hosted_frame_next(&p, &left, &f), 0);

    for (size_t cut = 1; cut < HOSTED_HEAD + 1u; cut++) {
        p = stream; left = cut;
        CHECK_INT(hosted_frame_next(&p, &left, &f), -EBADMSG);
    }
    uint8_t bad[HOSTED_HEAD + 4] = { HOSTED_IF_STA, 0, 0, 0, HOSTED_HEAD };
    p = bad; left = sizeof bad;
    CHECK_INT(hosted_frame_next(&p, &left, &f), -EBADMSG);      /* no payload */
    bad[2] = 4; bad[4] = 16;
    CHECK_INT(hosted_frame_next(&p, &left, &f), -EBADMSG);      /* another head */
    bad[2] = 0xff; bad[3] = 0xff; bad[4] = HOSTED_HEAD;
    CHECK_INT(hosted_frame_next(&p, &left, &f), -EBADMSG);      /* longer than a frame can be */

    /* the head Espressif's host writes for a 60-byte Ethernet frame */
    static const uint8_t want[HOSTED_HEAD] = { 0x01, 0, 60, 0, 12, 0, 0, 0, 0, 0, 0, 0 };
    uint8_t head[HOSTED_HEAD];
    hosted_frame_head(head, &(hosted_frame_t){ .ifc = HOSTED_IF_STA, .len = 60 });
    CHECK(memcmp(head, want, sizeof want) == 0);
}

static void test_envelope(void)
{
    uint8_t b[HOSTED_ENVELOPE + 3] = { 0 };
    hosted_envelope(b, 3);
    static const uint8_t want[] = { 1, 6, 0, 'R', 'P', 'C', 'R', 's', 'p', 2, 3, 0 };
    CHECK(memcmp(b, want, sizeof want) == 0);
    const uint8_t *msg;
    size_t         len;
    CHECK_INT(hosted_envelope_open(b, sizeof b, &msg, &len), 0);
    CHECK(msg == b + HOSTED_ENVELOPE);
    CHECK_INT(len, 3);
    memcpy(b + 3, "RPCEvt", 6);
    CHECK_INT(hosted_envelope_open(b, sizeof b, &msg, &len), 0);
    CHECK_INT(hosted_envelope_open(b, sizeof b - 1, &msg, &len), -EBADMSG);
    CHECK_INT(hosted_envelope_open(b, 5, &msg, &len), -EBADMSG);
    b[5] = 'x';
    CHECK_INT(hosted_envelope_open(b, sizeof b, &msg, &len), -EBADMSG);
}

/* The Guition's companion, as its firmware 2.3.2 builds the frame: a C6, WiFi and BLE over SDIO. */
static void test_the_start(void)
{
    uint8_t hello[] = { 0x22, 21, 0x12, 1, 13, 0x11, 1, 0x0d, 0x13, 1, 0, 0x15, 1, 20, 0x14, 1, 20, 0x17, 4, 2, 3, 2, 0 };
    hosted_hello_t h;
    CHECK_INT(hosted_hello_parse(hello, sizeof hello, &h), 0);
    CHECK_INT(h.chip, HOSTED_CHIP_C6);
    CHECK_INT(h.caps, HOSTED_CAP_WIFI | HOSTED_CAP_BLE);
    CHECK_INT(h.tx_queue, 20);
    CHECK_INT(h.rx_buffers, 20);
    CHECK_INT(h.version, 0x020302);
    for (size_t cut = 0; cut < sizeof hello; cut++) CHECK_INT(hosted_hello_parse(hello, cut, &h), -EBADMSG);
    hello[1] = 22;
    CHECK_INT(hosted_hello_parse(hello, sizeof hello, &h), -EBADMSG);
    hello[1] = 21; hello[18] = 5;
    CHECK_INT(hosted_hello_parse(hello, sizeof hello, &h), -EBADMSG);
    hello[0] = 0x21;
    CHECK_INT(hosted_hello_parse(hello, sizeof hello, &h), -EBADMSG);

    uint8_t cfg[HOSTED_CONFIG_LEN];
    static const uint8_t want[] = { 0x22, 15, 0x44, 1, 0, 0x45, 1, 13, 0x46, 1, 0, 0x47, 1, 80, 0x48, 1, 60 };
    CHECK_INT(hosted_config(cfg, HOSTED_CHIP_C6, 80, 60), sizeof want);
    CHECK(memcmp(cfg, want, sizeof want) == 0);
}

int main(void)
{
    test_requests();
    test_replies();
    test_access_points();
    test_events();
    test_damage();
    test_frames();
    test_envelope();
    test_the_start();
    return t_report("test_hosted_rpc");
}
