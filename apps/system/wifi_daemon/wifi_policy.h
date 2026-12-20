#pragma once

/*
 * wifi_daemon's decisions with no kernel call in them, so the host suite runs the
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
