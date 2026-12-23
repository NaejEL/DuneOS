/*
 * iw — the WiFi radio, in Linux's `iw` syntax (see iw_cli.h; saved networks are `wpa_cli`).
 *
 *   iw dev                         the wireless interface
 *   iw dev wlan0 scan              scan via wifi_daemon, print the visible networks
 *   iw dev wlan0 link              the current association
 *   iw dev wlan0 disconnect        drop the link (no auto-reconnect)
 *   iw dev wlan0 connect SSID      join an open network for this session only
 *
 * The daemon owns the link; this tool only sends commands to the "wifi_daemon" slot and
 * reads the state files it publishes.
 */

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "duneos/ambient.h"
#include "duneos/bin_args.h"
#include "duneos/libdune.h"
#include "duneos/wifi.h"

#include "iw_cli.h"

/* Not exposed by the toolchain's headers under default feature macros. */
extern int usleep(unsigned int usec);

#define WIFI_SCAN_PATH "/tmp/state/wifi_scan"
#define MAX_SCAN       16

static void say(const char *line)
{
    write(STDOUT_FILENO, line, strlen(line));
    write(STDOUT_FILENO, "\n", 1);
}

static int send_cmd(const char *cmd)
{
    if (duneos_send("wifi_daemon", cmd, strlen(cmd) + 1) < 0) {
        duneos_bin_err("iw", "wifi_daemon not running (try: run -b wifi_daemon)");
        return IW_EXIT_FAIL;
    }
    return IW_EXIT_OK;
}

typedef struct {
    uint8_t          seq;
    uint8_t          count;
    duneos_wifi_ap_t ap[MAX_SCAN];
} scan_blob_t;

static int read_scan(scan_blob_t *b)
{
    int fd = open(WIFI_SCAN_PATH, O_RDONLY);
    if (fd < 0) return -1;
    int n = (int)read(fd, b, sizeof(*b));
    close(fd);
    if (n < 2) return -1;
    int have = (n - 2) / (int)sizeof(duneos_wifi_ap_t);
    if (b->count > have) b->count = (uint8_t)have;
    if (b->count > MAX_SCAN) b->count = MAX_SCAN;
    return 0;
}

static int cmd_scan(void)
{
    scan_blob_t b;
    int old_seq = (read_scan(&b) == 0) ? (int)b.seq : -1;

    if (send_cmd("SCAN") != 0) return IW_EXIT_FAIL;

    for (int i = 0; i < 40; i++) {
        usleep(200 * 1000);
        if (read_scan(&b) == 0 && (int)b.seq != old_seq) {
            for (int j = 0; j < b.count; j++) {
                char lines[5][96];
                int n = iw_fmt_bss(b.ap[j].ssid, (int)b.ap[j].rssi, (int)b.ap[j].channel,
                                   b.ap[j].authmode != 0, lines);
                for (int k = 0; k < n; k++) say(lines[k]);
            }
            return IW_EXIT_OK;
        }
    }
    duneos_bin_err("iw", "scan timed out");
    return IW_EXIT_FAIL;
}

/* Nothing here reads or writes known.yaml: the daemon forgets the network. */
static int cmd_join_temp(const char *ssid)
{
    char line[48];
    snprintf(line, sizeof line, "JOINTEMP %s", ssid);
    return send_cmd(line);
}

static int cmd_link(void)
{
    if (send_cmd("STATUS") != 0) return IW_EXIT_FAIL;
    usleep(300 * 1000);

    ambient_wifi_t w;
    memset(&w, 0, sizeof(w));
    int fd = open(AMBIENT_WIFI_PATH, O_RDONLY);
    if (fd >= 0) {
        read(fd, &w, sizeof(w));
        close(fd);
    }
    /* The radio publishes the SSID and the signal of the link; its channel is the one the
     * last scan saw that network on. */
    int channel = 0;
    scan_blob_t b;
    if (w.state == AMBIENT_WIFI_UP && read_scan(&b) == 0)
        for (int j = 0; j < b.count; j++)
            if (strcmp(b.ap[j].ssid, w.ssid) == 0) channel = (int)b.ap[j].channel;
    char lines[4][96];
    int n = iw_fmt_link(w.state == AMBIENT_WIFI_UP ? w.ssid : NULL, (int)w.rssi_dbm, channel, lines);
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
    case IW_SCAN:       return cmd_scan();
    case IW_LINK:       return cmd_link();
    case IW_DISCONNECT: return send_cmd("DISCONNECT");
    case IW_CONNECT: {
        if (!iw_ssid_ok(c.ssid)) {
            duneos_bin_err("iw", "ssid must be 1 to 32 characters");
            return IW_EXIT_FAIL;
        }
        return cmd_join_temp(c.ssid);
    }
    case IW_MOVED: {
        char m[160];
        snprintf(m, sizeof m, "'%s' moved to: %s", c.verb, c.moved);
        duneos_bin_err("iw", m);
        return IW_EXIT_FAIL;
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
