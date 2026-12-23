/*
 * hostapd — the access point link daemon for ap0 (Linux hostapd, a documented subset).
 *
 *   hostapd [<config file>]
 *
 * Reads /data/hostapd/hostapd.conf, else /etc/hostapd/hostapd.conf, and starts the soft-AP
 * from it. Verbs, over duneos_send (ADR 044): ENABLE, DISABLE, RELOAD, STATUS. Its state is
 * /tmp/state/hostapd. The logic is in hostapd_core.c, the file in sdk/net/hostapd_conf.c.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include "duneos/dlog.h"
#include "duneos/eth_ioctl.h"
#include "duneos/libdune.h"
#include "duneos/net.h"
#include "hostapd_core.h"

#define RECV_MS 1000
#define USAGE   "usage: hostapd [<config file>]"

static int env_read_file(void *ctx, const char *path, char *buf, size_t cap)
{
    (void)ctx;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -errno;
    size_t len = 0;
    int err = 0;
    for (;;) {
        ssize_t n = read(fd, buf + len, cap - 1 - len);
        if (n < 0) {
            err = errno;
            break;
        }
        if (n == 0) break;
        len += (size_t)n;
        if (len == cap - 1) {
            char extra;
            if (read(fd, &extra, 1) > 0) err = E2BIG;
            break;
        }
    }
    close(fd);
    return err ? -err : (int)len;
}

static int env_ap_start(void *ctx, const char *ssid, const char *psk, int channel, unsigned flags)
{
    (void)ctx;
    return duneos_wifi_ap_start(ssid, psk, channel, flags);
}

static int env_ap_stop(void *ctx)
{
    (void)ctx;
    return duneos_wifi_ap_stop();
}

static int env_ap_status(void *ctx, duneos_wifi_ap_status_t *out)
{
    (void)ctx;
    return duneos_wifi_ap_status(out);
}

static int env_if_static(void *ctx, uint32_t *addr)
{
    (void)ctx;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return 0;

    struct ifreq r;
    memset(&r, 0, sizeof(r));
    strncpy(r.ifr_name, "ap0", IF_NAMESIZE - 1);
    int statik = 0;
    if (ioctl(fd, DUNEOS_SIOCGIFMETHOD, &r) == 0 && r.ifr_metric == DUNEOS_IF_METHOD_STATIC) {
        memset(&r, 0, sizeof(r));
        strncpy(r.ifr_name, "ap0", IF_NAMESIZE - 1);
        if (ioctl(fd, SIOCGIFADDR, &r) == 0) {
            uint32_t a = ((const struct sockaddr_in *)&r.ifr_addr)->sin_addr.s_addr;
            if (a != 0) {
                *addr = a;
                statik = 1;
            }
        }
    }
    close(fd);
    return statik;
}

/* Written in place after the first write: with WiFi up /tmp is under its chunk threshold
 * and a longer rewrite could not grow (RAM-02). */
static int env_publish(void *ctx, const char *buf, size_t len)
{
    (void)ctx;
    mkdir("/tmp/state", 0755);
    int fd = open(HOSTAPD_STATE_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -errno;
    ssize_t w = write(fd, buf, len);
    close(fd);
    return w == (ssize_t)len ? 0 : -EIO;
}

static uint32_t env_now_ms(void *ctx)
{
    (void)ctx;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
}

static void env_log(void *ctx, const char *line)
{
    (void)ctx;
    DLOGI("%s", line);
}

static int env_getpid(void *ctx)
{
    (void)ctx;
    return getpid();
}

static hostapd_t s_hostapd;

static const hostapd_env_t s_env = {
    .read_file = env_read_file,
    .ap_start  = env_ap_start,
    .ap_stop   = env_ap_stop,
    .ap_status = env_ap_status,
    .if_static = env_if_static,
    .publish   = env_publish,
    .now_ms    = env_now_ms,
    .log       = env_log,
    .getpid    = env_getpid,
};

void app_main(void)
{
    char abuf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[4];
    char *cwd;
    int argc = duneos_bin_args(abuf, sizeof(abuf), &cwd, argv, 4);

    char path[96];
    const char *path_arg = NULL;
    if (argc >= 2) {
        if (argv[1][0] == '-' && argv[1][1]) {
            duneos_bin_badopt("hostapd", argv[1][1], USAGE);
            duneos_exit(1);
        }
        if (argc > 2 || strlen(argv[1]) + strlen(cwd) + 2 > sizeof(path)) {
            duneos_bin_err("hostapd", argc > 2 ? USAGE : "file name too long");
            duneos_exit(1);
        }
        duneos_bin_resolve(argv[1], cwd, path, sizeof(path));
        path_arg = path;
    }

    dlog_open("hostapd");
    hostapd_init(&s_hostapd, &s_env, path_arg);
    duneos_service_ready();

    for (;;) {
        duneos_msg_t msg;
        int n = duneos_recv(&msg, RECV_MS);
        if (n > 0) {
            msg.data[sizeof(msg.data) - 1] = '\0';
            hostapd_verb(&s_hostapd, msg.data);
        }
        hostapd_tick(&s_hostapd);
    }
}
