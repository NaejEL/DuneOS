#pragma once

/*
 * wpa_cli's pure half: the command line turned into the control request wpa_supplicant
 * understands (its verbs, upper case, the arguments as typed), so the host suite runs the
 * shipped code (tests/host/test_wpa_cli.c). The daemon owns the network list and the answers;
 * this tool only sends a request and prints the reply (<duneos/wpa_client.h>).
 *
 * A reply that starts with FAIL makes the exit status 1. A key is never printed: the daemon
 * answers FAIL to `get_network N psk`.
 */

#include <stddef.h>

#define WPA_EXIT_OK     0
#define WPA_EXIT_FAIL   1
#define WPA_EXIT_USAGE  1

#define WPA_IFNAME "wlan0"

#define WPA_USAGE \
    "usage: wpa_cli [-i wlan0] ping | status | scan | scan_results | list_networks |\n" \
    "       add_network | set_network ID VAR VALUE | get_network ID VAR |\n" \
    "       select_network ID | enable_network ID | disable_network ID | remove_network ID |\n" \
    "       save_config | disconnect | reconnect"

typedef enum {
    WPA_OK = 0,
    WPA_BAD_USAGE,
    WPA_BAD_COMMAND,
    WPA_BAD_IFACE,
} wpa_status_kind_t;

typedef struct {
    wpa_status_kind_t kind;
    char        line[160];   /* the control request */
    int         timeout_ms;  /* how long the answer may take */
    const char *word;        /* the unknown command or interface */
} wpa_cmd_t;

/* argv[0] is "wpa_cli". */
void wpa_parse(int argc, char **argv, wpa_cmd_t *c);

/* 1 when the reply is a refusal (starts with FAIL). */
int wpa_reply_failed(const char *reply);
