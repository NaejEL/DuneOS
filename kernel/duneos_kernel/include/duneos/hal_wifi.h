#pragma once

/*
 * DuneOS Hardware Interface — WiFi (medium-specific control plane)
 *
 * Pure-C API: no esp_wifi / esp_netif / cyw43 types ever appear here. The
 * control plane (scan, associate, RSSI) is too medium-specific to share one
 * HAL with Ethernet, so WiFi gets its own header (ADR 013). The data path is
 * hal_wifi_tx_packet() plus an RX callback the link-layer driver registers;
 * the driver bridges both to lwIP's struct netif.
 *
 * Implementations:
 *   arch/xtensa_esp32s3/hal/hal_wifi.c — wraps esp_wifi + esp_event (ESP32)
 *   arch/xtensa_esp32s3/hal/hal_raw80211.c — the raw-frame calls (ESP32)
 *   arch/arm_cortex_m/hal/rp2040/hal_wifi.c — wraps cyw43_driver (Phase 29)
 *
 * IP configuration is not part of this seam: DHCP and the address belong to
 * the lwIP interface the link-layer driver owns, so there is no "got IP" event.
 *
 * Returns: 0 on success, -errno on failure (ADR 001). No call aborts and none
 * returns an SDK error code; the arch backend translates esp_err_t to -errno.
 */

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Operating mode brought up by hal_wifi_init(). */
typedef enum {
    HAL_WIFI_MODE_STA   = 0,   /* station only                        */
    HAL_WIFI_MODE_AP    = 1,   /* soft-AP only                        */
    HAL_WIFI_MODE_APSTA = 2,   /* station + soft-AP simultaneously    */
} hal_wifi_mode_t;

/* Medium-neutral authentication mode reported for a scanned AP. */
typedef enum {
    HAL_WIFI_AUTH_OPEN = 0,
    HAL_WIFI_AUTH_WEP,
    HAL_WIFI_AUTH_WPA_PSK,
    HAL_WIFI_AUTH_WPA2_PSK,
    HAL_WIFI_AUTH_WPA_WPA2_PSK,
    HAL_WIFI_AUTH_WPA3_PSK,
    HAL_WIFI_AUTH_WPA2_WPA3_PSK,
    HAL_WIFI_AUTH_ENTERPRISE,
    HAL_WIFI_AUTH_OWE,
    HAL_WIFI_AUTH_OTHER,
} hal_wifi_auth_t;

/*
 * Bring-up configuration. Credentials are not held here — they are passed to
 * hal_wifi_connect_sta() / hal_wifi_start_ap() per association, matching the
 * ADR 013 control-plane sketch.
 */
typedef struct {
    hal_wifi_mode_t mode;   /* mode to initialise the radio in */
} hal_wifi_config_t;

/* One access point as returned by hal_wifi_scan(). */
typedef struct {
    char            ssid[33];   /* NUL-terminated; "" for a hidden SSID */
    uint8_t         bssid[6];   /* AP MAC address                        */
    int8_t          rssi;       /* signal strength, dBm                  */
    uint8_t         channel;    /* primary channel                       */
    hal_wifi_auth_t auth;       /* authentication mode                   */
} hal_wifi_ap_info_t;

/*
 * Control-plane event callback. event is a medium-neutral code (the backend
 * maps its SDK event to one of the hal_wifi_event_t values). Invoked from the
 * backend's event task — do not call blocking DuneOS APIs from it.
 */
typedef enum {
    HAL_WIFI_EVENT_STA_CONNECTED = 0,
    HAL_WIFI_EVENT_STA_DISCONNECTED,
    HAL_WIFI_EVENT_AP_STACONNECTED,
    HAL_WIFI_EVENT_AP_STADISCONNECTED,
} hal_wifi_event_t;

typedef void (*hal_wifi_event_cb_t)(int event, void *ctx);

/*
 * Data-path RX callback the link-layer driver registers. Called by the backend
 * for each received 802.11 data frame payload; the driver copies it into a
 * pbuf and hands it to lwIP. The data pointer is owned by the backend and valid
 * only for the duration of the call.
 */
typedef void (*hal_wifi_rx_cb_t)(const uint8_t *data, size_t len, void *ctx);

/*
 * Initialise the WiFi radio in cfg->mode (SDK bring-up: NVS, event loop, driver
 * init, mode select). Reads no pins — WiFi is on-SoC. Must be called before any
 * other hal_wifi_* call.
 */
int hal_wifi_init(const hal_wifi_config_t *cfg);

/*
 * Perform a blocking scan and write up to max results into out, sorted by RSSI
 * descending. The number written is stored in *count. out and count must be
 * non-NULL.
 */
int hal_wifi_scan(hal_wifi_ap_info_t *out, size_t max, int *count);

/*
 * Associate as a station to ssid using psk (NULL or "" for an open network).
 * Returns once the association request is accepted; link-up arrives via the
 * event callback.
 */
int hal_wifi_connect_sta(const char *ssid, const char *psk);

/* Disconnect the station interface and stop the radio's STA activity. */
int hal_wifi_disconnect(void);

/*
 * Start a soft-AP advertising ssid with psk (NULL or "" for an open AP) on the
 * given channel.
 */
int hal_wifi_start_ap(const char *ssid, const char *psk, uint8_t channel);

/* Read the current STA link RSSI in dBm into *out. out must be non-NULL. */
int hal_wifi_get_rssi(int8_t *out);

/*
 * Register the control-plane event callback (one callback; pass NULL to clear).
 * ctx is passed back unmodified.
 */
void hal_wifi_set_event_cb(hal_wifi_event_cb_t cb, void *ctx);

/*
 * Register the data-path RX callback (one callback; pass NULL to clear). ctx is
 * passed back unmodified.
 */
int hal_wifi_set_rx_cb(hal_wifi_rx_cb_t cb, void *ctx);

/*
 * Transmit a raw link-layer frame of len bytes on the station interface. Called
 * by the driver's lwIP linkoutput path.
 */
int hal_wifi_tx_packet(const uint8_t *data, size_t len);

/*
 * Passive survey scans listen on each channel without probing; active ones send
 * probe requests. Both keep the backend's own per-channel dwell: a longer one
 * can drop an associated link.
 */
int hal_wifi_survey(hal_wifi_ap_info_t *out, size_t max, int *count, bool passive);

/* Stop the radio (after hal_wifi_disconnect()). Not an error when already stopped. */
int hal_wifi_stop(void);

/* Read the station interface's MAC address into mac. */
int hal_wifi_get_mac(uint8_t mac[6]);

/*
 * Describe the access point the station is associated with: ssid, bssid, rssi,
 * channel and auth are filled. -ENOTCONN when not associated.
 */
int hal_wifi_get_ap_info(hal_wifi_ap_info_t *out);

/* Interface selectors for hal_wifi_raw_tx(). */
#define HAL_WIFI_IF_STA 0
#define HAL_WIFI_IF_AP  1

/* 0 when the radio is initialised and raw frames can be sent, -ENODEV when not. */
int hal_wifi_raw_ready(void);

/*
 * Transmit a caller-built 802.11 frame of len bytes on iface. -ENODEV when the
 * radio is not started, -ENXIO for an interface the current mode does not
 * have, -EIO for any other failure.
 */
int hal_wifi_raw_tx(int iface, const void *frame, size_t len);

#ifdef __cplusplus
}
#endif
