#pragma once

/*
 * wpa_supplicant's decisions with no kernel call in them, so the host suite runs the
 * shipped logic (tests/host/test_wifi_policy.c): when the daemon retries, what a
 * connect that failed with ENETDOWN means, and the rules of a temporary join (a
 * session-only connect to an open network, which is neither saved nor retried).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WP_SSID_MAX 32
#define WP_MAX_BACKOFF_S 60

typedef struct {
    bool     connected;
    bool     user_disconnected;
    uint32_t backoff_s;
    uint32_t retry_wakeups;
    bool     temp_active;
    char     temp_ssid[WP_SSID_MAX + 1];
} wp_state_t;

typedef enum {
    WP_NO_RETRY = 0,
    WP_RETRY_BACKOFF,
} wp_retry_t;

void wp_init(wp_state_t *st);

/* The user dropped the link: no automatic connect until RECONNECT or a JOIN. A
 * temporary network is forgotten. */
void wp_user_disconnect(wp_state_t *st);

/* A connect or a scan failed with err (an errno). ENETDOWN means the interface is
 * administratively down: the same state as wp_user_disconnect(), never a retry. A
 * failed temporary join is not retried either. */
wp_retry_t wp_connect_failed(wp_state_t *st, int err, bool temp);

/* The link was lost: the temporary network is forgotten, the backoff restarts. */
void wp_link_lost(wp_state_t *st);

/* A connect succeeded. temp_ssid is the ssid of a temporary join, or NULL. */
void wp_connected(wp_state_t *st, const char *temp_ssid);

/* Whether the periodic auto-connect may run now. */
bool wp_auto_connect_allowed(const wp_state_t *st, int nknown);

/* A temporary join request: 0 when the daemon may connect to ssid with no key,
 * -EINVAL for an empty or too long ssid, -EACCES when the latest scan (the blob the
 * daemon published: seq, count, duneos_wifi_ap_t[count]) lists it secured. With no
 * scan record the attempt is allowed and fails on its own against a secured AP. The
 * network is never added to the saved list. */
int wp_temp_join_check(const uint8_t *scan_blob, size_t len, const char *ssid);

/* What the daemon publishes in /run/wifi when it is not connected. */
typedef enum {
    WP_PUB_DOWN = 0,
    WP_PUB_CONNECTING,
} wp_pub_t;

/* The interface is administratively down (ifconfig <if> down): the user's drop, not a
 * transient loss, so no scan and no connect run until RECONNECT or a JOIN. Bringing the
 * interface back up alone changes nothing (ADR 079: up does not reconnect by itself). */
void wp_iface_down(wp_state_t *st);

/* The link was lost with the interface up or down (iface_up from SIOCGIFFLAGS). What to
 * publish: down when the interface is down or nothing is saved, connecting otherwise. */
wp_pub_t wp_on_link_lost(wp_state_t *st, bool iface_up, int nknown);

/* What a STATUS request publishes when the station is not connected. */
wp_pub_t wp_status_idle(wp_state_t *st, bool iface_up, int nknown);

/* What SIOCGIFFLAGS says about the user's choice: only the administrative-down bit counts,
 * never a missing IFF_UP, which the kernel also shows whenever it released the radio. */
bool wp_iface_up_from_flags(int flags);

typedef enum {
    WP_ACT_NONE = 0,
    WP_ACT_AUTO_CONNECT, /* scan, then connect to the best saved network */
    WP_ACT_PUBLISH_DOWN, /* the interface is down: publish it, attempt nothing */
} wp_action_t;

/* The daemon's loop. The timed duties (a pending join, the rescan, ntpd, the look at the link)
 * run WP_ROUND_MS after the last time they ended, however many requests came in between. */
#define WP_ROUND_MS 5000u

typedef struct {
    uint32_t (*now_ms)(void);
    bool (*serve)(uint32_t wait_ms); /* waits for one request and answers it; false when none came */
    void (*round)(void);
} wp_loop_ops_t;

/* One turn; last is the time the last round ended. Inline, so that the daemon keeps no table and
 * no indirect call (on the M5Stack Core its code shares 12544 B with wpa_migrate's). */
static inline void wp_loop_step(uint32_t *last, const wp_loop_ops_t *ops)
{
    uint32_t since = ops->now_ms() - *last;
    if (since < WP_ROUND_MS && ops->serve(WP_ROUND_MS - since)) return;
    ops->round();
    *last = ops->now_ms();
}

/* One round while the station is not connected. iface_up is asked only when an
 * auto-connect would otherwise run, so the idle wakeups cost nothing. */
wp_action_t wp_timeout_step(wp_state_t *st, int nknown, bool (*iface_up)(void *ctx), void *ctx);
