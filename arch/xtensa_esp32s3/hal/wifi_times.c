/*
 * Measurement build only (the WiFi times switch in the environment of the CMake configure, see arch.cmake; no shipped
 * image has it). How long an association takes and what the supplicant computes for it, in the kernel log, one line for each
 * step that begins with "wifi-times:". Neither the network's name, nor an address, nor a key is ever printed.
 * Each function is a link-time wrapper (--wrap); esp_rom_printf because the WiFi task may not take the log's lock.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_event.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_wifi.h"

#define SAY(...) esp_rom_printf("wifi-times: " __VA_ARGS__)

struct sae_data;
struct sae_pt;
struct sae_pk;
struct wpa_authenticator;
struct wpa_state_machine;

static int64_t s_connect_at, s_station_at;  /* 0: no association in progress */
static bool s_sae;                          /* the peer proved the passphrase through SAE since then */

static unsigned since(int64_t at) { return (unsigned)(esp_timer_get_time() - at); }

/* The first sign of a station that joins our access point. */
static void station_seen(void)
{
    if (!s_connect_at && !s_station_at) s_station_at = esp_timer_get_time();
}

esp_err_t __real_esp_wifi_connect(void);
esp_err_t __wrap_esp_wifi_connect(void)
{
    s_connect_at = esp_timer_get_time();
    s_sae = false;
    SAY("connect\n");
    return __real_esp_wifi_connect();
}

esp_err_t __real_esp_event_post(esp_event_base_t base, int32_t id, const void *data, size_t size, uint32_t ticks);
esp_err_t __wrap_esp_event_post(esp_event_base_t base, int32_t id, const void *data, size_t size, uint32_t ticks)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED && s_connect_at) {
        const wifi_event_sta_connected_t *c = data;
        SAY("connected in %u us, auth %d (3 WPA2, 6 WPA3, 7 both offered), %s\n", since(s_connect_at), (int)c->authmode,
            s_sae ? "WPA3: SAE was run" : "no SAE run");
        s_connect_at = 0;
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        SAY("link down, reason %u, %u us after the connect\n", (unsigned)((const wifi_event_sta_disconnected_t *)data)->reason,
            s_connect_at ? since(s_connect_at) : 0u);
        s_connect_at = 0;
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) {
        SAY("station joined in %u us, %s\n", s_station_at ? since(s_station_at) : 0u, s_sae ? "WPA3: SAE was run" : "no SAE run");
        s_station_at = 0;
        s_sae = false;
    }
    return __real_esp_event_post(base, id, data, size, ticks);
}

int __real_pbkdf2_sha1(const char *pass, const uint8_t *ssid, size_t ssid_len, int rounds, uint8_t *out, size_t len);
int __wrap_pbkdf2_sha1(const char *pass, const uint8_t *ssid, size_t ssid_len, int rounds, uint8_t *out, size_t len)
{
    int64_t at = esp_timer_get_time();
    int ret = __real_pbkdf2_sha1(pass, ssid, ssid_len, rounds, out, len);
    SAY("passphrase to key: %u us\n", since(at));
    return ret;
}

struct sae_pt *__real_sae_derive_pt(int *groups, const uint8_t *ssid, size_t ssid_len, const uint8_t *pass, size_t len,
                                    const char *id);
struct sae_pt *__wrap_sae_derive_pt(int *groups, const uint8_t *ssid, size_t ssid_len, const uint8_t *pass, size_t len,
                                    const char *id)
{
    int64_t at = esp_timer_get_time();
    struct sae_pt *pt = __real_sae_derive_pt(groups, ssid, ssid_len, pass, len, id);
    SAY("SAE passphrase to element: %u us\n", since(at));
    return pt;
}

int __real_sae_prepare_commit(const uint8_t *a1, const uint8_t *a2, const uint8_t *pass, size_t len, struct sae_data *sae);
int __wrap_sae_prepare_commit(const uint8_t *a1, const uint8_t *a2, const uint8_t *pass, size_t len, struct sae_data *sae)
{
    station_seen();
    int64_t at = esp_timer_get_time();
    int ret = __real_sae_prepare_commit(a1, a2, pass, len, sae);
    SAY("SAE commit, hunting and pecking: %u us\n", since(at));
    return ret;
}

int __real_sae_prepare_commit_pt(struct sae_data *sae, const struct sae_pt *pt, const uint8_t *a1, const uint8_t *a2,
                                 int *rejected, const struct sae_pk *pk);
int __wrap_sae_prepare_commit_pt(struct sae_data *sae, const struct sae_pt *pt, const uint8_t *a1, const uint8_t *a2,
                                 int *rejected, const struct sae_pk *pk)
{
    station_seen();
    int64_t at = esp_timer_get_time();
    int ret = __real_sae_prepare_commit_pt(sae, pt, a1, a2, rejected, pk);
    SAY("SAE commit, hash to element: %u us\n", since(at));
    return ret;
}

int __real_sae_process_commit(struct sae_data *sae);
int __wrap_sae_process_commit(struct sae_data *sae)
{
    int64_t at = esp_timer_get_time();
    int ret = __real_sae_process_commit(sae);
    SAY("SAE keys: %u us\n", since(at));
    return ret;
}

int __real_sae_check_confirm(struct sae_data *sae, const uint8_t *data, size_t len);
int __wrap_sae_check_confirm(struct sae_data *sae, const uint8_t *data, size_t len)
{
    int ret = __real_sae_check_confirm(sae, data, len);
    if (ret == 0) s_sae = true;
    SAY("SAE confirm %s\n", ret == 0 ? "accepted" : "refused");
    return ret;
}

int __real_wpa_auth_sta_associated(struct wpa_authenticator *auth, struct wpa_state_machine *sm);
int __wrap_wpa_auth_sta_associated(struct wpa_authenticator *auth, struct wpa_state_machine *sm)
{
    station_seen();
    SAY("station associated, handshake begins\n");
    return __real_wpa_auth_sta_associated(auth, sm);
}
