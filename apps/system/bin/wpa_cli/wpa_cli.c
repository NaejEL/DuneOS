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
#include <stdlib.h>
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

static void err(const char *text, void *ctx)
{
    (void)ctx;
    duneos_bin_err("wpa_cli", text);
}

static int g_scan_seq = -1;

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

static int env_send(const char *cmd, void *ctx)
{
    (void)ctx;
    if (strcmp(cmd, "SCAN") == 0) {
        scan_blob_t b;
        g_scan_seq = (read_scan(&b) == 0) ? (int)b.seq : -1;
    }
    if (duneos_send("wifi_daemon", cmd, strlen(cmd) + 1) < 0) {
        duneos_bin_err("wpa_cli", "wifi_daemon not running (try: run -b wifi_daemon)");
        return -1;
    }
    return 0;
}

static int env_scan_wait(void *ctx)
{
    (void)ctx;
    scan_blob_t b;
    for (int i = 0; i < 40; i++) {
        usleep(200 * 1000);
        if (read_scan(&b) == 0 && (int)b.seq != g_scan_seq) return 0;
    }
    return -1;
}

static void env_scan_results(void *ctx)
{
    (void)ctx;
    scan_blob_t b;
    if (read_scan(&b) != 0) return;
    for (int j = 0; j < b.count; j++) {
        char row[128];
        wpa_fmt_scan_row(b.ap[j].ssid, (int)b.ap[j].rssi, (int)b.ap[j].channel,
                         b.ap[j].authmode != 0, row, sizeof row);
        say(row, NULL);
    }
}

static void env_status(void *ctx)
{
    (void)ctx;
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
}

typedef struct {
    char fbuf[KNOWN_YAML_BUF_SIZE];
    char path[KNOWN_YAML_PATH_CAP];
    int  lrc;
} store_t;

static int env_load(known_net_t *nets, int *n, void *ctx)
{
    store_t *st = ctx;
    st->lrc = known_yaml_store_locate(st->path, KNOWN_YAML_PATH_CAP);
    int r = -1;
    const char *src;
    for (int i = 0; r < 0 && (src = known_yaml_store_read(st->lrc, st->path, i)); i++)
        r = known_yaml_read(src, st->fbuf, sizeof st->fbuf);
    *n = (r > 0) ? known_yaml_parse(st->fbuf, nets, KNOWN_YAML_MAX_NETS) : 0;
    return 0;
}

static int env_save(const known_net_t *nets, int n, void *ctx)
{
    store_t *st = ctx;
    int wrc = known_yaml_store_write(st->lrc, st->path);
    if (wrc < 0) return wrc;
    return known_yaml_save(st->path, nets, n, st->fbuf, sizeof st->fbuf);
}

#define PENDING_PATH "/tmp/state/wpa_cli_pending"

static int env_pending(int delta, void *ctx)
{
    (void)ctx;
    char b[12] = "";
    int fd = open(PENDING_PATH, O_RDONLY);
    if (fd >= 0) {
        int r = (int)read(fd, b, sizeof b - 1);
        b[r > 0 ? r : 0] = '\0';
        close(fd);
    }
    int p = atoi(b) + delta;
    if (p < 0) p = 0;
    if (delta == 0) return p;
    fd = open(PENDING_PATH, O_WRONLY | O_TRUNC);
    if (fd < 0) return -EIO;
    int len = snprintf(b, sizeof b, "%d", p);
    ssize_t w = write(fd, b, (size_t)len);
    close(fd);
    return w == len ? p : -EIO;
}

static void pending_create_once(void)
{
    int fd = open(PENDING_PATH, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) return;
    write(fd, "0", 1);
    close(fd);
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
    pending_create_once();
    store_t st;
    const wpa_env_t env = {
        .ctx = &st, .say = say, .err = err, .send = env_send, .scan_wait = env_scan_wait,
        .scan_results = env_scan_results, .status = env_status, .load = env_load,
        .save = env_save, .pending = env_pending,
    };
    return wpa_exec(&c, &env);
}

void app_main(void)
{
    int rc = bin_main();
    if (rc != 0) duneos_exit(rc);
}
