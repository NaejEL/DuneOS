#pragma once

/*
 * wpa_supplicant.conf — the WiFi network list, in wpa_supplicant's own file format
 * (ADR 083), shared by the daemon and by whatever else reads the file. Pure: no I/O.
 *
 *   ctrl_interface=DIR_OR_NAME       accepted, kept, otherwise ignored (there is no socket)
 *   update_config=1                  lets SAVE_CONFIG write the file back
 *
 *   network={
 *       ssid="MyNet"
 *       psk="secret123"              8..63 characters, or 64 hex digits unquoted
 *       key_mgmt=WPA-PSK             WPA-PSK, SAE or NONE (an open network)
 *       priority=5
 *       scan_ssid=1
 *       disabled=1
 *   }
 *
 * Every other key is refused by name, with its line; a value is never echoed back, so an
 * error message never carries a passphrase. A network without an ssid, or without a psk
 * and not key_mgmt=NONE, is refused. A network's id is its position in the file.
 *
 * wpa_conf_serialize() writes the one canonical form (a tab for the indent, the keys in the
 * order above, only those set): a file in that form parses and serializes byte for byte.
 * Comments are not kept.
 */

#include <stddef.h>
#include <stdint.h>

#define WPA_CONF_MAX_NETS 16
#define WPA_SSID_CAP      33   /* 32 characters + NUL */
#define WPA_PSK_CAP       65   /* 63-character passphrase or 64 hex digits + NUL */
#define WPA_CTRL_CAP      40
#define WPA_CONF_BUF_SIZE 3072 /* WPA_CONF_MAX_NETS full networks, spare */

typedef enum {
    WPA_KM_UNSET = 0,
    WPA_KM_PSK,
    WPA_KM_SAE,
    WPA_KM_NONE,
} wpa_km_t;

typedef struct {
    char    ssid[WPA_SSID_CAP];
    char    psk[WPA_PSK_CAP];
    uint8_t used;         /* the slot holds a network: its index is its id */
    uint8_t has_psk;
    uint8_t key_mgmt;     /* wpa_km_t */
    uint8_t scan_ssid;
    uint8_t disabled;
    uint8_t has_priority;
    uint8_t persisted;    /* it is in the file on the device */
    uint8_t temp;         /* session only: never written */
    int16_t priority;
} wpa_net_t;

typedef struct {
    wpa_net_t net[WPA_CONF_MAX_NETS];
    char      ctrl[WPA_CTRL_CAP];
    uint8_t   has_ctrl;
    uint8_t   update_config;
} wpa_conf_t;

typedef struct {
    int  line;
    char key[24];
    char why[24];
} wpa_conf_err_t;

void wpa_conf_init(wpa_conf_t *c);

/* 0, or -EINVAL with *err naming the line, the key and what is wrong with it. */
int wpa_conf_parse(const char *text, wpa_conf_t *c, wpa_conf_err_t *err);

/* Reads and parses the file at path a line at a time (no buffer the size of the file): 0,
 * -ENOENT when it cannot be opened, -EINVAL as wpa_conf_parse(). conf is empty on an error. */
int wpa_conf_load(const char *path, wpa_conf_t *c, wpa_conf_err_t *err);

/* Calls fn on each line of the file at path, in place (the line is NUL-terminated, a line over
 * 159 characters arrives cut with too_long set), reading it a chunk at a time. Stops at the
 * first nonzero return of fn and returns it; -ENOENT when the file cannot be opened. */
typedef int (*wpa_line_fn)(void *ctx, char *line, int too_long);
int wpa_conf_each_line(const char *path, wpa_line_fn fn, void *ctx);

/* Writes the saved networks to path through path.tmp and a rename, so an interrupted write
 * leaves the old file: 0 or -errno. */
int wpa_conf_save(const char *path, const wpa_conf_t *c);

/* "wpa_supplicant.conf: line 4: unsupported key 'eap'" — never a value. */
void wpa_conf_errmsg(const wpa_conf_err_t *err, char *out, size_t cap);

/* NUL-terminated text of the saved networks; the byte count, or -ENOSPC. */
int wpa_conf_serialize(const wpa_conf_t *c, char *out, size_t cap);

/* The number of complete networks (a slot in use that has its ssid). */
int wpa_conf_count(const wpa_conf_t *c);

/* A new empty network: its id, or -ENOSPC. */
int wpa_conf_add(wpa_conf_t *c);

/* 0, or -ENOENT. */
int wpa_conf_remove(wpa_conf_t *c, int id);

/* A complete, used network by id (NULL otherwise). */
wpa_net_t *wpa_conf_net(wpa_conf_t *c, int id);

/* SET_NETWORK / the file: `value` as written (strings quoted). 0, or -EINVAL. */
int wpa_net_set(wpa_net_t *n, const char *var, const char *value);

/* GET_NETWORK: 0 and the value as it would be set; -EPERM for psk, -EINVAL otherwise. */
int wpa_net_get(const wpa_net_t *n, const char *var, char *out, size_t cap);

/* Whether a network may be joined at all (a psk, or key_mgmt NONE). */
int wpa_net_ready(const wpa_net_t *n);

/* Overwrites buf with zeros in a way the optimiser keeps. */
void wpa_conf_wipe(void *buf, size_t len);
