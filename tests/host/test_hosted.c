/*
 * The WiFi companion in service: hosted.c, hal_wifi_hosted.c and hal_companion_hosted.c, the shipped
 * sources over the pthread OSAL, against a simulated ESP32-C6 (c6_sim_wifi.h). What a companion can do to
 * its host: lose an interrupt, answer late or never, break a transfer off, restart by itself, and be gone.
 */
#include "c6_sim_port.h"
#include "duneos/companion.h"
#include "duneos/hal_companion.h"
#include "duneos/hal_wifi.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "duneos/wifi.h"
#include "hal_wifi_hosted.h"
#include "tassert.h"

#include <stdarg.h>
#include <stdatomic.h>

static bool s_loud;
void klog_write(char level, const char *tag, const char *fmt, ...)
{
    if (!s_loud) return;
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "%c %s ", level, tag);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

/* ---- the driver above ------------------------------------------------------------ */

static atomic_int s_events[8], s_frames;
static atomic_uint s_frame_bytes;
static atomic_bool s_damaged;         /* CHECK is the main thread's */
static void on_event(int e, void *ctx) { (void)ctx; atomic_fetch_add(&s_events[e], 1); }
static void on_rx(const uint8_t *d, size_t n, void *ctx)
{
    if (ctx != &s_frames) atomic_store(&s_damaged, true);
    for (size_t i = 1; i < n; i++) if (d[i] != d[0]) atomic_store(&s_damaged, true);
    atomic_fetch_add(&s_frame_bytes, (unsigned)n);
    atomic_fetch_add(&s_frames, 1);
}

static bool within(int ms, atomic_int *what, int n)
{
    for (; ms > 0 && atomic_load(what) < n; ms--) osal_delay_ms(1);
    return atomic_load(what) >= n;
}

static const world_ap_t k_world[] = {
    { "duneos-test", "made-up key 1", { 2, 0, 0, 0, 0, 1 }, -60, 6, 3 },
    { "duneos-test", "made-up key 1", { 2, 0, 0, 0, 0, 2 }, -40, 11, 7 },
    { "open", "", { 2, 0, 0, 0, 0, 3 }, -70, 1, 0 },
    { "a name of thirty-two characters!", "made-up key 2", { 2, 0, 0, 0, 0, 4 }, -50, 13, 6 },
};

static void world(void)
{
    memcpy(fw.world, k_world, sizeof k_world);
    fw.world_n = 4;
}

static int init(void)
{
    return hal_wifi_init(&(hal_wifi_config_t){ .mode = HAL_WIFI_MODE_STA });
}

/* Once the link lets the companion be reset again, or is started by the caller that got there first. */
static int init_in_time(void)
{
    int rc;
    while ((rc = init()) == -EAGAIN) osal_delay_ms(5);
    return rc;
}

static void test_no_companion(void)
{
    uint8_t mac[6];
    int8_t  rssi;
    hal_wifi_ap_info_t ap[4];
    int     n;
    CHECK_INT(hal_wifi_get_mac(mac), -ENODEV);
    CHECK_INT(hal_wifi_get_rssi(&rssi), -ENOTCONN);
    CHECK_INT(hal_wifi_scan(ap, 4, &n), -ENODEV);
    CHECK_INT(hal_wifi_disconnect(), 0);
    CHECK_INT(hal_wifi_stop(), 0);
    CHECK_INT(hal_wifi_deinit(), 0);
    CHECK_INT(hal_wifi_tx_packet(mac, 6), -ENETDOWN);

    atomic_store(&s_gone, true);
    CHECK_INT(init(), -ETIMEDOUT);
    CHECK_INT(hal_wifi_connect_sta("open", NULL), -ENODEV);
    atomic_store(&s_gone, false);
    fw.no_hello = true;
    CHECK_INT(init_in_time(), -ETIMEDOUT);
    fw.no_hello = false;
    fw.fail_once[HOSTED_WIFI_INIT] = 0x101;
    CHECK_INT(init_in_time(), -ENOMEM);
}

static void test_setup(void)
{
    /* what its flash knew: it would join it by itself */
    strcpy(fw.flash_ssid, "open");
    unsigned resets = c6.resets;
    CHECK_INT(init(), 0);
    CHECK(c6.resets > resets);
    CHECK(fw.init && fw.started && fw.storage_ram && !fw.connected && fw.configured);
    CHECK_STR(fw.ssid, "");
    CHECK_INT(fw.mode, HOSTED_MODE_STA);
    CHECK_INT(fw.marks[0], 80);
    CHECK_INT(fw.marks[1], 60);
    resets = c6.resets;
    CHECK_INT(init(), 0);
    CHECK_INT(c6.resets, resets);
    uint8_t mac[6];
    CHECK_INT(hal_wifi_get_mac(mac), 0);
    CHECK_INT(mac[5], 0x10);
    CHECK_INT(hal_wifi_raw_ready(), -ENOTSUP);
}

static void test_scan(void)
{
    hal_wifi_ap_info_t ap[80];
    int n = -1;
    CHECK_INT(hal_wifi_scan(ap, 80, &n), 0);
    CHECK(fw.plain_seen);
    CHECK_INT(n, 4);
    CHECK_INT(ap[0].rssi, -40);
    CHECK_INT(ap[0].auth, HAL_WIFI_AUTH_WPA2_WPA3_PSK);
    CHECK_STR(ap[1].ssid, "a name of thirty-two characters!");
    CHECK_INT(ap[3].auth, HAL_WIFI_AUTH_OPEN);
    CHECK_INT(hal_wifi_scan(ap, 2, &n), 0);
    CHECK_INT(n, 2);
    CHECK_INT(ap[1].rssi, -50);             /* the strongest of all, not the first two */
    CHECK_INT(hal_wifi_survey(ap, 80, &n, true), 0);
    CHECK(!fw.plain_seen);
    CHECK_INT(n, 4);

    /* the answer to a busy place takes several frames */
    for (int i = 0; i < 80; i++) {
        fw.world[i] = k_world[i % 4];
        fw.world[i].rssi = -90 + i % 50;
        fw.world[i].bssid[5] = (uint8_t)i;
    }
    fw.world_n = 80;
    CHECK_INT(hal_wifi_scan(ap, 80, &n), 0);
    CHECK_INT(n, 48);
    for (int i = 1; i < n; i++) CHECK(ap[i].rssi <= ap[i - 1].rssi);
    fw.world_n = 0;
    CHECK_INT(hal_wifi_scan(ap, 80, &n), 0);
    CHECK_INT(n, 0);
    world();

    unsigned before = fw.requests[HOSTED_SCAN_START];
    fw.break_scans = 1;
    CHECK_INT(hal_wifi_scan(ap, 80, &n), 0);
    CHECK_INT(n, 4);
    CHECK_INT(fw.requests[HOSTED_SCAN_START] - before, 2);
    fw.break_scans = 9;
    CHECK_INT(hal_wifi_scan(ap, 80, &n), -EBUSY);
    CHECK_INT(fw.requests[HOSTED_SCAN_START] - before, 5);
    fw.break_scans = 0;
    CHECK_INT(hal_wifi_scan(NULL, 80, &n), -EINVAL);
}

static void test_station(void)
{
    hal_wifi_ap_info_t ap;
    int8_t rssi = 0;
    int    up = atomic_load(&s_events[HAL_WIFI_EVENT_STA_CONNECTED]);
    int    down = atomic_load(&s_events[HAL_WIFI_EVENT_STA_DISCONNECTED]);
    unsigned resets = c6.resets;
    CHECK_INT(hal_wifi_connect_sta("duneos-test", "made-up key 1"), 0);
    CHECK(within(2000, &s_events[HAL_WIFI_EVENT_STA_CONNECTED], up + 1));
    CHECK_INT(fw.associations[1], 1);           /* the right one at once, and no other before it */
    CHECK_INT(fw.associations[0] + fw.associations[2] + fw.associations[3], 0);
    CHECK_INT(atomic_load(&s_events[HAL_WIFI_EVENT_STA_DISCONNECTED]), down);
    CHECK_INT(c6.resets, resets);
    CHECK_INT(fw.least_auth, 3);
    CHECK_INT(hal_wifi_get_ap_info(&ap), 0);
    CHECK_STR(ap.ssid, "duneos-test");
    CHECK_INT(ap.channel, 11);
    CHECK_INT(hal_wifi_get_rssi(&rssi), 0);
    CHECK_INT(rssi, -40);

    int left = atomic_load(&s_events[HAL_WIFI_EVENT_STA_LEFT]);
    CHECK_INT(hal_wifi_disconnect(), 0);
    CHECK(within(2000, &s_events[HAL_WIFI_EVENT_STA_LEFT], left + 1));
    CHECK_INT(hal_wifi_get_rssi(&rssi), -ENOTCONN);

    /* the same network again costs nothing; another key is another network */
    CHECK_INT(hal_wifi_connect_sta("duneos-test", "made-up key 1"), 0);
    CHECK(within(2000, &s_events[HAL_WIFI_EVENT_STA_CONNECTED], up + 2));
    CHECK_INT(fw.associations[1], 2);
    CHECK_INT(c6.resets, resets);
    CHECK_INT(hal_wifi_connect_sta("duneos-test", "another key"), 0);
    CHECK_INT(c6.resets, resets + 1);
    CHECK(within(2000, &s_events[HAL_WIFI_EVENT_STA_DISCONNECTED], down + 1));
    CHECK_INT(hal_wifi_connect_sta("nowhere", NULL), 0);
    CHECK(within(2000, &s_events[HAL_WIFI_EVENT_STA_DISCONNECTED], down + 2));
    CHECK_INT(hal_wifi_connect_sta("", NULL), -EINVAL);
    CHECK_INT(hal_wifi_connect_sta("a name of thirty-three characters", NULL), -EINVAL);

    up = atomic_load(&s_events[HAL_WIFI_EVENT_STA_CONNECTED]);
    CHECK_INT(hal_wifi_connect_sta("a name of thirty-two characters!", "made-up key 2"), 0);
    CHECK(within(2000, &s_events[HAL_WIFI_EVENT_STA_CONNECTED], up + 1));
}

/* ---- traffic -------------------------------------------------------------------- */

static atomic_int  s_out;
static atomic_uint s_out_bytes;
static void eth_out(uint8_t ifc, const uint8_t *f, size_t n)
{
    if (ifc != HOSTED_IF_STA) atomic_store(&s_damaged, true);
    for (size_t i = 1; i < n; i++) if (f[i] != f[0]) atomic_store(&s_damaged, true);
    atomic_fetch_add(&s_out_bytes, (unsigned)n);
    atomic_fetch_add(&s_out, 1);
}

static void *sender(void *arg)
{
    uint8_t f[1514];
    for (int i = 0; i < 1500; i++) {
        size_t n = 60 + (size_t)(i * 41) % 1455;
        memset(f, i, n);
        while (hal_wifi_tx_packet(f, n) == -ENOBUFS) {}
    }
    return arg;
}

static void test_traffic(void)
{
    fw.on_eth = eth_out;
    atomic_store(&s_out, 0);
    atomic_store(&s_out_bytes, 0);
    atomic_store(&s_frames, 0);
    atomic_store(&s_frame_bytes, 0);
    hal_wifi_set_rx_cb(on_rx, &s_frames);
    pthread_t t[2];
    for (int i = 0; i < 2; i++) pthread_create(&t[i], NULL, sender, NULL);
    unsigned want = 0;
    uint8_t  f[1514];
    for (int i = 0; i < 3000; i++) {
        size_t n = 60 + (size_t)(i * 29) % 1455;
        memset(f, i, n);
        c6_send(HOSTED_IF_STA, 0, 0, f, n);
        want += (unsigned)n;
        if (i % 40 == 0) osal_delay_ms(1);
        int8_t rssi;
        if (i % 500 == 0) CHECK_INT(hal_wifi_get_rssi(&rssi), 0);   /* requests in the middle of it */
    }
    for (int i = 0; i < 2; i++) pthread_join(t[i], NULL);
    CHECK(within(5000, &s_frames, 3000));
    CHECK_INT(atomic_load(&s_frame_bytes), want);
    CHECK(within(5000, &s_out, 3000));
    unsigned sent = 0;
    for (int i = 0; i < 1500; i++) sent += 2 * (60 + (unsigned)(i * 41) % 1455);
    CHECK_INT(atomic_load(&s_out_bytes), sent);
    CHECK(!atomic_load(&s_damaged));
    CHECK_INT(hal_wifi_tx_packet(f, HOSTED_PAYLOAD_MAX + 1), -EINVAL);

    /* held back, then let go: nothing is lost that the queue took */
    int out = atomic_load(&s_out), took = 0, full = 0;
    c6_raise(C6_STOP);
    osal_delay_ms(20);
    for (int i = 0; i < 12; i++) hal_wifi_tx_packet(f, 100) == 0 ? took++ : full++;
    CHECK_INT(took, 8);
    CHECK_INT(full, 4);
    CHECK_INT(atomic_load(&s_out), out);
    int8_t rssi;
    CHECK_INT(hal_wifi_get_rssi(&rssi), 0);         /* requests are not held back */
    c6_raise(C6_GO);
    CHECK(within(2000, &s_out, out + 8));

    /* no buffer free over there, and no interrupt when one is */
    c6_lock();
    c6.fault.hoard = true;
    c6_unlock();
    out = atomic_load(&s_out);
    for (int i = 0; i < 26; i++) (void)hal_wifi_tx_packet(f, 100);
    CHECK(atomic_load(&s_out) <= out + (int)SIM_BUFFERS);
    c6_lock();
    c6.fault.hoard = false;
    c6_unlock();
    c6_give_back(SIM_BUFFERS);
    CHECK(within(2000, &s_out, out + 26));
}

/* ---- faults ----------------------------------------------------------------------- */

static void joined(void)
{
    int up = atomic_load(&s_events[HAL_WIFI_EVENT_STA_CONNECTED]), rc;
    while ((rc = hal_wifi_connect_sta("duneos-test", "made-up key 1")) == -EAGAIN) osal_delay_ms(5);
    CHECK_INT(rc, 0);
    CHECK(within(3000, &s_events[HAL_WIFI_EVENT_STA_CONNECTED], up + 1));
}

static void test_a_lost_interrupt(void)
{
    int8_t rssi;
    c6.fault.mute = true;
    for (int i = 0; i < 5; i++) CHECK_INT(hal_wifi_get_rssi(&rssi), 0);
    int n = atomic_load(&s_frames);
    c6_send(HOSTED_IF_STA, 0, 0, "aaaa", 4);
    CHECK(within(3000, &s_frames, n + 1));
    c6.fault.mute = false;
}

static void test_a_late_answer(void)
{
    /* below the timeout of the call: it waits */
    int8_t rssi;
    fw.late_ms = 300;
    fw.late_n = 1;
    CHECK_INT(hal_wifi_get_rssi(&rssi), 0);

    /* beyond it: the answer comes while the next request waits for its own */
    uint32_t t0 = osal_uptime_ms();
    const hosted_request_t rq = { .call = HOSTED_STATION_AP };
    fw.late_n = 1;
    CHECK_INT(hosted_call(&rq, NULL, NULL, 100), -ETIMEDOUT);
    CHECK(osal_uptime_ms() - t0 < 280);
    uint8_t channel = 0;
    CHECK_INT(hal_wifi_get_ap_channel(&channel), 0);
    CHECK_INT(channel, 13);
    CHECK(hosted_is_up());

    /* never, twice: it is taken for dead */
    int down = atomic_load(&s_events[HAL_WIFI_EVENT_STA_DISCONNECTED]);
    fw.silent = 2;
    CHECK_INT(hosted_call(&rq, NULL, NULL, 50), -ETIMEDOUT);
    CHECK_INT(hosted_call(&rq, NULL, NULL, 50), -ETIMEDOUT);
    CHECK(within(2000, &s_events[HAL_WIFI_EVENT_STA_DISCONNECTED], down + 1));
    CHECK(!hosted_is_up());
    CHECK_INT(hal_wifi_get_rssi(&rssi), -ENOTCONN);
    CHECK_INT(hal_wifi_tx_packet((const uint8_t *)"aaaa", 4), -ENETDOWN);
    joined();
}

static void test_a_transfer_broken_off(void)
{
    int n = atomic_load(&s_frames);
    c6.fault.fail_reads = 1;
    c6_send(HOSTED_IF_STA, 0, 0, "bbbb", 4);
    osal_delay_ms(30);
    CHECK_INT(atomic_load(&s_frames), n);
    c6_send(HOSTED_IF_STA, 0, 0, "bbbb", 4);
    CHECK(within(2000, &s_frames, n + 1));
    CHECK(hosted_is_up());
    int out = atomic_load(&s_out);
    c6.fault.fail_writes = 1;
    CHECK_INT(hal_wifi_tx_packet((const uint8_t *)"cccc", 4), 0);
    CHECK(within(2000, &s_out, out + 1));

    int down = atomic_load(&s_events[HAL_WIFI_EVENT_STA_DISCONNECTED]);
    c6.fault.garble = true;
    c6_send(HOSTED_IF_STA, 0, 0, "dddd", 4);
    CHECK(within(2000, &s_events[HAL_WIFI_EVENT_STA_DISCONNECTED], down + 1));
    joined();
}

static void *asks(void *arg)
{
    int8_t rssi;
    *(int *)arg = hal_wifi_get_rssi(&rssi);
    return NULL;
}

static void test_a_companion_that_restarts(void)
{
    int down = atomic_load(&s_events[HAL_WIFI_EVENT_STA_DISCONNECTED]);
    fw_reset();
    /* no longer a card that was set up: every transfer fails */
    c6_lock();
    c6.alive = false;
    c6_unlock();
    CHECK(within(3000, &s_events[HAL_WIFI_EVENT_STA_DISCONNECTED], down + 1));
    joined();
    CHECK(fw.storage_ram);

    /* in the middle of a request */
    int rc = 0;
    pthread_t t;
    fw.silent = 1;
    pthread_create(&t, NULL, asks, &rc);
    osal_delay_ms(30);
    fw_reset();
    pthread_join(t, NULL);
    CHECK_INT(rc, -ENODEV);

    /* gone for good, then back */
    atomic_store(&s_gone, true);
    CHECK_INT(hal_wifi_connect_sta("duneos-test", "made-up key 1"), -ETIMEDOUT);
    hal_wifi_ap_info_t ap[4];
    int n;
    CHECK_INT(hal_wifi_scan(ap, 4, &n), -EAGAIN);
    atomic_store(&s_gone, false);
    joined();
    CHECK_INT(hal_wifi_scan(ap, 4, &n), 0);
    CHECK_INT(n, 4);
}

/* wpa_supplicant on a companion that starts, says hello and answers nothing. */
static void test_the_resets_slow_down(void)
{
    fw_reset();
    for (int i = 0; i < 2000 && hosted_is_up(); i++) osal_delay_ms(1);
    fw.fail_once[HOSTED_WIFI_INIT] = 0;
    fw.deaf = true;
    unsigned resets = c6.resets;
    uint32_t t0 = osal_uptime_ms(), at[4] = { 0 };
    for (unsigned n = 0; n < 4 && osal_uptime_ms() - t0 < 5000;) {
        uint32_t t = osal_uptime_ms();
        (void)hosted_up(HOSTED_AGAIN);
        if (c6.resets - resets > n) at[n++] = t;
        osal_delay_ms(1);
    }
    CHECK_INT(c6.resets - resets, 4);
    CHECK(at[1] - at[0] >= 100 && at[2] - at[1] >= 200 && at[3] - at[2] >= 400);
    CHECK_INT(hosted_up(HOSTED_AGAIN), -EAGAIN);
    CHECK_INT(c6.resets - resets, 4);
    CHECK_INT(hal_companion_reset(0), 0);       /* a person may */
    CHECK_INT(c6.resets - resets, 5);
    fw.deaf = false;
    joined();
}

/* ---- access point -------------------------------------------------------------------- */

static void test_access_point(void)
{
    uint8_t mac[6], ch = 0, macs[4][6];
    CHECK(hal_wifi_ap_caps() & HAL_WIFI_AP_CAP_AP);
    CHECK_INT(hal_wifi_start_ap("duneos-ap", "made-up key 3", 6, NULL), -EIO);     /* no access point in this mode */
    CHECK_INT(hal_wifi_set_mode(HAL_WIFI_MODE_APSTA), 0);
    const hal_wifi_ap_sec_t sec = { HAL_WIFI_AUTH_WPA2_WPA3_PSK, HAL_WIFI_AP_CIPHER_CCMP, HAL_WIFI_AP_PMF_CAPABLE };
    CHECK_INT(hal_wifi_start_ap("duneos-ap", "short", 6, &sec), -EINVAL);
    CHECK_INT(hal_wifi_start_ap("duneos-ap", "made-up key 3", 6, &sec), 0);
    CHECK_STR(fw.ap_ssid, "duneos-ap");
    CHECK_STR(fw.ap_key, "made-up key 3");
    CHECK_INT(fw.ap_auth, 7);
    CHECK_INT(fw.ap_cipher, 4);
    CHECK_INT(fw.ap_pmf, 1);
    CHECK_INT(fw.ap_max, DUNEOS_WIFI_AP_MAX_STATIONS);
    CHECK_INT(hal_wifi_get_ap_mac(mac), 0);
    CHECK_INT(mac[5], 0x11);
    CHECK_INT(hal_wifi_get_ap_channel(&ch), 0);
    CHECK_INT(ch, 11);                              /* the station's: one radio */

    int n = atomic_load(&s_events[HAL_WIFI_EVENT_AP_STACONNECTED]);
    c6_lock();
    memcpy(fw.joined[0], "\2\0\0\0\0\7", 6);
    memcpy(fw.joined[1], "\2\0\0\0\0\10", 6);
    fw.joined_n = 2;
    fw_event_station(HOSTED_EV_AP_JOINED, fw.joined[0]);
    c6_unlock();
    CHECK(within(2000, &s_events[HAL_WIFI_EVENT_AP_STACONNECTED], n + 1));
    CHECK_INT(hal_wifi_ap_stations(macs, 4), 2);
    CHECK_INT(macs[1][5], 8);
    CHECK_INT(hal_wifi_ap_stations(macs, 1), 1);

    int f = atomic_load(&s_frames);
    hal_wifi_set_ap_rx_cb(on_rx, &s_frames);
    c6_send(HOSTED_IF_AP, 0, 0, "eeee", 4);
    CHECK(within(2000, &s_frames, f + 1));
    CHECK_INT(hal_wifi_stop_ap(), 0);
    c6_send(HOSTED_IF_AP, 0, 0, "eeee", 4);
    CHECK_INT(hal_wifi_set_mode(HAL_WIFI_MODE_STA), 0);
    CHECK_INT(atomic_load(&s_frames), f + 1);
    CHECK_INT(hal_wifi_set_mode(HAL_WIFI_MODE_AP), -EINVAL);
}

/* ---- the companion's own firmware ------------------------------------------------------- */

static void test_update(void)
{
    bool     valid = false;
    uint16_t v[3];
    CHECK_INT(hal_companion_get_version(0, &valid, &v[0], &v[1], &v[2]), 0);
    CHECK(valid);
    CHECK(v[0] == 2 && v[1] == 3 && v[2] == 2);
    CHECK_INT(hal_companion_get_version(1, &valid, &v[0], &v[1], &v[2]), -ENODEV);
    fw.unknown_version = true;
    CHECK_INT(hal_companion_get_version(0, &valid, &v[0], &v[1], &v[2]), 0);
    CHECK(!valid);
    fw.unknown_version = false;

    uint8_t chunk[COMPANION_CHUNK_MAX];
    memset(chunk, 0x5a, sizeof chunk);
    /* all that ran before, faults included, and what comes without a BEGIN: nothing of an update went out */
    CHECK_INT(hal_companion_update_write(0, chunk, sizeof chunk), -EPERM);
    CHECK_INT(hal_companion_update_end(0), -EPERM);
    CHECK_INT(hal_companion_update_activate(0), -EPERM);
    CHECK_INT(fw.requests[266] + fw.requests[272] + fw.requests[273] + fw.requests[274], 0);

    /* nobody resets the companion under an update */
    CHECK_INT(hal_wifi_deinit(), 0);
    CHECK_INT(hal_companion_update_begin(0, 30000), 0);
    unsigned before = c6.resets;
    CHECK_INT(init(), -EBUSY);
    CHECK_INT(hosted_up(HOSTED_AGAIN), -EBUSY);
    CHECK_INT(c6.resets, before);
    for (int i = 0; i < 20; i++) CHECK_INT(hal_companion_update_write(0, chunk, sizeof chunk), 0);
    CHECK_INT(fw.update_bytes, 20 * COMPANION_CHUNK_MAX);
    CHECK_INT(hal_companion_update_end(0), 0);
    CHECK_INT(fw.updates, 1);
    CHECK_INT(hal_companion_update_activate(0), -ENOTSUP);

    /* one that restarts in the middle: the update is over, not taken up in the void */
    CHECK_INT(hal_companion_update_abort(0), 0);
    CHECK_INT(hal_companion_update_begin(0, 30000), 0);
    unsigned writes = fw.requests[HOSTED_UPDATE_WRITE];
    fw_reset();
    for (int i = 0; i < 2000 && hosted_is_up(); i++) osal_delay_ms(1);
    CHECK_INT(hal_companion_update_write(0, chunk, sizeof chunk), -EPERM);
    CHECK_INT(fw.requests[HOSTED_UPDATE_WRITE], writes);
    CHECK_INT(init(), 0);

    unsigned resets = c6.resets;
    CHECK_INT(hal_companion_reset(0), 0);
    CHECK_INT(c6.resets, resets + 1);
    joined();                                       /* the WiFi finds its way back */
    CHECK_INT(hal_wifi_deinit(), 0);
    CHECK(!fw.started);
    CHECK_INT(hal_companion_get_version(0, &valid, &v[0], &v[1], &v[2]), 0);
    CHECK(valid);
    CHECK_INT(hal_wifi_connect_sta("open", NULL), -ENODEV);
    CHECK_INT(init(), 0);
    joined();
}

/* A firmware of another generation, last: what it says of itself is enough to leave it alone. */
static void test_a_stranger(void)
{
    c6_major = 3;
    CHECK_INT(hal_companion_reset(0), -EPROTONOSUPPORT);
    CHECK(!hosted_is_up());
    c6_major = 2;
    CHECK_INT(hal_companion_reset(0), 0);
}

int main(int argc, char **argv)
{
    (void)argv;
    s_loud = argc > 1;
    world();
    c6_reset();
    port_starts();
    hal_wifi_set_event_cb(on_event, NULL);
    test_no_companion();
    test_setup();
    test_scan();
    test_station();
    test_traffic();
    test_a_lost_interrupt();
    test_a_late_answer();
    test_a_transfer_broken_off();
    test_a_companion_that_restarts();
    test_the_resets_slow_down();
    test_access_point();
    test_update();
    test_a_stranger();
    CHECK_INT(fw.crashes, 0);
    CHECK(!atomic_load(&s_damaged));
    fw_end();
    return t_report("test_hosted");
}
