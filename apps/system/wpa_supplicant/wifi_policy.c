#include "wifi_policy.h"

#include <errno.h>
#include <string.h>

#include "duneos/net.h"
#include "duneos/wifi.h"

void wp_init(wp_state_t *st)
{
    memset(st, 0, sizeof(*st));
    st->backoff_s = 5;
}

static void forget_temp(wp_state_t *st)
{
    st->temp_active  = false;
    st->temp_ssid[0] = '\0';
}

void wp_user_disconnect(wp_state_t *st)
{
    st->connected         = false;
    st->user_disconnected = true;
    forget_temp(st);
}

wp_retry_t wp_connect_failed(wp_state_t *st, int err, bool temp)
{
    if (err == ENETDOWN) {
        wp_user_disconnect(st);
        return WP_NO_RETRY;
    }
    if (temp) {
        forget_temp(st);
        return WP_NO_RETRY;
    }
    return WP_RETRY_BACKOFF;
}

void wp_link_lost(wp_state_t *st)
{
    st->connected     = false;
    st->backoff_s     = 5;
    st->retry_wakeups = 0;
    forget_temp(st);
}

void wp_connected(wp_state_t *st, const char *temp_ssid)
{
    st->connected         = true;
    st->user_disconnected = false;
    st->backoff_s         = 5;
    forget_temp(st);
    if (temp_ssid) {
        st->temp_active = true;
        strncpy(st->temp_ssid, temp_ssid, WP_SSID_MAX);
        st->temp_ssid[WP_SSID_MAX] = '\0';
    }
}

bool wp_auto_connect_allowed(const wp_state_t *st, int nknown)
{
    return !st->connected && !st->user_disconnected && nknown > 0 &&
           st->retry_wakeups == 0;
}

int wp_temp_join_check(const uint8_t *scan_blob, size_t len, const char *ssid)
{
    size_t n = ssid ? strnlen(ssid, WP_SSID_MAX + 1) : 0;
    if (n == 0 || n > WP_SSID_MAX) return -EINVAL;
    if (!scan_blob || len < 2) return 0;

    size_t have  = (len - 2) / sizeof(duneos_wifi_ap_t);
    size_t count = scan_blob[1] < have ? scan_blob[1] : have;
    for (size_t i = 0; i < count; i++) {
        duneos_wifi_ap_t ap;
        memcpy(&ap, scan_blob + 2 + i * sizeof(ap), sizeof(ap));
        ap.ssid[sizeof(ap.ssid) - 1] = '\0';
        if (strcmp(ap.ssid, ssid) == 0 && ap.authmode != 0) return -EACCES;
    }
    return 0;
}

void wp_iface_down(wp_state_t *st)
{
    wp_user_disconnect(st);
}

wp_pub_t wp_on_link_lost(wp_state_t *st, bool iface_up, int nknown)
{
    wp_link_lost(st);
    if (!iface_up) wp_iface_down(st);
    return (!iface_up || nknown == 0) ? WP_PUB_DOWN : WP_PUB_CONNECTING;
}

wp_pub_t wp_status_idle(wp_state_t *st, bool iface_up, int nknown)
{
    if (!iface_up) wp_iface_down(st);
    return (st->user_disconnected || nknown == 0) ? WP_PUB_DOWN : WP_PUB_CONNECTING;
}

bool wp_iface_up_from_flags(int flags)
{
    return (flags & DUNEOS_IFF_ADMIN_DOWN) == 0;
}

wp_action_t wp_timeout_step(wp_state_t *st, int nknown, bool (*iface_up)(void *ctx), void *ctx)
{
    if (st->user_disconnected || nknown == 0) return WP_ACT_NONE;
    if (st->retry_wakeups > 0) {
        st->retry_wakeups--;
        return WP_ACT_NONE;
    }
    if (!wp_auto_connect_allowed(st, nknown)) return WP_ACT_NONE;
    if (iface_up && !iface_up(ctx)) {
        wp_iface_down(st);
        return WP_ACT_PUBLISH_DOWN;
    }
    return WP_ACT_AUTO_CONNECT;
}

void wp_loop_step(uint32_t *round_at, const wp_loop_ops_t *ops)
{
    int32_t left = (int32_t)(*round_at - ops->now_ms());
    if (left > 0 && ops->serve((uint32_t)left)) return;
    ops->round();
    *round_at = ops->now_ms() + WP_ROUND_MS;
}
