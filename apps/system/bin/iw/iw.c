/*
 * wifi — WiFi control-plane CLI (wpa_cli spirit).
 *
 *   wifi scan                 scan via wifi_daemon, print visible networks
 *   wifi status               link state + ssid/rssi/ip
 *   wifi join <ssid> [psk]    remember psk in known.yaml, then connect
 *   wifi join --temp <ssid>   connect to an open network for this session only
 *   wifi disconnect           drop the link (no auto-reconnect)
 *   wifi reconnect            re-enable auto-connect to best known network
 *
 * The daemon owns the link; this tool only sends commands to the
 * "wifi_daemon" slot and reads the state files it publishes.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "duneos/ambient.h"
#include "duneos/bin_args.h"
#include "duneos/libdune.h"
#include "duneos/known_yaml.h"
#include "duneos/wifi.h"

#include "iw_join.h"

/* Not exposed by the toolchain's headers under default feature macros. */
extern int usleep(unsigned int usec);

#define USAGE "usage: iw scan | status | join [--temp] <ssid> [psk] | disconnect | reconnect"

#define NET_STATUS     "/tmp/net_status"
#define WIFI_SCAN_PATH "/tmp/state/wifi_scan"

#define MAX_SCAN   16
#define MAX_KNOWN  KNOWN_YAML_MAX_NETS

static void out(const char *s) { write(STDOUT_FILENO, s, strlen(s)); }
static void outf(const char *fmt, ...)
{
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) write(STDOUT_FILENO, buf, (size_t)(n < (int)sizeof(buf) ? n : (int)sizeof(buf) - 1));
}

static int send_cmd(const char *cmd)
{
    if (duneos_send("wifi_daemon", cmd, strlen(cmd) + 1) < 0) {
        duneos_bin_err("iw", "wifi_daemon not running (try: run -b wifi_daemon)");
        return -1;
    }
    return 0;
}

/* ---------------------------------------------------------------- scan -- */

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

    if (send_cmd("SCAN") != 0) return 1;

    for (int i = 0; i < 40; i++) {
        usleep(200 * 1000);
        if (read_scan(&b) == 0 && (int)b.seq != old_seq) {
            if (b.count == 0) { out("no networks found\n"); return 0; }
            outf("%-20s %5s %3s %s\n", "SSID", "RSSI", "CH", "SEC");
            for (int j = 0; j < b.count; j++)
                outf("%-20s %5d %3u %s\n",
                     b.ap[j].ssid, (int)b.ap[j].rssi, (unsigned)b.ap[j].channel,
                     b.ap[j].authmode ? "secured" : "open");
            return 0;
        }
    }
    duneos_bin_err("iw", "scan timed out");
    return 1;
}

/* -------------------------------------------------------------- status -- */

static int cmd_status(void)
{
    if (send_cmd("STATUS") != 0) return 1;
    usleep(300 * 1000);

    ambient_wifi_t w;
    memset(&w, 0, sizeof(w));
    int fd = open(AMBIENT_WIFI_PATH, O_RDONLY);
    if (fd >= 0) {
        read(fd, &w, sizeof(w));
        close(fd);
    }

    const char *state = (w.state == AMBIENT_WIFI_UP)         ? "up"
                      : (w.state == AMBIENT_WIFI_CONNECTING) ? "connecting"
                                                             : "down";
    outf("state: %s\n", state);
    if (w.state != AMBIENT_WIFI_DOWN && w.ssid[0]) outf("ssid: %s\n", w.ssid);
    if (w.state == AMBIENT_WIFI_UP) outf("rssi: %d dBm\n", (int)w.rssi_dbm);

    char buf[256];
    fd = open(NET_STATUS, O_RDONLY);
    if (fd >= 0) {
        int n = (int)read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (n > 0) {
            buf[n] = '\0';
            char *p = buf;
            while (p) {
                if (strncmp(p, "ip=", 3) == 0) {
                    char *e = strchr(p, '\n');
                    if (e) *e = '\0';
                    outf("ip: %s\n", p + 3);
                    break;
                }
                p = strchr(p, '\n');
                if (p) p++;
            }
        }
    }
    return 0;
}

/* ---------------------------------------------------- known.yaml editor -- */

static int update_known(const char *ssid, const char *psk)
{
    char path[KNOWN_YAML_PATH_CAP];
    int lrc = known_yaml_store_locate(path, sizeof(path));
    int wrc = known_yaml_store_write(lrc, path);
    if (wrc < 0) return wrc;

    known_net_t nets[MAX_KNOWN];
    int n;

    /* One buffer for both directions: the file is parsed in place and the
     * rewrite lands in the same bytes. iw runs in the shell's task (captured
     * mode), so a second 2 KiB frame here is 2 KiB off the shell's stack. */
    char fbuf[KNOWN_YAML_BUF_SIZE];

    /* The first write is seeded from the board-provisioned copy. */
    int r = -1;
    const char *src;
    for (int i = 0; r < 0 && (src = known_yaml_store_read(lrc, path, i)); i++)
        r = known_yaml_read(src, fbuf, sizeof(fbuf));
    n = (r > 0) ? known_yaml_parse(fbuf, nets, MAX_KNOWN) : 0;

    int idx = -1;
    for (int i = 0; i < n; i++)
        if (strcmp(nets[i].ssid, ssid) == 0) { idx = i; break; }
    if (idx < 0) {
        if (n >= MAX_KNOWN) return -ENOSPC;
        idx = n++;
        snprintf(nets[idx].ssid, sizeof(nets[idx].ssid), "%s", ssid);
    }
    if (strlen(psk) >= sizeof(nets[idx].psk)) return -EINVAL;
    snprintf(nets[idx].psk, sizeof(nets[idx].psk), "%s", psk);

    return known_yaml_save(path, nets, n, fbuf, sizeof(fbuf));
}

static int cmd_join(const char *ssid, const char *psk, const char *line)
{
    if (psk) {
        int rc = update_known(ssid, psk);
        if (rc < 0) {
            char m[80];
            snprintf(m, sizeof(m), "cannot update known.yaml: %s",
                     strerror(-rc));
            duneos_bin_err("iw", m);
            return 1;
        }
    }
    return (send_cmd(line) == 0) ? 0 : 1;
}

/* Nothing here reads or writes known.yaml: the daemon forgets the network. */
static int cmd_join_temp(const char *line)
{
    return (send_cmd(line) == 0) ? 0 : 1;
}

/* ---------------------------------------------------------------- main -- */

int app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8];
    char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 8);
    (void)cwd;

    if (argc < 2) { duneos_bin_err("iw", USAGE); return 2; }
    if (argv[1][0] == '-') {
        duneos_bin_badopt("iw", argv[1][1], USAGE);
        return 2;
    }

    if (strcmp(argv[1], "scan") == 0)       return cmd_scan();
    if (strcmp(argv[1], "status") == 0)     return cmd_status();
    if (strcmp(argv[1], "disconnect") == 0) return (send_cmd("DISCONNECT") == 0) ? 0 : 1;
    if (strcmp(argv[1], "reconnect") == 0)  return (send_cmd("RECONNECT") == 0) ? 0 : 1;
    if (strcmp(argv[1], "join") == 0) {
        iw_join_t j;
        int rc = iw_join_parse(argc, argv, &j);
        if (rc == IW_JOIN_USAGE) { duneos_bin_err("iw", USAGE); return 2; }
        if (rc == IW_JOIN_TOO_LONG) {
            duneos_bin_err("iw", "ssid too long (max 32)");
            return 1;
        }
        return j.temp ? cmd_join_temp(j.cmd) : cmd_join(j.ssid, j.psk, j.cmd);
    }

    duneos_bin_err("iw", USAGE);
    return 2;
}
