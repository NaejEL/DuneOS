#pragma once

/*
 * hostapd's logic, apart from the OS: the files, the AP API, the interface registry and the
 * clock come in through hostapd_env_t, so the host suite (tests/host/test_hostapd.c) drives
 * it with fakes. hostapd.c is the glue.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/hostapd_conf.h"
#include "duneos/logfmt.h"
#include "duneos/wifi.h"

typedef struct {
    void *ctx;
    /* The length read (NUL-terminated by the caller's buffer) or -errno. */
    int  (*read_file)(void *ctx, const char *path, char *buf, size_t cap);
    int  (*ap_start)(void *ctx, const char *ssid, const char *psk, int channel, unsigned flags);
    int  (*ap_stop)(void *ctx);
    int  (*ap_status)(void *ctx, duneos_wifi_ap_status_t *out);
    /* 1 when ap0's method is static, with its address (network order in *addr). */
    int  (*if_static)(void *ctx, uint32_t *addr);
    /* Replaces the state file's content. */
    int  (*publish)(void *ctx, const char *buf, size_t len);
    uint32_t (*now_ms)(void *ctx);
    void (*log)(void *ctx, const char *line);
    int  (*getpid)(void *ctx);
} hostapd_env_t;

#define HOSTAPD_RETRY_STEPS 5

typedef struct {
    const hostapd_env_t *env;
    const char          *path_arg;

    hostapd_conf_t cfg;       /* what runs, or what was last asked */
    hostapd_conf_t work;      /* the file just read; its passphrase is wiped after a start */
    char           text[HOSTAPD_TEXT_MAX + 1];

    bool     up;
    bool     builtin;         /* started with the built-in 192.168.4.1/24 addressing */
    bool     desired;
    bool     retry_pending;
    unsigned retry_idx;
    log_repeat_t fails;       /* start failures logged since the last start that worked */
    uint32_t retry_at;
    uint32_t status_at;
    int      err;
    char     detail[HOSTAPD_ERR_MAX];
    unsigned seq;
    int      num_sta;
    char     address[16];
    int      owner;
} hostapd_t;

/* Reads the file and starts the AP from it. */
void hostapd_init(hostapd_t *h, const hostapd_env_t *env, const char *path_arg);

/* One of ENABLE, DISABLE, RELOAD, STATUS. Anything else is ignored. */
void hostapd_verb(hostapd_t *h, const char *verb);

/* Called about once a second: retries, the address watch, the station count. */
void hostapd_tick(hostapd_t *h);
