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
    /* The link ended with "station leaving", the reason our own disconnect gives. The event
     * comes late, from the event task: often after the next attempt has begun. */
    HAL_WIFI_EVENT_STA_LEFT,
    /* The attempt ended without having heard the network. */
    HAL_WIFI_EVENT_STA_NOT_FOUND,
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

/* One more attempt on the network of the last hal_wifi_connect_sta(). Allowed from the event callback. */
int hal_wifi_connect_again(void);

/* Disconnect the station interface and stop the radio's STA activity. */
int hal_wifi_disconnect(void);

/* Pairwise cipher set of a soft-AP; DEFAULT is whatever the radio does unasked. */
typedef enum {
    HAL_WIFI_AP_CIPHER_DEFAULT = 0,
    HAL_WIFI_AP_CIPHER_TKIP,
    HAL_WIFI_AP_CIPHER_CCMP,
    HAL_WIFI_AP_CIPHER_TKIP_CCMP,
    HAL_WIFI_AP_CIPHER_GCMP,
    HAL_WIFI_AP_CIPHER_GCMP256,
} hal_wifi_ap_cipher_t;

/* Protected management frames of a soft-AP. */
typedef enum {
    HAL_WIFI_AP_PMF_DEFAULT = 0,
    HAL_WIFI_AP_PMF_CAPABLE,
    HAL_WIFI_AP_PMF_REQUIRED,
} hal_wifi_ap_pmf_t;

/* What a soft-AP asks of the radio. auth is HAL_WIFI_AUTH_OPEN, _WPA_PSK, _WPA2_PSK,
 * _WPA_WPA2_PSK, _WPA3_PSK or _WPA2_WPA3_PSK. */
typedef struct {
    hal_wifi_auth_t      auth;
    hal_wifi_ap_cipher_t cipher;
    hal_wifi_ap_pmf_t    pmf;
} hal_wifi_ap_sec_t;

/* What a backend's soft-AP can do (hal_wifi_ap_caps()). A backend with no AP reports 0. */
#define HAL_WIFI_AP_CAP_AP    0x1u   /* it can host an AP at all */
#define HAL_WIFI_AP_CAP_SAE   0x2u   /* WPA3-SAE */
#define HAL_WIFI_AP_CAP_GCMP  0x4u   /* GCMP and GCMP-256 */

unsigned hal_wifi_ap_caps(void);

/*
 * Start a soft-AP advertising ssid with psk (NULL or "" for an open AP) on the
 * given channel, secured as sec asks (NULL: WPA2-PSK with the radio's default
 * ciphers when psk is set, open otherwise). The radio must already be in
 * HAL_WIFI_MODE_APSTA (hal_wifi_set_mode()); this call does not change the mode.
 * The backend keeps no copy of psk and never stores it. A backend whose radio
 * cannot host an AP returns -ENOTSUP before it touches the radio.
 */
int hal_wifi_start_ap(const char *ssid, const char *psk, uint8_t channel, const hal_wifi_ap_sec_t *sec);

/*
 * Change the operating mode at run time. Only HAL_WIFI_MODE_STA and
 * HAL_WIFI_MODE_APSTA are accepted (-EINVAL otherwise); going back to STA stops
 * the soft-AP. -ENOTSUP on a backend with no AP.
 */
int hal_wifi_set_mode(hal_wifi_mode_t mode);

/*
 * Stop what hal_wifi_start_ap() started: drop every station and the AP's RX
 * path. The mode is changed back by hal_wifi_set_mode(). Not an error when no AP
 * is up. -ENOTSUP on a backend with no AP.
 */
int hal_wifi_stop_ap(void);

/* Read the soft-AP interface's MAC address into mac. */
int hal_wifi_get_ap_mac(uint8_t mac[6]);

/* Read the channel the soft-AP is actually on (a STA association moves it). */
int hal_wifi_get_ap_channel(uint8_t *out);

/*
 * Write the MAC of each associated station into macs, at most max of them, and
 * return how many were written (>= 0) or -errno.
 */
int hal_wifi_ap_stations(uint8_t (*macs)[6], int max);

/*
 * AP data path, the twin of hal_wifi_set_rx_cb()/hal_wifi_tx_packet() for the
 * soft-AP interface. -ENOTSUP on a backend with no AP.
 */
int hal_wifi_set_ap_rx_cb(hal_wifi_rx_cb_t cb, void *ctx);
int hal_wifi_ap_tx_packet(const uint8_t *data, size_t len);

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

/*
 * Stop the radio and release the driver's own memory: the inverse of
 * hal_wifi_init(), including the shared services (NVS, default event loop) it
 * started itself; a loop somebody else created is left in place. Not an error
 * when the driver is not initialised. A later hal_wifi_init() brings it back.
 * -EOPNOTSUPP on a backend that cannot give the driver back, which then stays
 * initialised.
 */
int hal_wifi_deinit(void);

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
