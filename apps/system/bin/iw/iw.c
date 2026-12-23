/*
 * iw — the WiFi radio, in Linux's `iw` syntax (see iw_cli.h; saved networks are `wpa_cli`).
 *
 *   iw dev                         the wireless interface
 *   iw dev wlan0 scan [passive]    scan, print the visible networks
 *   iw dev wlan0 link              the current association
 *   iw dev wlan0 disconnect        drop the link (no auto-reconnect)
 *   iw dev wlan0 connect SSID      join an open network for this session only
 *
 * The daemon owns the link; this tool only sends control requests to wpa_supplicant
 * (<duneos/wpa_client.h>).
 */

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "duneos/ambient.h"
#include "duneos/bin_args.h"
#include "duneos/libdune.h"
#include "duneos/wpa_client.h"
#include "duneos/wpa_scan.h"

#include "iw_cli.h"

#define WPA_MAX_BSS 16
#define T_FAST 5000
#define T_SCAN 20000
#define T_JOIN 40000

static void say(const char *line)
{
    write(STDOUT_FILENO, line, strlen(line));
    write(STDOUT_FILENO, "\n", 1);
}

static int ask(const char *line, char *reply, size_t cap, int ms)
{
    int rc = wpa_client_request(line, reply, cap, ms);
    if (rc == -ENOENT) {
        duneos_bin_err("iw", "wpa_supplicant not running (try: run -b wpa_supplicant)");
        return IW_EXIT_FAIL;
    }
    if (rc != 0) {
        duneos_bin_err("iw", "no answer from wpa_supplicant");
        return IW_EXIT_FAIL;
    }
    return IW_EXIT_OK;
}

static int ask_ok(const char *line, int ms)
{
    char reply[24];
    if (ask(line, reply, sizeof reply, ms) != 0) return IW_EXIT_FAIL;
    if (strncmp(reply, "FAIL", 4) == 0) {
        duneos_bin_err("iw", "the request was refused");
        return IW_EXIT_FAIL;
    }
    return IW_EXIT_OK;
}

static int cmd_scan(const char *verb)
{
    char reply[WPA_REPLY_MAX + 1];
    if (ask(verb, reply, sizeof reply, T_SCAN) != 0) return IW_EXIT_FAIL;
    if (strncmp(reply, "FAIL", 4) == 0) {
        duneos_bin_err("iw", "scan failed");
        return IW_EXIT_FAIL;
    }

    wpa_bss_row_t rows[WPA_MAX_BSS];
    int cnt = wpa_scan_parse(reply, rows, WPA_MAX_BSS, 0);
    for (int i = 0; i < cnt; i++) {
        char lines[5][96];
        int n = iw_fmt_bss(rows[i].ssid, (int)rows[i].rssi, (int)rows[i].channel,
                           rows[i].auth != 0, lines);
        for (int k = 0; k < n; k++) say(lines[k]);
    }
    return IW_EXIT_OK;
}

/* A session-only join: add, name, mark open and session-only, select. The daemon forgets the network when the
 * link goes, and nothing is saved. */
static int cmd_join_temp(const char *ssid)
{
    for (const char *p = ssid; *p; p++) {
        if (*p == '"' || (unsigned char)*p < 0x20 || *p == 0x7f) {
            duneos_bin_err("iw", "ssid cannot hold a quote or a control character");
            return IW_EXIT_FAIL;
        }
    }

    char reply[24];
    if (ask("ADD_NETWORK", reply, sizeof reply, T_FAST) != 0) return IW_EXIT_FAIL;
    int id = atoi(reply);
    if (strncmp(reply, "FAIL", 4) == 0) {
        duneos_bin_err("iw", "no room for another network");
        return IW_EXIT_FAIL;
    }

    char line[96];
    int rc = 0;
    snprintf(line, sizeof line, "SET_NETWORK %d ssid \"%s\"", id, ssid);
    if (ask_ok(line, T_FAST) != 0) rc = IW_EXIT_FAIL;
    if (rc == 0) {
        snprintf(line, sizeof line, "SET_NETWORK %d key_mgmt NONE", id);
        if (ask_ok(line, T_FAST) != 0) rc = IW_EXIT_FAIL;
    }
    if (rc == 0) {
        snprintf(line, sizeof line, "SET_NETWORK %d duneos_temp 1", id);
        if (ask_ok(line, T_FAST) != 0) rc = IW_EXIT_FAIL;
    }
    if (rc == 0) {
        snprintf(line, sizeof line, "SELECT_NETWORK %d", id);
        return ask_ok(line, T_JOIN);
    }
    snprintf(line, sizeof line, "REMOVE_NETWORK %d", id);
    ask_ok(line, T_FAST);
    return rc;
}

static int cmd_link(void)
{
    char reply[160];
    if (ask("STATUS", reply, sizeof reply, T_FAST) != 0) return IW_EXIT_FAIL;

    ambient_wifi_t w;
    memset(&w, 0, sizeof(w));
    int fd = open(AMBIENT_WIFI_PATH, O_RDONLY);
    if (fd >= 0) {
        read(fd, &w, sizeof(w));
        close(fd);
    }
    int up = strstr(reply, "wpa_state=COMPLETED") != NULL;
    char lines[4][96];
    int n = iw_fmt_link(up ? w.ssid : NULL, (int)w.rssi_dbm, 0, lines);
    for (int k = 0; k < n; k++) say(lines[k]);
    return IW_EXIT_OK;
}

static int bin_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8];
    char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 8);
    (void)cwd;

    if (argc >= 2 && argv[1][0] == '-') {
        duneos_bin_badopt("iw", argv[1][1], IW_USAGE);
        return IW_EXIT_USAGE;
    }

    iw_cmd_t c;
    iw_parse(argc, argv, &c);
    switch (c.kind) {
    case IW_DEV: {
        char lines[3][64];
        int n = iw_fmt_dev(lines);
        for (int k = 0; k < n; k++) say(lines[k]);
        return IW_EXIT_OK;
    }
    case IW_SCAN:         return cmd_scan("SCAN_RESULTS");
    case IW_SCAN_PASSIVE: return cmd_scan("DUNEOS_SURVEY_PASSIVE");
    case IW_LINK:         return cmd_link();
    case IW_DISCONNECT:   return ask_ok("DISCONNECT", T_FAST);
    case IW_CONNECT: {
        if (!iw_ssid_ok(c.ssid)) {
            duneos_bin_err("iw", "ssid must be 1 to 32 characters");
            return IW_EXIT_FAIL;
        }
        return cmd_join_temp(c.ssid);
    }
    case IW_MOVED: {
        char m[160];
        int rc = iw_moved_message(&c, m, sizeof m);
        duneos_bin_err("iw", m);
        return rc;
    }
    case IW_BAD_IFACE: {
        char m[64];
        snprintf(m, sizeof m, "%s: No such device", c.verb);
        duneos_bin_err("iw", m);
        return IW_EXIT_FAIL;
    }
    default:
        duneos_bin_err("iw", IW_USAGE);
        return IW_EXIT_USAGE;
    }
}

void app_main(void)
{
    int rc = bin_main();
    if (rc != 0) duneos_exit(rc);
}
