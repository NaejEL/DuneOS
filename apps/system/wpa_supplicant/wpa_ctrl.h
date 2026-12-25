#pragma once

/*
 * wpa_supplicant's pure half: the command line, and the control verbs with the text of
 * their replies, in wpa_supplicant's own shapes (OK / FAIL / a network id / a table). The
 * daemon hands each request to wpa_ctrl_exec() with the few operations that touch the
 * radio, so the host suite runs the shipped engine over fakes (tests/host/test_wpa_ctrl.c).
 *
 * Verbs: PING STATUS SCAN SCAN_RESULTS LIST_NETWORKS ADD_NETWORK SET_NETWORK GET_NETWORK
 * SELECT_NETWORK ENABLE_NETWORK DISABLE_NETWORK REMOVE_NETWORK SAVE_CONFIG DISCONNECT
 * RECONNECT, and DUNEOS_SURVEY_PASSIVE (no wpa_ctrl request listens instead of probing; on
 * Linux that is `iw dev <if> scan passive`). GET_NETWORK <id> psk answers FAIL, as
 * wpa_supplicant does. Nothing here ever writes a key into a reply or a log.
 *
 * A network that was never saved and has no key (key_mgmt NONE) is a session-only join:
 * SELECT_NETWORK marks it temporary, SAVE_CONFIG skips it and the daemon forgets it when
 * the link goes.
 */

#include <stddef.h>

#include "duneos/wifi.h"
#include <stdint.h>

#include "duneos/wpa_conf.h"
#include "duneos/wpa_scan.h"

#define WPA_DEFAULT_IF      "wlan0"
#define WPA_DATA_DIR        "/data/wpa_supplicant"
#define WPA_DEFAULT_CONF    WPA_DATA_DIR "/wpa_supplicant.conf"
#define WPA_ETC_CONF        "/etc/wpa_supplicant/wpa_supplicant.conf"
#define WPA_EXIT_USAGE      1

#define WPA_USAGE "usage: wpa_supplicant [-i wlan0] [-c FILE]"

/* -B is refused by name: DuneOS has no fork and no way for a running program to leave its
 * parent (ADR 083), so accepting and ignoring it would lie. */
#define WPA_NO_DETACH "-B is not supported, use 'wpa_supplicant &'"

typedef struct {
    char ifname[16];
    char conf[48];     /* -c FILE, empty for the default lookup */
    int  bad;
} wpa_args_t;

/* argv[0] is "wpa_supplicant". 0, or -EINVAL with a->bad set ('B' for -B). */
int wpa_parse_args(int argc, char **argv, wpa_args_t *a);

#define WPA_STATE_DOWN       0
#define WPA_STATE_CONNECTING 1
#define WPA_STATE_UP         2

typedef struct {
    int  state;                 /* WPA_STATE_* */
    int  id;                    /* the network joined or being joined, -1 none */
    char ssid[WPA_SSID_CAP];
    char ip[16];
} wpa_status_t;

#define WPA_MAX_ROWS DUNEOS_WIFI_SURVEY_MAX

/* What the engine asks of the daemon. Each returns 0 or a negative errno. */
typedef struct {
    void *ctx;
    int  (*scan)(void *ctx);
    int  (*survey)(void *ctx, int passive, duneos_wifi_bss_t *rows, int max);   /* rows, or -errno */
    void (*status)(void *ctx, wpa_status_t *st);
    int  (*select_net)(void *ctx, int id, int temp);
    void (*disconnect)(void *ctx);
    void (*reconnect)(void *ctx);
    int  (*save)(void *ctx, const wpa_conf_t *conf);
} wpa_ctrl_ops_t;

/* Runs one request line against conf, writes the reply text (NUL-terminated, never longer
 * than cap - 1) and returns its length. */
int wpa_ctrl_exec(wpa_conf_t *conf, const wpa_ctrl_ops_t *ops, const char *line,
                  char *reply, size_t cap);

/* The file the daemon reads: the data copy, else the one wpa_migrate left in RAM when the data
 * copy could not be written, else the board's seed. */
const char *wpa_conf_source(const char *data, int (*exists)(const char *path));

/* The network a scan should join: among `ssids` (best signal first) the enabled saved network
 * with the highest priority, the first on a tie. -1 when none. */
int wpa_ctrl_pick(const wpa_conf_t *conf, const char *const *ssids, int n);

/* The session-only network the engine marked, forgotten (removed). Returns 1 when one was. */
int wpa_ctrl_forget_temp(wpa_conf_t *conf);

/* The same, but for network `keep` (-1: none), which is about to be joined. */
int wpa_ctrl_forget_temp_but(wpa_conf_t *conf, int keep);

/* How many networks may be joined at all (enabled, with a key or open). */
int wpa_ctrl_joinable(const wpa_conf_t *conf);
