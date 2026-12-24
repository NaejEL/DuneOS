#pragma once

/*
 * One network daemon at a time on a board without PSRAM.
 *
 * The CardPuter cannot hold wpa_supplicant and hostapd together in its exec pool, and
 * they share one radio. Linux enforces nothing here (ifup, hostapd and
 * wpa_supplicant run side by side); NetworkManager does, in the program the person
 * uses. So the rule lives in the apps that start a daemon: Settings for the access
 * point, the wifi app and wifiscan for the station. The shell stays free.
 *
 * netx_*() is pure: every effect goes through netx_ops_t, so tests/host fakes the
 * slot list, the stop, the launch and /board.info. netx_sys_ops() binds it to
 * libdune (net_exclusive_sys.c).
 */

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    NETX_STATION,        /* wpa_supplicant */
    NETX_ACCESS_POINT,   /* hostapd */
} netx_role_t;

/* How long the other daemon has to leave before nothing is started. */
#define NETX_STOP_WAIT_MS  3000u
#define NETX_POLL_MS       100u

typedef struct {
    bool (*running)(const char *name, void *ctx);
    int  (*stop)(const char *name, void *ctx);
    int  (*launch)(const char *name, void *ctx);
    bool (*has_psram)(void *ctx);
    void (*say)(const char *msg, void *ctx);
    void (*wait_ms)(unsigned ms, void *ctx);
    void *ctx;
} netx_ops_t;

const char *netx_daemon_name(netx_role_t role);

/* Whether a /board.info text reports PSRAM (`psram: <MB>` above 0). */
bool netx_info_has_psram(const char *info);

/* Whether netx_make_room(role) would stop the other daemon: no PSRAM and it runs. */
bool netx_would_stop(const netx_ops_t *ops, netx_role_t role);

/*
 * Makes room for `role`: when the board has no PSRAM and the other role's daemon
 * runs, says what will stop, stops it and waits until its slot is gone.
 * 0 when `role` may start, -ETIMEDOUT when the other daemon was still there after
 * NETX_STOP_WAIT_MS (it says so and nothing is started), or the stop's own error.
 */
int netx_make_room(const netx_ops_t *ops, netx_role_t role);

/* netx_make_room, then the launch of `role`'s daemon. Not started when room is not made. */
int netx_start(const netx_ops_t *ops, netx_role_t role);

/* Access point off: without PSRAM hostapd is stopped, not left resident; with PSRAM it
 * stays. 0, or the stop's error. */
int netx_release_access_point(const netx_ops_t *ops);

typedef void (*netx_say_fn)(const char *msg, void *ctx);
/* The ops that run on a board: duneos_supervisor_list_slots, stop_by_name,
 * launch by path (/bin then /sd/bin), /board.info and usleep. */
void netx_sys_ops(netx_ops_t *ops, netx_say_fn say, void *ctx);
