/*
 * WiFi control-plane HAL backend — ESP-IDF esp_wifi + esp_event (ADR 013).
 * ESP-IDF types stay entirely inside this translation unit; the public header
 * duneos/hal_wifi.h carries none of them.
 *
 * The control plane (scan, associate, RSSI, events) and the data plane
 * (hal_wifi_tx_packet / hal_wifi_set_rx_cb) of the station interface. The
 * link-layer driver (drv_wifi.c + wifi_netif.c) owns lwIP and DHCP; nothing here
 * touches esp_netif (Phase 27 N3).
 */
#include "duneos/hal_wifi.h"
#include "duneos/klog.h"
#include "wifi_shared.h"

#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_private/wifi.h"
#include "nvs_flash.h"
#include "soc/soc_caps.h"
#include "esp_err.h"

#include <errno.h>
#include <string.h>

static const char *TAG = "duneos/hal_wifi";

static hal_wifi_event_cb_t s_event_cb;
static void              *s_event_ctx;
static hal_wifi_rx_cb_t   s_rx_cb;
static void              *s_rx_ctx;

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

/* A volatile store loop: a plain memset of a dead local is removed by the compiler. */
static void wipe(void *p, size_t n)
{
    volatile uint8_t *v = p;
    while (n--) *v++ = 0;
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

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data);

static int shared_handler_register(void)
{
    esp_err_t a = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                             on_wifi_event, NULL);
    if (a != ESP_OK) klog_w(TAG, "event handler register failed");
    return errno_of(a);
}

static void shared_handler_unregister(void)
{
    esp_event_handler_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event);
}

static int shared_nvs_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        err = nvs_flash_init();
    }
    return errno_of(err);
}

static void shared_nvs_deinit(void)
{
    nvs_flash_deinit();
}

static int shared_loop_create(void)
{
    esp_err_t err = esp_event_loop_create_default();
    if (err == ESP_ERR_INVALID_STATE) return -EEXIST;
    return errno_of(err);
}

static void shared_loop_delete(void)
{
    esp_event_loop_delete_default();
}

static const wifi_shared_ops_t s_shared_ops = {
    .nvs_init      = shared_nvs_init,
    .nvs_deinit    = shared_nvs_deinit,
    .loop_create   = shared_loop_create,
    .loop_delete   = shared_loop_delete,
    .handler_register   = shared_handler_register,
    .handler_unregister = shared_handler_unregister,
};

int hal_wifi_init(const hal_wifi_config_t *cfg)
{
    if (!cfg) return -EINVAL;

    const bool started_here = !wifi_shared_is_up();
    int rc = wifi_shared_up(&s_shared_ops);
    if (rc != 0) return rc;
    wifi_shared_handler_attach(&s_shared_ops, s_event_cb != NULL);

    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&ic);
    if (err != ESP_OK) {
        if (started_here) wifi_shared_down(&s_shared_ops);
        return errno_of(err);
    }

    /* Before any esp_wifi_set_config: the default is flash, which would write
     * the station and soft-AP passwords to NVS. */
    err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err == ESP_OK) err = esp_wifi_set_mode(mode_of(cfg->mode));
    if (err != ESP_OK) {
        esp_wifi_deinit();
        if (started_here) wifi_shared_down(&s_shared_ops);
    }
    return errno_of(err);
}

static int cmp_rssi_desc(const void *a, const void *b)
{
    const wifi_ap_record_t *ra = a, *rb = b;
    return (int)rb->rssi - (int)ra->rssi;
}

static int scan_run(const wifi_scan_config_t *cfg, hal_wifi_ap_info_t *out,
                    size_t max, int *count)
{
    if (!out || !count) return -EINVAL;
    *count = 0;

    esp_err_t err = esp_wifi_start();
    if (err != ESP_OK) return errno_of(err);

    err = esp_wifi_scan_start(cfg, true);
    if (err != ESP_OK) return errno_of(err);

    uint16_t n = 0;
    esp_wifi_scan_get_ap_num(&n);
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
    err = esp_wifi_scan_get_ap_records(&n, recs);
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
    /* Zeroed scan_time keeps ESP-IDF's per-channel defaults, which stay well
     * under the 1500 ms off-channel dwell that can drop an associated link. */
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
    esp_err_t err = esp_wifi_stop();
    if (err != ESP_OK && err != ESP_ERR_WIFI_NOT_INIT) return errno_of(err);

    err = esp_wifi_deinit();
    if (err != ESP_OK && err != ESP_ERR_WIFI_NOT_INIT) return errno_of(err);

    wifi_shared_down(&s_shared_ops);
    return 0;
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
    wipe(&wc, sizeof(wc));
    if (err != ESP_OK) return errno_of(err);

    err = esp_wifi_start();
    if (err != ESP_OK) return errno_of(err);

    err = esp_wifi_connect();
    return errno_of(err);
}

int hal_wifi_connect_again(void)
{
    return errno_of(esp_wifi_connect());
}

int hal_wifi_disconnect(void)
{
    esp_err_t err = esp_wifi_disconnect();
    if (err != ESP_OK && err != ESP_ERR_WIFI_NOT_STARTED) return errno_of(err);
    return 0;
}

#define AP_SSID_MAX 32
#define AP_PSK_MIN  8
#define AP_PSK_MAX  63
/* A station the DHCP server cannot lease to is no use, so the radio admits no more
 * than the server serves: one Kconfig value sizes both. */
#define AP_MAX_CONNECTIONS CONFIG_LWIP_DHCPS_MAX_STATION_NUM

unsigned hal_wifi_ap_caps(void)
{
    unsigned caps = HAL_WIFI_AP_CAP_AP;
#ifdef CONFIG_ESP_WIFI_SOFTAP_SAE_SUPPORT
    caps |= HAL_WIFI_AP_CAP_SAE;
#endif
#ifdef SOC_WIFI_GCMP_SUPPORT
    caps |= HAL_WIFI_AP_CAP_GCMP;
#endif
    return caps;
}

static wifi_auth_mode_t ap_authmode_of(hal_wifi_auth_t auth)
{
    switch (auth) {
    case HAL_WIFI_AUTH_WPA_PSK:       return WIFI_AUTH_WPA_PSK;
    case HAL_WIFI_AUTH_WPA_WPA2_PSK:  return WIFI_AUTH_WPA_WPA2_PSK;
    case HAL_WIFI_AUTH_WPA3_PSK:      return WIFI_AUTH_WPA3_PSK;
    case HAL_WIFI_AUTH_WPA2_WPA3_PSK: return WIFI_AUTH_WPA2_WPA3_PSK;
    case HAL_WIFI_AUTH_OPEN:          return WIFI_AUTH_OPEN;
    default:                          return WIFI_AUTH_WPA2_PSK;
    }
}

static wifi_cipher_type_t ap_cipher_of(hal_wifi_ap_cipher_t c)
{
    switch (c) {
    case HAL_WIFI_AP_CIPHER_TKIP:      return WIFI_CIPHER_TYPE_TKIP;
    case HAL_WIFI_AP_CIPHER_CCMP:      return WIFI_CIPHER_TYPE_CCMP;
    case HAL_WIFI_AP_CIPHER_TKIP_CCMP: return WIFI_CIPHER_TYPE_TKIP_CCMP;
    case HAL_WIFI_AP_CIPHER_GCMP:      return WIFI_CIPHER_TYPE_GCMP;
    case HAL_WIFI_AP_CIPHER_GCMP256:   return WIFI_CIPHER_TYPE_GCMP256;
    default:                           return WIFI_CIPHER_TYPE_NONE;
    }
}

int hal_wifi_start_ap(const char *ssid, const char *psk, uint8_t channel, const hal_wifi_ap_sec_t *sec)
{
    if (!ssid) return -EINVAL;
    size_t ssid_len = strlen(ssid);
    if (ssid_len < 1 || ssid_len > AP_SSID_MAX) return -EINVAL;
    bool secured = psk && psk[0] != '\0';
    if (secured) {
        size_t n = strlen(psk);
        if (n < AP_PSK_MIN || n > AP_PSK_MAX) return -EINVAL;
    }

    wifi_config_t wc;
    memset(&wc, 0, sizeof(wc));
    memcpy(wc.ap.ssid, ssid, ssid_len);
    wc.ap.ssid_len = (uint8_t)ssid_len;
    wc.ap.channel  = channel;
    wc.ap.max_connection = AP_MAX_CONNECTIONS;
    if (secured) {
        memcpy(wc.ap.password, psk, strlen(psk));
        wc.ap.authmode = sec ? ap_authmode_of(sec->auth) : WIFI_AUTH_WPA2_PSK;
        if (sec) {
            wc.ap.pairwise_cipher = ap_cipher_of(sec->cipher);
            wc.ap.pmf_cfg.capable = sec->pmf != HAL_WIFI_AP_PMF_DEFAULT || sec->auth == HAL_WIFI_AUTH_WPA3_PSK;
            wc.ap.pmf_cfg.required = sec->pmf == HAL_WIFI_AP_PMF_REQUIRED;
        }
    } else {
        wc.ap.authmode = WIFI_AUTH_OPEN;
    }

    esp_err_t err = esp_wifi_set_config(WIFI_IF_AP, &wc);
    wipe(&wc, sizeof(wc));
    if (err != ESP_OK) return errno_of(err);

    err = esp_wifi_start();
    return errno_of(err);
}

int hal_wifi_set_mode(hal_wifi_mode_t mode)
{
    if (mode != HAL_WIFI_MODE_STA && mode != HAL_WIFI_MODE_APSTA) return -EINVAL;
    return errno_of(esp_wifi_set_mode(mode_of(mode)));
}

static hal_wifi_rx_cb_t s_ap_rx_cb;
static void            *s_ap_rx_ctx;

static esp_err_t ap_rx_shim(void *buffer, uint16_t len, void *eb)
{
    hal_wifi_rx_cb_t cb = s_ap_rx_cb;
    if (cb) cb((const uint8_t *)buffer, len, s_ap_rx_ctx);
    if (eb) esp_wifi_internal_free_rx_buffer(eb);
    return ESP_OK;
}

int hal_wifi_set_ap_rx_cb(hal_wifi_rx_cb_t cb, void *ctx)
{
    s_ap_rx_cb  = cb;
    s_ap_rx_ctx = ctx;
    esp_err_t err = esp_wifi_internal_reg_rxcb(WIFI_IF_AP, cb ? ap_rx_shim : NULL);
    return errno_of(err);
}

int hal_wifi_ap_tx_packet(const uint8_t *data, size_t len)
{
    if (!data || len == 0) return -EINVAL;

    int err = esp_wifi_internal_tx(WIFI_IF_AP, (void *)data, (uint16_t)len);
    return errno_of((esp_err_t)err);
}

int hal_wifi_stop_ap(void)
{
    hal_wifi_set_ap_rx_cb(NULL, NULL);
    esp_err_t err = esp_wifi_deauth_sta(0);
    if (err != ESP_OK && err != ESP_ERR_WIFI_NOT_INIT && err != ESP_ERR_WIFI_NOT_STARTED &&
        err != ESP_ERR_WIFI_MODE)
        return errno_of(err);
    return 0;
}

int hal_wifi_get_ap_mac(uint8_t mac[6])
{
    if (!mac) return -EINVAL;
    return errno_of(esp_wifi_get_mac(WIFI_IF_AP, mac));
}

int hal_wifi_get_ap_channel(uint8_t *out)
{
    if (!out) return -EINVAL;

    uint8_t primary = 0;
    wifi_second_chan_t second;
    esp_err_t err = esp_wifi_get_channel(&primary, &second);
    if (err != ESP_OK) return errno_of(err);
    *out = primary;
    return 0;
}

int hal_wifi_ap_stations(uint8_t (*macs)[6], int max)
{
    if (!macs || max <= 0) return -EINVAL;

    wifi_sta_list_t list;
    esp_err_t err = esp_wifi_ap_get_sta_list(&list);
    if (err != ESP_OK) return errno_of(err);

    int n = list.num < max ? list.num : max;
    for (int i = 0; i < n; i++) memcpy(macs[i], list.sta[i].mac, 6);
    return n;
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

static void on_wifi_event(void *arg, esp_event_base_t base,
                          int32_t id, void *data)
{
    (void)arg;
    hal_wifi_event_cb_t cb = s_event_cb;
    if (!cb) return;

    if (base != WIFI_EVENT) return;

    int ev;
    switch (id) {
    case WIFI_EVENT_STA_CONNECTED:      ev = HAL_WIFI_EVENT_STA_CONNECTED; break;
    case WIFI_EVENT_STA_DISCONNECTED: {
        const wifi_event_sta_disconnected_t *d = data;
        if (d) klog_i(TAG, "station link down, reason %u", (unsigned)d->reason);
        ev = d && d->reason == WIFI_REASON_ASSOC_LEAVE ? HAL_WIFI_EVENT_STA_LEFT
           : d && d->reason == WIFI_REASON_NO_AP_FOUND ? HAL_WIFI_EVENT_STA_NOT_FOUND
                                                       : HAL_WIFI_EVENT_STA_DISCONNECTED;
        break;
    }
    case WIFI_EVENT_AP_STACONNECTED:    ev = HAL_WIFI_EVENT_AP_STACONNECTED; break;
    case WIFI_EVENT_AP_STADISCONNECTED: ev = HAL_WIFI_EVENT_AP_STADISCONNECTED; break;
    default: return;
    }
    cb(ev, s_event_ctx);
}

void hal_wifi_set_event_cb(hal_wifi_event_cb_t cb, void *ctx)
{
    s_event_cb  = cb;
    s_event_ctx = ctx;
    wifi_shared_handler_attach(&s_shared_ops, cb != NULL);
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
