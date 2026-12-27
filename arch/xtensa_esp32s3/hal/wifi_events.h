#pragma once

#include <stdint.h>

#include "duneos/hal_wifi.h"

/* The ids and the reason of esp_wifi_types_generic.h this needs, spelled here so the host tests can
 * compile it; the backends assert that they agree with the SDK's. */
#define WIFI_EV_STA_CONNECTED     4
#define WIFI_EV_STA_DISCONNECTED  5
#define WIFI_EV_AP_STACONNECTED   14
#define WIFI_EV_AP_STADISCONNECTED 15
#define WIFI_EV_REASON_LEAVE      8     /* our disconnect of a link, or an access point that stops */
#define WIFI_EV_REASON_LEAVING    36    /* our disconnect with no link */

#define WIFI_EVENTS_ASSERT_SDK()                                                              \
    _Static_assert(WIFI_EV_STA_CONNECTED == WIFI_EVENT_STA_CONNECTED &&                       \
                   WIFI_EV_STA_DISCONNECTED == WIFI_EVENT_STA_DISCONNECTED &&                 \
                   WIFI_EV_AP_STACONNECTED == WIFI_EVENT_AP_STACONNECTED &&                   \
                   WIFI_EV_AP_STADISCONNECTED == WIFI_EVENT_AP_STADISCONNECTED &&             \
                   WIFI_EV_REASON_LEAVE == WIFI_REASON_ASSOC_LEAVE &&                         \
                   WIFI_EV_REASON_LEAVING == WIFI_REASON_STA_LEAVING, "esp_wifi event ids moved")

/* The HAL_WIFI_EVENT_* of a radio event, or -1 for one the HAL does not report. */
static inline int wifi_event_translate(int32_t id, unsigned reason)
{
    switch (id) {
    case WIFI_EV_STA_CONNECTED:      return HAL_WIFI_EVENT_STA_CONNECTED;
    case WIFI_EV_STA_DISCONNECTED:
        return reason == WIFI_EV_REASON_LEAVE || reason == WIFI_EV_REASON_LEAVING ? HAL_WIFI_EVENT_STA_LEFT
                                                                                  : HAL_WIFI_EVENT_STA_DISCONNECTED;
    case WIFI_EV_AP_STACONNECTED:    return HAL_WIFI_EVENT_AP_STACONNECTED;
    case WIFI_EV_AP_STADISCONNECTED: return HAL_WIFI_EVENT_AP_STADISCONNECTED;
    default:                         return -1;
    }
}
