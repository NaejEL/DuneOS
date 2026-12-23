/*
 * wpa_cli — saved WiFi networks and the link, in wpa_cli's commands (see wpa_cli_cli.h).
 *
 * The saved networks are known.yaml; the daemon owns the link, so this tool sends commands
 * to the "wifi_daemon" slot and reads the state files it publishes.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "duneos/ambient.h"
#include "duneos/bin_args.h"
#include "duneos/known_yaml.h"
#include "duneos/libdune.h"
#include "duneos/wifi.h"

#include "wpa_cli_cli.h"

extern int usleep(unsigned int usec);

#define NET_STATUS     "/tmp/net_status"
#define WIFI_SCAN_PATH "/tmp/state/wifi_scan"
#define MAX_SCAN       16

static void say(const char *line, void *ctx)
{
    (void)ctx;
    write(STDOUT_FILENO, line, strlen(line));
    write(STDOUT_FILENO, "\n", 1);
}

static int ok(void)
{
    say("OK", NULL);
    return WPA_EXIT_OK;
}

static int fail(void)
{
    say("FAIL", NULL);
    return WPA_EXIT_FAIL;
}

static int send_cmd(const char *cmd)
{
    if (duneos_send("wifi_daemon", cmd, strlen(cmd) + 1) < 0) {
        duneos_bin_err("wpa_cli", "wifi_daemon not running (try: run -b wifi_daemon)");
        return -1;
    }
    return 0;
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
    if (send_cmd("SCAN") != 0) return WPA_EXIT_FAIL;
    for (int i = 0; i < 40; i++) {
        usleep(200 * 1000);
        if (read_scan(&b) == 0 && (int)b.seq != old_seq) return ok();
    }
    duneos_bin_err("wpa_cli", "scan timed out");
    return fail();
}

static int cmd_scan_results(void)
{
    scan_blob_t b;
    wpa_fmt_scan_header(say, NULL);
    if (read_scan(&b) != 0) return WPA_EXIT_OK;
    for (int j = 0; j < b.count; j++) {
        char row[128];
        wpa_fmt_scan_row(b.ap[j].ssid, (int)b.ap[j].rssi, (int)b.ap[j].channel,
                         b.ap[j].authmode != 0, row, sizeof row);
        say(row, NULL);
    }
    return WPA_EXIT_OK;
}

static int cmd_status(void)
{
    if (send_cmd("STATUS") != 0) return WPA_EXIT_FAIL;
    usleep(300 * 1000);

    ambient_wifi_t w;
    memset(&w, 0, sizeof(w));
    int fd = open(AMBIENT_WIFI_PATH, O_RDONLY);
    if (fd >= 0) {
        read(fd, &w, sizeof(w));
        close(fd);
    }

    char ip[32] = "";
    char buf[256];
    fd = open(NET_STATUS, O_RDONLY);
    if (fd >= 0) {
        int n = (int)read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (n > 0) {
            buf[n] = '\0';
            for (char *p = buf; p; p = strchr(p, '\n')) {
                if (*p == '\n') p++;
                if (strncmp(p, "ip=", 3) == 0) {
                    char *e = strchr(p, '\n');
                    if (e) *e = '\0';
                    snprintf(ip, sizeof ip, "%s", p + 3);
                    break;
                }
            }
        }
    }
    wpa_fmt_status(w.state, w.ssid, ip, say, NULL);
    return WPA_EXIT_OK;
}

static int load_nets(known_net_t *nets, int *n, char *fbuf, size_t fcap, int *lrc, char *path)
{
    *lrc = known_yaml_store_locate(path, KNOWN_YAML_PATH_CAP);
    int r = -1;
    const char *src;
    for (int i = 0; r < 0 && (src = known_yaml_store_read(*lrc, path, i)); i++)
        r = known_yaml_read(src, fbuf, fcap);
    *n = (r > 0) ? known_yaml_parse(fbuf, nets, KNOWN_YAML_MAX_NETS) : 0;
    return 0;
}

static int save_nets(int lrc, const char *path, const known_net_t *nets, int n, char *fbuf, size_t fcap)
{
    int wrc = known_yaml_store_write(lrc, path);
    if (wrc < 0) return wrc;
    return known_yaml_save(path, nets, n, fbuf, fcap);
}

static int bin_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8];
    char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 8);
    (void)cwd;

    wpa_cmd_t c;
    wpa_parse(argc, argv, &c);
    switch (c.kind) {
    case WPA_BAD_IFACE: {
        char m[64];
        snprintf(m, sizeof m, "%s: No such device", c.word);
        duneos_bin_err("wpa_cli", m);
        return WPA_EXIT_FAIL;
    }
    case WPA_BAD_COMMAND: {
        char m[64];
        snprintf(m, sizeof m, "unknown command '%s'", c.word);
        duneos_bin_err("wpa_cli", m);
        return WPA_EXIT_USAGE;
    }
    case WPA_BAD_USAGE:
        duneos_bin_err("wpa_cli", WPA_USAGE);
        return WPA_EXIT_USAGE;
    case WPA_SCAN:         return cmd_scan();
    case WPA_SCAN_RESULTS: return cmd_scan_results();
    case WPA_STATUS:       return cmd_status();
    case WPA_DISCONNECT:   return send_cmd("DISCONNECT") == 0 ? ok() : WPA_EXIT_FAIL;
    case WPA_RECONNECT:    return send_cmd("RECONNECT") == 0 ? ok() : WPA_EXIT_FAIL;
    default:
        break;
    }

    known_net_t nets[KNOWN_YAML_MAX_NETS];
    char fbuf[KNOWN_YAML_BUF_SIZE];
    char path[KNOWN_YAML_PATH_CAP];
    int n, lrc;
    load_nets(nets, &n, fbuf, sizeof fbuf, &lrc, path);

    switch (c.kind) {
    case WPA_LIST_NETWORKS:
        wpa_fmt_list(nets, n, say, NULL);
        return WPA_EXIT_OK;
    case WPA_ADD_NETWORK: {
        if (wpa_net_add(nets, &n, KNOWN_YAML_MAX_NETS) != 0) return fail();
        char id[12];
        snprintf(id, sizeof id, "%d", n);
        say(id, NULL);
        return WPA_EXIT_OK;
    }
    case WPA_SET_NETWORK: {
        if (wpa_net_set(nets, &n, c.id, c.var, c.value) != 0) return fail();
        int rc = save_nets(lrc, path, nets, n, fbuf, sizeof fbuf);
        if (rc < 0) {
            char m[80];
            snprintf(m, sizeof m, "cannot update known.yaml: %s", strerror(-rc));
            duneos_bin_err("wpa_cli", m);
            return fail();
        }
        return ok();
    }
    case WPA_GET_NETWORK: {
        char v[KNOWN_YAML_PSK_CAP];
        if (wpa_net_get(nets, n, c.id, c.var, v, sizeof v) != 0) return fail();
        say(v, NULL);
        return WPA_EXIT_OK;
    }
    case WPA_SELECT_NETWORK: {
        if (c.id >= n) return fail();
        char line[48];
        snprintf(line, sizeof line, "JOIN %s", nets[c.id].ssid);
        return send_cmd(line) == 0 ? ok() : WPA_EXIT_FAIL;
    }
    case WPA_ENABLE_NETWORK:
        return c.id < n ? ok() : fail();
    case WPA_REMOVE_NETWORK: {
        if (wpa_net_remove(nets, &n, c.id) != 0) return fail();
        int rc = save_nets(lrc, path, nets, n, fbuf, sizeof fbuf);
        if (rc < 0) return fail();
        return ok();
    }
    case WPA_SAVE_CONFIG:
        return ok();
    default:
        return WPA_EXIT_USAGE;
    }
}

void app_main(void)
{
    int rc = bin_main();
    if (rc != 0) duneos_exit(rc);
}
