#pragma once

/*
 * iw's pure half: the command line and the text of its output, so the host suite runs the
 * shipped code (tests/host/test_iw_cli.c).
 *
 * `iw` here is the radio side only, as on Linux: `iw dev`, and `iw dev wlan0 scan | link |
 * disconnect | connect SSID`. Saved networks and keys belong to `wpa_cli`; the verbs the old
 * `iw` had for them answer with where they went. `connect SSID` joins an open network for
 * the session, the way Linux's `iw connect` does without a key.
 *
 * No BSSID or frequency is exposed by the radio driver: a BSS line carries the all-zero
 * address and the frequency of its channel.
 */

#include <stddef.h>
#include <stdint.h>

#define IW_EXIT_OK     0
#define IW_EXIT_FAIL   1
#define IW_EXIT_USAGE  1

#define IW_IFNAME "wlan0"

#define IW_USAGE "usage: iw dev | iw dev wlan0 scan [passive] | link | disconnect | connect SSID"

typedef enum {
    IW_DEV,
    IW_SCAN,
    IW_SCAN_PASSIVE,   /* listens instead of probing: wpa_supplicant has no request for it */
    IW_LINK,
    IW_DISCONNECT,
    IW_CONNECT,
    IW_MOVED,      /* an old verb: `moved` names the wpa_cli command that replaced it */
    IW_BAD_USAGE,
    IW_BAD_IFACE,
} iw_kind_t;

typedef struct {
    iw_kind_t   kind;
    const char *ssid;    /* IW_CONNECT */
    const char *verb;    /* IW_MOVED */
    const char *moved;   /* IW_MOVED */
} iw_cmd_t;

/* argv[0] is "iw". */
void iw_parse(int argc, char **argv, iw_cmd_t *c);

int iw_ssid_ok(const char *ssid);

/* IW_MOVED: writes the diagnostic ("'scan' moved to: iw dev wlan0 scan", which iw prints
 * after its own "iw: " prefix) and returns the exit status, IW_EXIT_FAIL. */
int iw_moved_message(const iw_cmd_t *c, char *out, size_t cap);

/* `iw dev`: the text, one line per entry of `lines`. Returns how many. */
int iw_fmt_dev(char lines[3][64]);

/* One BSS block of `iw dev wlan0 scan`; returns how many lines were written to `lines`. */
int iw_fmt_bss(const char *ssid, int rssi_dbm, int channel, int secured, char lines[5][96]);

/* `iw dev wlan0 link`. `ssid` is NULL when not connected; `channel` is 0 when the radio did
 * not report it, and the freq line is then left out. Returns how many lines were written. */
int iw_fmt_link(const char *ssid, int rssi_dbm, int channel, char lines[4][96]);

/* The frequency in MHz of a 2.4 GHz channel, 0 for an unknown one. */
int iw_channel_mhz(int channel);
