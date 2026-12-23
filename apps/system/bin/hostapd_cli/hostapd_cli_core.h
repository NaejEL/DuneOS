#pragma once

/*
 * hostapd_cli's logic over an environment of fakes (tests/host/test_hostapd_cli.c):
 * status, all_sta, enable, disable, reload.
 */

#include <stddef.h>
#include <stdint.h>

#include "duneos/wifi.h"

#define HCLI_WAIT_MS  10000u
#define HCLI_POLL_MS  200u

typedef struct {
    void *ctx;
    /* 1 when a hostapd slot is running: the state file outlives a killed daemon, so it
     * says nothing about liveness. */
    int  (*running)(void *ctx);
    /* The state file's text, its length, or -errno. */
    int  (*read_state)(void *ctx, char *buf, size_t cap);
    /* 0 or -errno: the daemon is not there to take it. */
    int  (*send_verb)(void *ctx, const char *verb);
    int  (*clients)(void *ctx, duneos_wifi_ap_client_t *out, int max);
    uint32_t (*now_ms)(void *ctx);
    void (*sleep_ms)(void *ctx, unsigned ms);
    void (*out)(void *ctx, const char *line);
    void (*err)(void *ctx, const char *line);   /* diagnostics: stderr */
} hcli_env_t;

#define HCLI_USAGE "usage: hostapd_cli [-i ap0] status|all_sta|enable|disable|reload"

/* The exit status: 0, or 1 on a failure, an error in the state or a usage error. */
int hcli_run(const hcli_env_t *env, int argc, char **argv);
