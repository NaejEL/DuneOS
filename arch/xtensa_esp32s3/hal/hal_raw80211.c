/*
 * Raw 802.11 transmit HAL backend — ESP-IDF esp_wifi (drv_raw80211.c's seam).
 * ESP-IDF types and the blob-internal override stay in this translation unit.
 */
#include "duneos/hal_wifi.h"

#include "esp_wifi.h"

#include <errno.h>
#include <stdint.h>

/*
 * The WiFi driver rejects raw frames via this sanity check. Overriding the
 * blob's weak symbol lets esp_wifi_80211_tx() always proceed; -Wl,-zmuldefs in
 * the kernel CMakeLists.txt allows the redefinition.
 */
int ieee80211_raw_frame_sanity_check(int32_t arg, int32_t arg2, int32_t arg3)
{
    (void)arg; (void)arg2; (void)arg3;
    return 0;
}

int hal_wifi_raw_ready(void)
{
    wifi_mode_t mode;
    return esp_wifi_get_mode(&mode) == ESP_OK ? 0 : -ENODEV;
}

int hal_wifi_raw_tx(int iface, const void *frame, size_t len)
{
    if (!frame || len == 0) return -EINVAL;

    wifi_interface_t wif = iface == HAL_WIFI_IF_AP ? WIFI_IF_AP : WIFI_IF_STA;
    esp_err_t err = esp_wifi_80211_tx(wif, frame, (int)len, false);
    if (err == ESP_OK)                   return 0;
    if (err == ESP_ERR_WIFI_NOT_STARTED) return -ENODEV;
    if (err == ESP_ERR_WIFI_IF)          return -ENXIO;
    return -EIO;
}
