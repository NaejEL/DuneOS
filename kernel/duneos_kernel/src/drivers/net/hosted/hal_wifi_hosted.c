/*
 * duneos/hal_wifi.h for a board whose radio is a companion chip with Espressif's esp_hosted firmware.
 *
 * The companion keeps a state of its own: a network its flash remembers and it joins by itself, and nothing
 * at all after a restart. So it is reset before it is set up, and told neither to read nor to write that
 * memory; and when it is lost, the next scan or connection sets it up again.
 *
 * Its firmware takes a station's configuration at once only when it has none. A new one is noted, the old
 * network joined first, and the new one applied when that association ends, which nobody follows with a
 * connection. So a change of network goes through a reset; and even the first configuration stays marked
 * as new, which ends the association it was made for, until it is sent again unchanged.
 */
#include "board_config.h"
#include "hal_wifi_hosted.h"
#include "duneos/companion.h"
#include "duneos/hal_wifi.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "duneos/wifi.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "duneos/hal_wifi_hosted";

#define CALL_MS            5000u
#define INIT_MS            10000u
#define SCAN_MS            20000u
#define SCAN_ATTEMPTS      3
#define SCAN_SETTLE_MS     500u
#define SCAN_RECORDS_MAX   48           /* of some 110 bytes each: within HOSTED_CONTROL_MAX */

#define SSID_MAX           32
#define KEY_MIN            8
#define KEY_MAX            63
#define KEY_HEX            64
#define STATIONS_MAX       10

#define REASON_WE_LEFT     8u           /* 802.11: disassociated because the station is leaving */

static hal_wifi_event_cb_t s_event_cb;
static void               *s_event_ctx;
typedef struct {
    hal_wifi_rx_cb_t cb;
    void            *ctx;
} rx_t;
static rx_t s_rx, s_ap_rx;

static osal_rmutex_t   s_setup;
static hal_wifi_mode_t s_mode;
static bool            s_wanted;        /* between hal_wifi_init() and hal_wifi_deinit() */
static bool            s_set_up;        /* the companion has had its setup since its last reset */
static volatile bool   s_radio;         /* and it still runs with it */
static volatile bool   s_associated;
static volatile bool   s_scan_broken_off;
static volatile bool   s_own_reset;     /* nobody has lost anything */
static bool            s_ap;
static uint64_t        s_network;       /* a digest of the one the companion is configured for, 0 none */

/* ---- numbers ---------------------------------------------------------------------- */

/* The firmware's authentication modes, from 0. */
static const hal_wifi_auth_t k_auth[] = {
    HAL_WIFI_AUTH_OPEN, HAL_WIFI_AUTH_WEP, HAL_WIFI_AUTH_WPA_PSK, HAL_WIFI_AUTH_WPA2_PSK,
    HAL_WIFI_AUTH_WPA_WPA2_PSK, HAL_WIFI_AUTH_ENTERPRISE, HAL_WIFI_AUTH_WPA3_PSK, HAL_WIFI_AUTH_WPA2_WPA3_PSK,
    HAL_WIFI_AUTH_OTHER /* WAPI */, HAL_WIFI_AUTH_OWE, HAL_WIFI_AUTH_ENTERPRISE, HAL_WIFI_AUTH_OTHER,
    HAL_WIFI_AUTH_OTHER, HAL_WIFI_AUTH_OTHER, HAL_WIFI_AUTH_ENTERPRISE, HAL_WIFI_AUTH_ENTERPRISE,
    HAL_WIFI_AUTH_ENTERPRISE,
};
#define AUTH_N   (sizeof k_auth / sizeof k_auth[0])
#define AUTH_WPA2 3u

static hal_wifi_auth_t auth_of(uint8_t n)
{
    return n < AUTH_N ? k_auth[n] : HAL_WIFI_AUTH_OTHER;
}

static uint8_t auth_number(hal_wifi_auth_t a)
{
    for (uint8_t i = 0; i < AUTH_N; i++) if (k_auth[i] == a) return i;
    return AUTH_WPA2;
}

static uint8_t cipher_number(hal_wifi_ap_cipher_t c)
{
    switch (c) {
    case HAL_WIFI_AP_CIPHER_TKIP:      return 3;
    case HAL_WIFI_AP_CIPHER_CCMP:      return 4;
    case HAL_WIFI_AP_CIPHER_TKIP_CCMP: return 5;
    case HAL_WIFI_AP_CIPHER_GCMP:      return 8;
    case HAL_WIFI_AP_CIPHER_GCMP256:   return 9;
    default:                           return 0;
    }
}

static int mode_number(hal_wifi_mode_t m)
{
    return m == HAL_WIFI_MODE_AP ? HOSTED_MODE_AP : m == HAL_WIFI_MODE_APSTA ? HOSTED_MODE_APSTA : HOSTED_MODE_STA;
}

/* ---- from the companion ------------------------------------------------------------- */

static void tell(int event)
{
    hal_wifi_event_cb_t cb = s_event_cb;
    if (cb) cb(event, s_event_ctx);
}

static void on_event(const hosted_msg_t *m)
{
    hosted_event_t e;
    if (hosted_event_parse(m, &e) != 0) return;
    switch (m->id) {
    case HOSTED_EV_SCAN_DONE:
        if (e.status) s_scan_broken_off = true;
        break;
    case HOSTED_EV_CONNECTED:
        s_associated = true;
        tell(HAL_WIFI_EVENT_STA_CONNECTED);
        break;
    case HOSTED_EV_DISCONNECTED:
        s_associated = false;
        klog_i(TAG, "station link down, reason %u", (unsigned)e.reason);
        tell(e.reason == REASON_WE_LEFT ? HAL_WIFI_EVENT_STA_LEFT : HAL_WIFI_EVENT_STA_DISCONNECTED);
        break;
    case HOSTED_EV_AP_JOINED:
        tell(HAL_WIFI_EVENT_AP_STACONNECTED);
        break;
    case HOSTED_EV_AP_LEFT:
        tell(HAL_WIFI_EVENT_AP_STADISCONNECTED);
        break;
    default:
        break;
    }
}

static void on_data(uint8_t ifc, const uint8_t *frame, size_t len)
{
    rx_t rx = ifc == HOSTED_IF_AP ? s_ap_rx : s_rx;
    if (rx.cb) rx.cb(frame, len, rx.ctx);
}

static void on_down(void)
{
    bool was = s_radio, associated = s_associated;
    s_radio = s_set_up = s_associated = s_ap = false;
    s_network = 0;
    if (was && !s_own_reset)          tell(HAL_WIFI_EVENT_STA_DISCONNECTED);
    else if (was && associated)       tell(HAL_WIFI_EVENT_STA_LEFT);
}

static const hosted_client_t k_client = { .data = on_data, .event = on_event, .down = on_down };

/* ---- setting it up -------------------------------------------------------------------- */

static int call(hosted_call_t what, int32_t num)
{
    return hosted_call(&(hosted_request_t){ .call = (uint16_t)what, .num = num }, NULL, NULL, CALL_MS);
}

static int call_body(hosted_call_t what, void (*body)(pb_writer_t *, const void *), const void *arg, uint32_t ms)
{
    return hosted_call(&(hosted_request_t){ .call = (uint16_t)what, .body = body, .arg = arg }, NULL, NULL, ms);
}

int hal_wifi_hosted_link_up(hosted_how_t how)
{
    int rc = hosted_start(&hosted_port, &k_client);
    return rc != 0 ? rc : hosted_up(how);
}

static void log_companion(void)
{
    hosted_hello_t h;
    hosted_hello(&h);
    companion_version_t running = { (uint16_t)(h.version >> 16 & 0xff), (uint16_t)(h.version >> 8 & 0xff),
                                    (uint16_t)(h.version & 0xff) };
    companion_version_t pinned;
    uint8_t verdict = COMPANION_VERDICT_UNREADABLE;
    if (h.version && companion_version_parse(DUNEOS_COMPANION0_VERSION, &pinned) == 0)
        verdict = companion_verdict(1, &running, &pinned);
    klog_i(TAG, "companion: esp_hosted firmware %u.%u.%u, pinned %s: %s", (unsigned)running.major,
           (unsigned)running.minor, (unsigned)running.patch, DUNEOS_COMPANION0_VERSION, companion_verdict_name(verdict));
}

static int set_up(void)
{
    int rc = hal_wifi_hosted_link_up(s_set_up ? HOSTED_AGAIN : HOSTED_IF_DOWN);
    if (rc != 0) return rc;
    s_set_up = true;
    rc = call_body(HOSTED_WIFI_INIT, hosted_body_init, NULL, INIT_MS);
    if (rc == 0) rc = call(HOSTED_SET_STORAGE, 1);
    if (rc == 0) rc = call(HOSTED_SET_MODE, mode_number(s_mode));
    if (rc == 0) rc = call(HOSTED_WIFI_START, 0);
    if (rc == 0) (void)call(HOSTED_DISCONNECT, 0);
    return rc;
}

static bool running(void)
{
    return s_radio && hosted_is_up();
}

/* The radio runs with our setup, or is made to. */
static int ready(void)
{
    if (!s_wanted) return -ENODEV;
    if (running()) return 0;
    if (osal_rmutex_lock(s_setup, INIT_MS) != 0) return -ETIMEDOUT;
    int rc = running() ? 0 : set_up();
    if (rc == 0 && !s_radio) {
        s_radio = true;
        log_companion();
    }
    if (rc == 0 && !running()) rc = -ENODEV;
    osal_rmutex_unlock(s_setup);
    return rc;
}

/* The same radio, with no network in it. */
static int start_over(void)
{
    if (osal_rmutex_lock(s_setup, INIT_MS) != 0) return -ETIMEDOUT;
    s_own_reset = true;
    int rc = set_up();
    s_own_reset = false;
    s_radio = rc == 0;
    osal_rmutex_unlock(s_setup);
    return rc;
}

int hal_wifi_init(const hal_wifi_config_t *cfg)
{
    if (!cfg) return -EINVAL;
    if (!s_setup && !(s_setup = osal_rmutex_create())) return -ENOMEM;
    bool again = s_wanted && s_radio;
    s_mode = cfg->mode;
    s_wanted = true;
    if (again) return call(HOSTED_SET_MODE, mode_number(s_mode));
    int rc = ready();
    if (rc != 0) s_wanted = false;
    return rc;
}

int hal_wifi_stop(void)
{
    return s_radio ? call(HOSTED_WIFI_STOP, 0) : 0;
}

/* The link stays: a firmware update may be on it. */
int hal_wifi_deinit(void)
{
    if (!s_setup) return 0;
    if (osal_rmutex_lock(s_setup, INIT_MS) != 0) return -ETIMEDOUT;
    int rc = s_radio ? call(HOSTED_WIFI_STOP, 0) : 0;
    s_wanted = s_radio = s_associated = false;
    osal_rmutex_unlock(s_setup);
    if (rc != 0) klog_w(TAG, "the companion did not stop its radio: %d", rc);
    return 0;
}

/* ---- scan ------------------------------------------------------------------------------- */

typedef struct {
    hosted_ap_t *ap;
    int          max, n;
} records_t;

static void take_records(void *ctx, const hosted_msg_t *m)
{
    records_t *r = ctx;
    r->n = hosted_reply_aps(m, r->ap, r->max);
}

static void take_count(void *ctx, const hosted_msg_t *m)
{
    *(int64_t *)ctx = hosted_reply_int(m, 2);
}

/* The companion refuses a scan, or breaks it off, while it joins a network. */
static int scan_blocking(const hosted_scan_t *scan, int64_t *found)
{
    int rc = -EIO;
    for (int i = 0; i < SCAN_ATTEMPTS; i++) {
        rc = ready();
        if (rc != 0) return rc;
        s_scan_broken_off = false;
        rc = call_body(HOSTED_SCAN_START, hosted_body_scan, scan, SCAN_MS);
        /* the event may come after the reply, but not after the next one */
        if (rc == 0)
            rc = hosted_call(&(hosted_request_t){ .call = HOSTED_SCAN_COUNT }, take_count, found, CALL_MS);
        if (rc == 0 && s_scan_broken_off) rc = -EBUSY;
        if (rc == 0 || rc == -ENODEV) return rc;
        (void)call(HOSTED_SCAN_CLEAR, 0);
        (void)call(HOSTED_DISCONNECT, 0);
        osal_delay_ms(SCAN_SETTLE_MS);
    }
    return rc;
}

static void ap_info(hal_wifi_ap_info_t *out, const hosted_ap_t *ap)
{
    memset(out, 0, sizeof *out);
    memcpy(out->ssid, ap->ssid, sizeof out->ssid);
    memcpy(out->bssid, ap->bssid, sizeof out->bssid);
    out->rssi = ap->rssi;
    out->channel = ap->channel;
    out->auth = auth_of(ap->auth);
}

static int by_strength(const void *a, const void *b)
{
    return ((const hosted_ap_t *)b)->rssi - ((const hosted_ap_t *)a)->rssi;
}

static int scan_run(const hosted_scan_t *scan, hal_wifi_ap_info_t *out, size_t max, int *count)
{
    if (!out || !count) return -EINVAL;
    *count = 0;
    int64_t found = 0;
    int     rc = scan_blocking(scan, &found);
    if (rc != 0) return rc;

    int want = found > SCAN_RECORDS_MAX ? SCAN_RECORDS_MAX : (int)found;
    records_t r = { .max = want };
    if (want > 0 && max > 0) r.ap = malloc((size_t)want * sizeof *r.ap);
    if (!r.ap) {
        (void)call(HOSTED_SCAN_CLEAR, 0);
        return want > 0 && max > 0 ? -ENOMEM : 0;
    }
    /* the firmware gives the strongest first, and forgets the rest */
    rc = hosted_call(&(hosted_request_t){ .call = HOSTED_SCAN_RECORDS, .num = want }, take_records, &r, CALL_MS);
    if (rc == 0) {
        qsort(r.ap, (size_t)r.n, sizeof *r.ap, by_strength);
        for (int i = 0; i < r.n && (size_t)i < max; i++) ap_info(&out[(*count)++], &r.ap[i]);
    }
    free(r.ap);
    return rc;
}

int hal_wifi_scan(hal_wifi_ap_info_t *out, size_t max, int *count)
{
    return scan_run(&(hosted_scan_t){ .plain = true }, out, max, count);
}

int hal_wifi_survey(hal_wifi_ap_info_t *out, size_t max, int *count, bool passive)
{
    return scan_run(&(hosted_scan_t){ .hidden = true, .passive = passive }, out, max, count);
}

/* ---- station ------------------------------------------------------------------------------ */

/* FNV-1a over the name and the key, their ends included. */
static uint64_t digest(const char *ssid, const char *key)
{
    uint64_t h = 0xcbf29ce484222325u;
    for (int k = 0; k < 2; k++)
        for (const char *p = k ? (key ? key : "") : ssid;; p++) {
            h = (h ^ (uint8_t)*p) * 0x100000001b3u;
            if (!*p) break;
        }
    return h ? h : 1;
}

int hal_wifi_connect_sta(const char *ssid, const char *psk)
{
    if (!ssid) return -EINVAL;
    size_t key = psk ? strlen(psk) : 0;
    if (ssid[0] == '\0' || strlen(ssid) > SSID_MAX || key > KEY_HEX) return -EINVAL;
    int rc = ready();
    if (rc != 0) return rc;
    const uint64_t network = digest(ssid, psk);
    if (s_network && s_network != network && !s_ap) {
        rc = start_over();
        if (rc != 0) return rc;
    }
    const hosted_station_t s = { .ssid = ssid, .key = psk, .least_auth = key ? AUTH_WPA2 : 0 };
    rc = call_body(HOSTED_SET_CONFIG, hosted_body_station, &s, CALL_MS);
    if (rc == 0 && s_network != network) rc = call_body(HOSTED_SET_CONFIG, hosted_body_station, &s, CALL_MS);
    if (rc == 0) s_network = network;
    if (rc == 0) rc = call(HOSTED_WIFI_START, 0);
    if (rc == 0) rc = call(HOSTED_CONNECT, 0);
    return rc;
}

int hal_wifi_disconnect(void)
{
    int rc = s_radio ? call(HOSTED_DISCONNECT, 0) : 0;
    return rc == -ENETDOWN ? 0 : rc;
}

static void take_mac(void *ctx, const hosted_msg_t *m)
{
    (void)hosted_reply_mac(m, ctx);
}

static int mac_of(int which, uint8_t mac[6])
{
    if (!mac) return -EINVAL;
    if (!s_radio) return -ENODEV;
    return hosted_call(&(hosted_request_t){ .call = HOSTED_GET_MAC, .num = which }, take_mac, mac, CALL_MS);
}

int hal_wifi_get_mac(uint8_t mac[6])    { return mac_of(0, mac); }
int hal_wifi_get_ap_mac(uint8_t mac[6]) { return mac_of(1, mac); }

int hal_wifi_get_ap_info(hal_wifi_ap_info_t *out)
{
    if (!out) return -EINVAL;
    if (!s_radio) return -ENOTCONN;
    hosted_ap_t ap;
    records_t   r = { .ap = &ap, .max = 1 };
    int rc = hosted_call(&(hosted_request_t){ .call = HOSTED_STATION_AP }, take_records, &r, CALL_MS);
    if (rc != 0) return rc;
    if (r.n == 0) return -ENOTCONN;
    ap_info(out, &ap);
    return 0;
}

int hal_wifi_get_rssi(int8_t *out)
{
    if (!out) return -EINVAL;
    hal_wifi_ap_info_t ap;
    int rc = hal_wifi_get_ap_info(&ap);
    if (rc == 0) *out = ap.rssi;
    return rc;
}

void hal_wifi_set_event_cb(hal_wifi_event_cb_t cb, void *ctx)
{
    s_event_cb  = cb;
    s_event_ctx = ctx;
}

int hal_wifi_set_rx_cb(hal_wifi_rx_cb_t cb, void *ctx)
{
    s_rx = (rx_t){ .cb = cb, .ctx = ctx };
    return 0;
}

int hal_wifi_tx_packet(const uint8_t *data, size_t len)
{
    return s_radio ? hosted_tx(HOSTED_IF_STA, data, len) : -ENETDOWN;
}

/* ---- access point --------------------------------------------------------------------------- */

unsigned hal_wifi_ap_caps(void)
{
    return HAL_WIFI_AP_CAP_AP | HAL_WIFI_AP_CAP_SAE;
}

int hal_wifi_start_ap(const char *ssid, const char *psk, uint8_t channel, const hal_wifi_ap_sec_t *sec)
{
    size_t n = ssid ? strlen(ssid) : 0, key = psk ? strlen(psk) : 0;
    if (n < 1 || n > SSID_MAX || (key && (key < KEY_MIN || key > KEY_MAX))) return -EINVAL;
    if (!s_radio) return -ENODEV;
    hosted_ap_config_t ap = { .ssid = ssid, .key = psk, .channel = channel, .stations = DUNEOS_WIFI_AP_MAX_STATIONS };
    if (key) {
        ap.auth = AUTH_WPA2;
        if (sec) {
            ap.auth = auth_number(sec->auth);
            ap.cipher = cipher_number(sec->cipher);
            ap.pmf_capable = sec->pmf != HAL_WIFI_AP_PMF_DEFAULT || sec->auth == HAL_WIFI_AUTH_WPA3_PSK;
            ap.pmf_required = sec->pmf == HAL_WIFI_AP_PMF_REQUIRED;
        }
    }
    int rc = call_body(HOSTED_SET_CONFIG, hosted_body_ap, &ap, CALL_MS);
    if (rc == 0) rc = call(HOSTED_WIFI_START, 0);
    s_ap = rc == 0;
    return rc;
}

int hal_wifi_set_mode(hal_wifi_mode_t mode)
{
    if (mode != HAL_WIFI_MODE_STA && mode != HAL_WIFI_MODE_APSTA) return -EINVAL;
    int rc = ready();
    if (rc != 0) return rc;
    rc = call(HOSTED_SET_MODE, mode_number(mode));
    if (rc == 0 && mode == HAL_WIFI_MODE_STA) s_ap = false;
    return rc;
}

/* Its stations go with the mode, which the caller changes next. */
int hal_wifi_stop_ap(void)
{
    return hal_wifi_set_ap_rx_cb(NULL, NULL);
}

static void take_channel(void *ctx, const hosted_msg_t *m)
{
    *(uint8_t *)ctx = (uint8_t)hosted_reply_int(m, 2);
}

int hal_wifi_get_ap_channel(uint8_t *out)
{
    if (!out) return -EINVAL;
    if (!s_radio) return -ENODEV;
    return hosted_call(&(hosted_request_t){ .call = HOSTED_GET_CHANNEL }, take_channel, out, CALL_MS);
}

typedef struct {
    uint8_t mac[STATIONS_MAX][6];
    int     n;
} stations_t;

static void take_stations(void *ctx, const hosted_msg_t *m)
{
    stations_t *s = ctx;
    s->n = hosted_reply_stations(m, s->mac, STATIONS_MAX);
}

int hal_wifi_ap_stations(uint8_t (*macs)[6], int max)
{
    if (!macs || max <= 0) return -EINVAL;
    if (!s_radio) return -ENODEV;
    stations_t s = { .n = 0 };
    int rc = hosted_call(&(hosted_request_t){ .call = HOSTED_AP_STATIONS }, take_stations, &s, CALL_MS);
    if (rc != 0) return rc;
    int n = s.n < max ? s.n : max;
    memcpy(macs, s.mac, (size_t)n * 6);
    return n;
}

int hal_wifi_set_ap_rx_cb(hal_wifi_rx_cb_t cb, void *ctx)
{
    s_ap_rx = (rx_t){ .cb = cb, .ctx = ctx };
    return 0;
}

int hal_wifi_ap_tx_packet(const uint8_t *data, size_t len)
{
    return s_radio ? hosted_tx(HOSTED_IF_AP, data, len) : -ENETDOWN;
}

/* No version of the firmware sends or hands over raw frames. */
int hal_wifi_raw_ready(void)
{
    return -ENOTSUP;
}

int hal_wifi_raw_tx(int iface, const void *frame, size_t len)
{
    (void)iface; (void)frame; (void)len;
    return -ENOTSUP;
}
