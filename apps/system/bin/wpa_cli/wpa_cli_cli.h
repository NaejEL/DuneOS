#pragma once

/*
 * wpa_cli's pure half: the command line, the edits of the saved-network list and the text
 * of the answers, so the host suite runs the shipped code (tests/host/test_wpa_cli.c).
 *
 * The saved networks are known.yaml (sdk/net/known_yaml.h): a network's id is its position
 * in it. `set_network` writes through at once, so `save_config` has nothing left to do and
 * answers OK. A key is never printed: `get_network N psk` answers FAIL, as wpa_cli does for
 * a key it holds, and no listing carries one. `add_network` hands out a new id on every call
 * (the saved list plus the ids still unfilled); a network exists once its ssid is set, in id order.
 */

#include <stddef.h>

#include "duneos/known_yaml.h"

#define WPA_EXIT_OK     0
#define WPA_EXIT_FAIL   1
#define WPA_EXIT_USAGE  1

#define WPA_IFNAME "wlan0"

#define WPA_USAGE \
    "usage: wpa_cli [-i wlan0] scan | scan_results | status | list_networks | add_network |\n" \
    "       set_network ID ssid|psk|key_mgmt VALUE | get_network ID ssid|key_mgmt |\n" \
    "       select_network ID | enable_network ID | remove_network ID | save_config |\n" \
    "       disconnect | reconnect"

typedef enum {
    WPA_SCAN,
    WPA_SCAN_RESULTS,
    WPA_STATUS,
    WPA_LIST_NETWORKS,
    WPA_ADD_NETWORK,
    WPA_SET_NETWORK,
    WPA_GET_NETWORK,
    WPA_SELECT_NETWORK,
    WPA_ENABLE_NETWORK,
    WPA_REMOVE_NETWORK,
    WPA_SAVE_CONFIG,
    WPA_DISCONNECT,
    WPA_RECONNECT,
    WPA_BAD_USAGE,
    WPA_BAD_COMMAND,
    WPA_BAD_IFACE,
} wpa_kind_t;

typedef struct {
    wpa_kind_t  kind;
    int         id;
    const char *var;
    const char *value;
    const char *word;    /* the unknown command or interface */
} wpa_cmd_t;

/* argv[0] is "wpa_cli". */
void wpa_parse(int argc, char **argv, wpa_cmd_t *c);

/* Edits of the list. All return 0, or a negative errno; nothing is changed on an error. */
int wpa_net_add(known_net_t *nets, int *n, int max);
int wpa_net_set(known_net_t *nets, int *n, int id, const char *var, const char *value);
int wpa_net_remove(known_net_t *nets, int *n, int id);

/* get_network: 0 and `out`, or -EPERM for a key, -EINVAL for an unknown variable. */
int wpa_net_get(const known_net_t *nets, int n, int id, const char *var, char *out, size_t cap);

/* The lines of list_networks, scan_results and status. `say` gets each line. */
void wpa_fmt_list(const known_net_t *nets, int n, void (*say)(const char *line, void *ctx), void *ctx);
void wpa_fmt_scan_header(void (*say)(const char *line, void *ctx), void *ctx);
void wpa_fmt_scan_row(const char *ssid, int rssi_dbm, int channel, int secured,
                      char *out, size_t cap);
/* state: 0 down, 1 connecting, 2 up. `ip` may be NULL. */
void wpa_fmt_status(int state, const char *ssid, const char *ip,
                    void (*say)(const char *line, void *ctx), void *ctx);

/* Everything wpa_exec needs from the device: the answers go out through `say`, and each verb
 * that reaches the daemon goes through `send` ("SCAN", "STATUS", "JOIN <ssid>", "DISCONNECT",
 * "RECONNECT"; 0, or -1 after the callback has said why). */
typedef struct {
    void *ctx;
    void (*say)(const char *line, void *ctx);
    void (*err)(const char *text, void *ctx);
    int  (*send)(const char *cmd, void *ctx);
    int  (*scan_wait)(void *ctx);      /* waits for the scan to publish: 0, or -1 on a timeout */
    void (*scan_results)(void *ctx);
    void (*status)(void *ctx);         /* prints the status block once STATUS was sent */
    int  (*load)(known_net_t *nets, int *n, void *ctx);
    int  (*save)(const known_net_t *nets, int n, void *ctx);   /* 0 or -errno */
    /* Ids add_network handed out that no set_network has filled yet: adds `delta` (never
     * below 0) and returns the new count. It outlives one run, as wpa_supplicant's table does. */
    int  (*pending)(int delta, void *ctx);
} wpa_env_t;

/* Runs a parsed command; returns the exit status (0, or WPA_EXIT_*). Prints FAIL when the
 * request is refused, and OK when it is done. */
int wpa_exec(const wpa_cmd_t *c, const wpa_env_t *e);
