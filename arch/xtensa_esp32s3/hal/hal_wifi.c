/*
 * WiFi control-plane HAL backend — ESP-IDF esp_wifi + esp_event (ADR 013).
 * ESP-IDF types stay entirely inside this translation unit; the public header
 * duneos/hal_wifi.h carries none of them.
 *
 * Phase 27 N1: introduced dead-but-compiled — no caller yet. N2 rewires
 * drv_wifi.c onto this seam. The esp_wifi calls here mirror the ones
 * drv_wifi.c already makes; this file does not change its behaviour.
 */
#include "duneos/hal_wifi.h"
#include "duneos/klog.h"

#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_private/wifi.h"
#include "nvs_flash.h"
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
    case WIFI_AUTH_ENTERPRISE:      return HAL_WIFI_AUTH_ENTERPRISE;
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

int hal_wifi_init(const hal_wifi_config_t *cfg)
{
    if (!cfg) return -EINVAL;

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        err = nvs_flash_init();
    }
    if (err != ESP_OK) return errno_of(err);

    /* lwIP's TCP/IP thread is brought up by the link-layer driver (drv_wifi.c
     * via tcpip_init); the ESP-IDF netif wrapper is off the WiFi path (ADR
     * 013, Phase 27 N3). This backend touches the control plane only. */
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return errno_of(err);

    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&ic);
    if (err != ESP_OK) return errno_of(err);

    err = esp_wifi_set_mode(mode_of(cfg->mode));
    return errno_of(err);
}

static int cmp_rssi_desc(const void *a, const void *b)
{
    const wifi_ap_record_t *ra = a, *rb = b;
    return (int)rb->rssi - (int)ra->rssi;
}

int hal_wifi_scan(hal_wifi_ap_info_t *out, size_t max, int *count)
{
    if (!out || !count) return -EINVAL;
    *count = 0;

    esp_err_t err = esp_wifi_start();
    if (err != ESP_OK) return errno_of(err);

    err = esp_wifi_scan_start(NULL, true);
    if (err != ESP_OK) return errno_of(err);

    uint16_t n = 0;
    esp_wifi_scan_get_ap_num(&n);
    if (n == 0) {
        esp_wifi_clear_ap_list();
        return 0;
    }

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

int hal_wifi_start_ap(const char *ssid, const char *psk, uint8_t channel)
{
    if (!ssid) return -EINVAL;

    wifi_config_t wc;
    memset(&wc, 0, sizeof(wc));
    strlcpy((char *)wc.ap.ssid, ssid, sizeof(wc.ap.ssid));
    wc.ap.ssid_len = (uint8_t)strlen(ssid);
    wc.ap.channel  = channel;
    wc.ap.max_connection = 4;
    if (psk && psk[0] != '\0') {
        strlcpy((char *)wc.ap.password, psk, sizeof(wc.ap.password));
        wc.ap.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        wc.ap.authmode = WIFI_AUTH_OPEN;
    }

    esp_err_t err = esp_wifi_set_config(WIFI_IF_AP, &wc);
    if (err != ESP_OK) return errno_of(err);

    err = esp_wifi_start();
    return errno_of(err);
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
    (void)arg; (void)data;
    hal_wifi_event_cb_t cb = s_event_cb;
    if (!cb) return;

    int ev = -1;
    if (base == WIFI_EVENT) {
        switch (id) {
        case WIFI_EVENT_STA_CONNECTED:    ev = HAL_WIFI_EVENT_STA_CONNECTED; break;
        case WIFI_EVENT_STA_DISCONNECTED: ev = HAL_WIFI_EVENT_STA_DISCONNECTED; break;
        case WIFI_EVENT_AP_STACONNECTED:  ev = HAL_WIFI_EVENT_AP_STACONNECTED; break;
        case WIFI_EVENT_AP_STADISCONNECTED: ev = HAL_WIFI_EVENT_AP_STADISCONNECTED; break;
        default: return;
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ev = HAL_WIFI_EVENT_STA_GOT_IP;
    } else {
        return;
    }
    cb(ev, s_event_ctx);
}

void hal_wifi_set_event_cb(hal_wifi_event_cb_t cb, void *ctx)
{
    static bool registered;

    s_event_cb  = cb;
    s_event_ctx = ctx;

    if (cb && !registered) {
        esp_err_t a = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                 on_wifi_event, NULL);
        esp_err_t b = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                 on_wifi_event, NULL);
        if (a != ESP_OK || b != ESP_OK) {
            klog_w(TAG, "event handler register failed");
            return;
        }
        registered = true;
    }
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
