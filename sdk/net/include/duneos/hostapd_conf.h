#pragma once

/*
 * The subset of hostapd.conf that DuneOS reads, resolved to the duneos_wifi_ap_start()
 * request, and the key=value state file hostapd publishes. Pure: no socket, no file, no
 * AP call (tests/host/test_hostapd.c).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HOSTAPD_TEXT_MAX   1536   /* bytes read from one configuration file */
#define HOSTAPD_ERR_MAX    128
#define HOSTAPD_STATE_MAX  384
#define HOSTAPD_STATE_PATH "/tmp/state/hostapd"
#define HOSTAPD_DATA_CONF  "/data/hostapd/hostapd.conf"
#define HOSTAPD_ETC_CONF   "/etc/hostapd/hostapd.conf"

typedef struct {
    char     ssid[33];
    uint8_t  channel;
    uint8_t  wpa;           /* 0 open, 1, 2 or 3 */
    bool     open;
    char     psk[64];       /* the caller wipes it once the start is made */
    uint32_t psk_hash;      /* to tell a changed passphrase on RELOAD; not the secret */
    unsigned flags;         /* duneos_wifi_ap_start() flags, DUNEOS_WIFI_AP_OPEN included */
    char     key_mgmt[16];  /* "WPA-PSK", "SAE", "WPA-PSK SAE" or "NONE" */
    char     pairwise[16];  /* "TKIP", "CCMP", "TKIP CCMP", "GCMP", "GCMP-256" or "" */
    char     radio_key[16]; /* the key to name when the radio answers -ENOTSUP */
} hostapd_conf_t;

/*
 * Parses one file. 0 with *out filled, or -EINVAL with err holding one message line,
 * "hostapd: unsupported key '<key>' (line <n>)" or "hostapd: invalid value for '<key>'
 * (line <n>)". The whole file is refused for one bad line. The text of a value never
 * enters a message.
 */
int hostapd_conf_parse(const char *text, hostapd_conf_t *out, char *err, size_t errsz);

/* Whether two parsed files start the same AP. */
bool hostapd_conf_same(const hostapd_conf_t *a, const hostapd_conf_t *b);

typedef struct {
    bool     enabled;
    int      err;           /* a positive errno, 0 for none */
    char     detail[HOSTAPD_ERR_MAX];
    char     ssid[33];
    int      channel;
    int      wpa;
    char     key_mgmt[16];
    char     pairwise[16];
    int      num_sta;
    char     address[16];
    int      owner;
    unsigned seq;
} hostapd_state_t;

/* The state file's text. The length, or -E2BIG. Never carries a passphrase. */
int hostapd_state_format(const hostapd_state_t *st, char *buf, size_t cap);

/* The value of `key` in a state file's text into out; 0 or -ENOENT. */
int hostapd_state_get(const char *text, const char *key, char *out, size_t outsz);
