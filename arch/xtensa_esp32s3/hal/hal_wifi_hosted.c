/*
 * WiFi control-plane HAL backend — the radio is an ESP32-C6 companion reached through
 * ESP-Hosted over SDIO (PORT-P4-05, ADR 013 and 072 addenda). Same duneos/hal_wifi.h as
 * hal_wifi.c; ESP-IDF and esp_hosted types stay inside this translation unit.
 *
 * esp_wifi_remote makes esp_wifi_*() RPCs to the C6, so the control plane reads like
 * hal_wifi.c. What differs is everything a remote radio adds: the transport has to come up
 * first (lazily, here, not from a constructor at boot), a call can find the companion gone
 * (-ETIMEDOUT, never an abort), and the C6 keeps its own state — see scan_run().
 *
 * The data path is esp_wifi_remote's frame-level hook (esp_wifi_internal_reg_rxcb /
 * esp_wifi_internal_tx), the same pair the Xtensa backend uses: esp_netif is not on the
 * path, lwIP stays the kernel's.
 */
#include "board_config.h"
#include "hal_wifi_hosted.h"
#include "duneos/companion.h"
#include "duneos/hal_wifi.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_private/wifi.h"
#include "esp_hosted.h"
#include "esp_err.h"
#include "driver/sdmmc_host.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "duneos/hal_wifi_hosted";

/* The slave answers its first RPC within a second or two of a reset: past this the link is
 * declared down (the hosted component's own retry loop is bounded too, but at ~25 s). */
#define TRANSPORT_UP_TIMEOUT_MS   8000
/* A scan the companion refuses (still associating from its own NVS) or aborts is retried
 * after a disconnect; three tries, then the error reaches the caller. */
#define SCAN_ATTEMPTS             3
#define SCAN_RETRY_SETTLE_MS      500
#define SCAN_ABORT_NONE           0

static hal_wifi_event_cb_t s_event_cb;
static void              *s_event_ctx;
static hal_wifi_rx_cb_t   s_rx_cb;
static void              *s_rx_ctx;

static bool         s_transport_started;
static bool         s_link_connected;
static bool         s_handlers_registered;
static bool         s_wifi_inited;
static osal_sem_t   s_transport_up;
static volatile bool s_scan_aborted;

static int errno_of(esp_err_t err)
{
    switch (err) {
    case ESP_OK:                    return 0;
    case ESP_ERR_NO_MEM:            return -ENOMEM;
    case ESP_ERR_INVALID_ARG:       return -EINVAL;
    case ESP_ERR_INVALID_STATE:     return -EBUSY;
    case ESP_ERR_TIMEOUT:           return -ETIMEDOUT;
    case ESP_ERR_NOT_FOUND:         return -ENODEV;
    case ESP_ERR_NOT_SUPPORTED:     return -ENOTSUP;
    case ESP_ERR_WIFI_NOT_INIT:     return -ENODEV;
    case ESP_ERR_WIFI_NOT_STARTED:  return -ENETDOWN;
    case ESP_ERR_WIFI_STATE:        return -EBUSY;
    case ESP_ERR_WIFI_CONN:         return -ENOTCONN;
    default:                        return -EIO;
    }
}

static hal_wifi_auth_t auth_of(wifi_auth_mode_t m)
{
    switch (m) {
    case WIFI_AUTH_OPEN:            return HAL_WIFI_AUTH_OPEN;
    case WIFI_AUTH_WEP:             return HAL_WIFI_AUTH_WEP;
    case WIFI_AUTH_WPA_PSK:         return HAL_WIFI_AUTH_WPA_PSK;
    case WIFI_AUTH_WPA2_PSK:        return HAL_WIFI_AUTH_WPA2_PSK;
    case WIFI_AUTH_WPA_WPA2_PSK:    return HAL_WIFI_AUTH_WPA_WPA2_PSK;
    case WIFI_AUTH_WPA3_PSK:        return HAL_WIFI_AUTH_WPA3_PSK;
    case WIFI_AUTH_WPA2_WPA3_PSK:   return HAL_WIFI_AUTH_WPA2_WPA3_PSK;
    case WIFI_AUTH_OWE:             return HAL_WIFI_AUTH_OWE;
    case WIFI_AUTH_WPA2_ENTERPRISE:
    case WIFI_AUTH_WPA3_ENT_192:
    case WIFI_AUTH_WPA3_ENTERPRISE:
    case WIFI_AUTH_WPA2_WPA3_ENTERPRISE:
    case WIFI_AUTH_WPA_ENTERPRISE:  return HAL_WIFI_AUTH_ENTERPRISE;
    default:                        return HAL_WIFI_AUTH_OTHER;
    }
}

static wifi_mode_t mode_of(hal_wifi_mode_t m)
{
    switch (m) {
    case HAL_WIFI_MODE_AP:    return WIFI_MODE_AP;
    case HAL_WIFI_MODE_APSTA: return WIFI_MODE_APSTA;
    case HAL_WIFI_MODE_STA:
    default:                  return WIFI_MODE_STA;
    }
}

/* The SDMMC controller is one object shared by the SD card (slot 0) and the companion (slot 1).
 * ESP-IDF's sdmmc_host_init() creates it every time it is called and the second creation fails
 * with "no available sd host controller", which aborts esp_hosted: the first creation, by
 * whoever comes first, is the only one that reaches the driver. */
esp_err_t __real_sdmmc_host_init(void);
static bool s_sdmmc_host_created;

esp_err_t __wrap_sdmmc_host_init(void)
{
    if (s_sdmmc_host_created)
        return ESP_OK;
    esp_err_t err = __real_sdmmc_host_init();
    if (err == ESP_OK || err == ESP_ERR_INVALID_STATE) {
        s_sdmmc_host_created = true;
        return ESP_OK;
    }
    return err;
}

static void on_hosted_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base; (void)data;
    if (id == ESP_HOSTED_EVENT_TRANSPORT_UP && s_transport_up)
        osal_sem_give(s_transport_up);
}

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base;

    if (id == WIFI_EVENT_SCAN_DONE) {
        const wifi_event_sta_scan_done_t *done = data;
        s_scan_aborted = done && done->status != SCAN_ABORT_NONE;
        return;
    }

    hal_wifi_event_cb_t cb = s_event_cb;
    if (!cb) return;

    int ev;
    switch (id) {
    case WIFI_EVENT_STA_CONNECTED:      ev = HAL_WIFI_EVENT_STA_CONNECTED; break;
    case WIFI_EVENT_STA_DISCONNECTED:   ev = HAL_WIFI_EVENT_STA_DISCONNECTED; break;
    case WIFI_EVENT_AP_STACONNECTED:    ev = HAL_WIFI_EVENT_AP_STACONNECTED; break;
    case WIFI_EVENT_AP_STADISCONNECTED: ev = HAL_WIFI_EVENT_AP_STADISCONNECTED; break;
    default: return;
    }
    cb(ev, s_event_ctx);
}

static int register_handlers(void)
{
    if (s_handlers_registered) return 0;

    esp_err_t err = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL);
    if (err != ESP_OK) return errno_of(err);
    err = esp_event_handler_register(ESP_HOSTED_EVENT, ESP_HOSTED_EVENT_TRANSPORT_UP,
                                     on_hosted_event, NULL);
    if (err != ESP_OK) return errno_of(err);
    s_handlers_registered = true;
    return 0;
}

static void log_companion(void)
{
    esp_hosted_coprocessor_fwver_t fw = {0};
    uint8_t mac[6] = {0};

    if (esp_hosted_get_coprocessor_fwversion(&fw) != ESP_OK) {
        klog_w(TAG, "companion esp32c6: slave version unreadable, pinned %s: %s",
               DUNEOS_COMPANION0_VERSION, companion_verdict_name(COMPANION_VERDICT_UNREADABLE));
        return;
    }
    esp_wifi_get_mac(WIFI_IF_STA, mac);

    companion_version_t running = { (uint16_t)fw.major1, (uint16_t)fw.minor1, (uint16_t)fw.patch1 };
    companion_version_t pinned;
    uint8_t verdict = COMPANION_VERDICT_UNREADABLE;
    if (companion_version_parse(DUNEOS_COMPANION0_VERSION, &pinned) == 0)
        verdict = companion_verdict(1, &running, &pinned);
    klog_i(TAG, "companion esp32c6: esp_hosted slave %u.%u.%u, host component %d.%d.%d, "
                "pinned %s: %s, STA MAC %02x:%02x:%02x:%02x:%02x:%02x",
           (unsigned)fw.major1, (unsigned)fw.minor1, (unsigned)fw.patch1,
           ESP_HOSTED_VERSION_MAJOR_1, ESP_HOSTED_VERSION_MINOR_1, ESP_HOSTED_VERSION_PATCH_1,
           DUNEOS_COMPANION0_VERSION, companion_verdict_name(verdict),
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    if (ESP_HOSTED_VERSION_VAL(fw.major1, fw.minor1, fw.patch1) <
        ESP_HOSTED_VERSION_VAL(ESP_HOSTED_VERSION_MAJOR_1, ESP_HOSTED_VERSION_MINOR_1,
                               ESP_HOSTED_VERSION_PATCH_1))
        klog_w(TAG, "companion firmware is older than the host component: version mismatch");
}

/* The link for a caller that is not the WiFi stack: the companion firmware backend reads the
 * version and sends update RPCs without esp_wifi ever having been started. esp_wifi_init()
 * resets and reconnects the slave itself, so a link the WiFi stack brought up is left alone. */
int hal_wifi_hosted_link_up(void)
{
    if (s_wifi_inited || s_link_connected)
        return 0;

    esp_err_t err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
        return errno_of(err);
    if (!s_transport_started) {
        if (esp_hosted_init() != ESP_OK)
            return -EIO;
        s_transport_started = true;
    }
    if (esp_hosted_connect_to_slave() != ESP_OK)
        return -ETIMEDOUT;
    s_link_connected = true;
    return 0;
}

int hal_wifi_init(const hal_wifi_config_t *cfg)
{
    if (!cfg) return -EINVAL;
    if (s_wifi_inited) return errno_of(esp_wifi_set_mode(mode_of(cfg->mode)));

    esp_err_t err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return errno_of(err);

    if (!s_transport_up) {
        s_transport_up = osal_sem_create_binary();
        if (!s_transport_up) return -ENOMEM;
    }
    int rc = register_handlers();
    if (rc != 0) return rc;

    osal_mem_info_t psram;
    osal_mem_info(OSAL_MEM_EXTERNAL, &psram);
    size_t psram_before = psram.total_free;

    if (!s_transport_started) {
        /* esp_hosted_init() creates the channels and the transport tasks; the slave is reset
         * and connected by the first esp_wifi_init() below. */
        if (esp_hosted_init() != ESP_OK) return -EIO;
        s_transport_started = true;
    }

    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&ic);
    if (err != ESP_OK) {
        klog_e(TAG, "companion did not answer: esp_wifi_init failed (%d)", (int)err);
        /* esp_wifi_remote answers ESP_FAIL when the link never came up. */
        return err == ESP_FAIL ? -ETIMEDOUT : errno_of(err);
    }
    if (osal_sem_take(s_transport_up, 0) != 0 && s_transport_up) {
        /* The event may already have been consumed by the hosted component's own wait; the
         * RPC above answering is the proof the link is up. */
    }

    /* Credentials DuneOS passes stay in the companion's RAM (never its NVS), and whatever
     * the C6 associated to on its own at power-up is dropped. */
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    err = esp_wifi_set_mode(mode_of(cfg->mode));
    if (err != ESP_OK) return errno_of(err);
    err = esp_wifi_start();
    if (err != ESP_OK) return errno_of(err);
    esp_wifi_disconnect();

    s_wifi_inited = true;
    osal_mem_info(OSAL_MEM_EXTERNAL, &psram);
    klog_i(TAG, "bring-up done; PSRAM free %zu before, %zu after", psram_before, psram.total_free);
    log_companion();
    return 0;
}

static int cmp_rssi_desc(const void *a, const void *b)
{
    const wifi_ap_record_t *ra = a, *rb = b;
    return (int)rb->rssi - (int)ra->rssi;
}

/* One blocking scan, retried when the companion refuses or aborts it. The C6 keeps its own
 * NVS and associates on its own: a scan started while that is in flight is refused
 * (ESP_ERR_WIFI_STATE) or ends aborted (SCAN_DONE status 1). Disconnecting and waiting
 * lets the next attempt through. */
static int scan_blocking(const wifi_scan_config_t *cfg)
{
    int last = -EIO;

    for (int attempt = 0; attempt < SCAN_ATTEMPTS; attempt++) {
        s_scan_aborted = false;
        esp_err_t err = esp_wifi_scan_start(cfg, true);
        if (err == ESP_OK && !s_scan_aborted) return 0;

        last = err == ESP_OK ? -EBUSY : errno_of(err);
        esp_wifi_clear_ap_list();
        esp_wifi_disconnect();
        osal_delay_ms(SCAN_RETRY_SETTLE_MS);
    }
    return last;
}

static int scan_run(const wifi_scan_config_t *cfg, hal_wifi_ap_info_t *out,
                    size_t max, int *count)
{
    if (!out || !count) return -EINVAL;
    *count = 0;

    int rc = scan_blocking(cfg);
    if (rc != 0) return rc;

    /* esp_wifi_scan_get_ap_records() over the remote does not shrink *number: the count
     * is the one esp_wifi_scan_get_ap_num() reports, never what the records call leaves. */
    uint16_t n = 0;
    esp_err_t err = esp_wifi_scan_get_ap_num(&n);
    if (err != ESP_OK) {
        esp_wifi_clear_ap_list();
        return errno_of(err);
    }
    if (n == 0) {
        esp_wifi_clear_ap_list();
        return 0;
    }
    if (n > max) n = (uint16_t)max;

    wifi_ap_record_t *recs = malloc((size_t)n * sizeof(*recs));
    if (!recs) {
        esp_wifi_clear_ap_list();
        return -ENOMEM;
    }
    uint16_t asked = n;
    err = esp_wifi_scan_get_ap_records(&asked, recs);
    if (err != ESP_OK) {
        free(recs);
        return errno_of(err);
    }

    qsort(recs, n, sizeof(*recs), cmp_rssi_desc);

    size_t written = 0;
    for (size_t i = 0; i < n && written < max; i++) {
        memcpy(out[written].ssid, recs[i].ssid, sizeof(out[written].ssid) - 1);
        out[written].ssid[sizeof(out[written].ssid) - 1] = '\0';
        memcpy(out[written].bssid, recs[i].bssid, sizeof(out[written].bssid));
        out[written].rssi    = recs[i].rssi;
        out[written].channel = recs[i].primary;
        out[written].auth    = auth_of(recs[i].authmode);
        written++;
    }

    free(recs);
    *count = (int)written;
    return 0;
}

int hal_wifi_scan(hal_wifi_ap_info_t *out, size_t max, int *count)
{
    return scan_run(NULL, out, max, count);
}

int hal_wifi_survey(hal_wifi_ap_info_t *out, size_t max, int *count, bool passive)
{
    wifi_scan_config_t cfg = {
        .show_hidden = true,
        .scan_type   = passive ? WIFI_SCAN_TYPE_PASSIVE : WIFI_SCAN_TYPE_ACTIVE,
    };
    return scan_run(&cfg, out, max, count);
}

int hal_wifi_stop(void)
{
    esp_err_t err = esp_wifi_stop();
    if (err != ESP_OK && err != ESP_ERR_WIFI_NOT_INIT) return errno_of(err);
    return 0;
}

int hal_wifi_deinit(void)
{
    return -EOPNOTSUPP;
}

int hal_wifi_get_mac(uint8_t mac[6])
{
    if (!mac) return -EINVAL;
    return errno_of(esp_wifi_get_mac(WIFI_IF_STA, mac));
}

int hal_wifi_get_ap_info(hal_wifi_ap_info_t *out)
{
    if (!out) return -EINVAL;

    wifi_ap_record_t ap;
    esp_err_t err = esp_wifi_sta_get_ap_info(&ap);
    if (err != ESP_OK) return errno_of(err);

    memset(out, 0, sizeof(*out));
    memcpy(out->ssid, ap.ssid, sizeof(out->ssid) - 1);
    memcpy(out->bssid, ap.bssid, sizeof(out->bssid));
    out->rssi    = ap.rssi;
    out->channel = ap.primary;
    out->auth    = auth_of(ap.authmode);
    return 0;
}

int hal_wifi_connect_sta(const char *ssid, const char *psk)
{
    if (!ssid) return -EINVAL;

    wifi_config_t wc;
    memset(&wc, 0, sizeof(wc));
    strlcpy((char *)wc.sta.ssid, ssid, sizeof(wc.sta.ssid));
    if (psk && psk[0] != '\0') {
        strlcpy((char *)wc.sta.password, psk, sizeof(wc.sta.password));
        wc.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        wc.sta.threshold.authmode = WIFI_AUTH_OPEN;
    }

    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &wc);
    memset(&wc, 0, sizeof(wc));
    if (err != ESP_OK) return errno_of(err);

    err = esp_wifi_start();
    if (err != ESP_OK) return errno_of(err);

    err = esp_wifi_connect();
    return errno_of(err);
}

int hal_wifi_disconnect(void)
{
    esp_err_t err = esp_wifi_disconnect();
    if (err != ESP_OK && err != ESP_ERR_WIFI_NOT_STARTED) return errno_of(err);
    return 0;
}

/* A soft-AP over the companion chip is not supported (WIFI-AP-01): every AP call
 * answers before it touches the radio. */
unsigned hal_wifi_ap_caps(void)
{
    return 0;
}

int hal_wifi_start_ap(const char *ssid, const char *psk, uint8_t channel, const hal_wifi_ap_sec_t *sec)
{
    (void)ssid; (void)psk; (void)channel; (void)sec;
    return -ENOTSUP;
}

int hal_wifi_set_mode(hal_wifi_mode_t mode)
{
    (void)mode;
    return -ENOTSUP;
}

int hal_wifi_stop_ap(void)
{
    return -ENOTSUP;
}

int hal_wifi_get_ap_mac(uint8_t mac[6])
{
    (void)mac;
    return -ENOTSUP;
}

int hal_wifi_get_ap_channel(uint8_t *out)
{
    (void)out;
    return -ENOTSUP;
}

int hal_wifi_ap_stations(uint8_t (*macs)[6], int max)
{
    (void)macs; (void)max;
    return -ENOTSUP;
}

int hal_wifi_set_ap_rx_cb(hal_wifi_rx_cb_t cb, void *ctx)
{
    (void)cb; (void)ctx;
    return -ENOTSUP;
}

int hal_wifi_ap_tx_packet(const uint8_t *data, size_t len)
{
    (void)data; (void)len;
    return -ENOTSUP;
}

int hal_wifi_get_rssi(int8_t *out)
{
    if (!out) return -EINVAL;

    wifi_ap_record_t ap;
    esp_err_t err = esp_wifi_sta_get_ap_info(&ap);
    if (err != ESP_OK) return errno_of(err);

    *out = ap.rssi;
    return 0;
}

void hal_wifi_set_event_cb(hal_wifi_event_cb_t cb, void *ctx)
{
    s_event_cb  = cb;
    s_event_ctx = ctx;
}

static esp_err_t rx_shim(void *buffer, uint16_t len, void *eb)
{
    hal_wifi_rx_cb_t cb = s_rx_cb;
    if (cb) cb((const uint8_t *)buffer, len, s_rx_ctx);
    if (eb) esp_wifi_internal_free_rx_buffer(eb);
    return ESP_OK;
}

int hal_wifi_set_rx_cb(hal_wifi_rx_cb_t cb, void *ctx)
{
    s_rx_cb  = cb;
    s_rx_ctx = ctx;

    esp_err_t err = esp_wifi_internal_reg_rxcb(WIFI_IF_STA, cb ? rx_shim : NULL);
    return errno_of(err);
}

int hal_wifi_tx_packet(const uint8_t *data, size_t len)
{
    if (!data || len == 0) return -EINVAL;

    int err = esp_wifi_internal_tx(WIFI_IF_STA, (void *)data, (uint16_t)len);
    return errno_of((esp_err_t)err);
}

int hal_wifi_raw_ready(void)
{
    return -ENOTSUP;
}

int hal_wifi_raw_tx(int iface, const void *frame, size_t len)
{
    (void)iface; (void)frame; (void)len;
    return -ENOTSUP;
}
