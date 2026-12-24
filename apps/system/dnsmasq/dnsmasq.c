/*
 * dnsmasq — the DHCP server of an interface ifupdown addressed (dnsmasq's DHCP subset).
 *
 *   dnsmasq [-C <file>] [--test]
 *
 * It never sets an address: it waits for an `inet static` stanza to address the
 * interface, then starts the kernel's DHCP server on it. Verbs over duneos_send: RELOAD,
 * STATUS. State in /tmp/state/dnsmasq. The parser and the apply step are in
 * dnsmasq_conf.c, which the host suite drives over fakes.
 */

#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include "duneos/eth_ioctl.h"
#include "duneos/ifupdown.h"
#include "duneos/libdune.h"
#include "duneos/net.h"

#include "dnsmasq_conf.h"

_Static_assert(DUNEOS_IF_METHOD_STATIC == 2 && DUNEOS_IF_METHOD_DHCP == 1, "dnsmasq_conf.c method values");

#define RECV_MS   2000
#define MAX_ARGS  6
#define USAGE     "usage: dnsmasq [-C <file>] [--test]"

static int s_sock = -1;

/* Everything dnsmasq says goes to stderr, "syntax check OK." included, as on Linux. */
static void say(const char *line)
{
    write(STDERR_FILENO, line, strlen(line));
    write(STDERR_FILENO, "\r\n", 2);
}

static void env_say(void *ctx, const char *line)
{
    (void)ctx;
    say(line);
}

static int env_iface(void *ctx, const char *name, dm_iface_t *info)
{
    (void)ctx;
    struct ifaddrs *list = NULL;
    if (getifaddrs(&list) != 0) return -ENODEV;
    int rc = -ENODEV;
    memset(info, 0, sizeof(*info));
    for (const struct ifaddrs *ifa = list; ifa; ifa = ifa->ifa_next) {
        if (strcmp(ifa->ifa_name, name) != 0) continue;
        rc = 0;
        if (ifa->ifa_addr) info->addr = ((const struct sockaddr_in *)ifa->ifa_addr)->sin_addr.s_addr;
        if (ifa->ifa_netmask) info->mask = ((const struct sockaddr_in *)ifa->ifa_netmask)->sin_addr.s_addr;
        break;
    }
    freeifaddrs(list);
    if (rc != 0) return rc;

    struct duneos_ifreq r;
    memset(&r, 0, sizeof(r));
    strncpy(r.ifr_name, name, DUNEOS_IF_NAMESIZE - 1);
    if (ioctl(s_sock, DUNEOS_SIOCGIFMETHOD, &r) == 0) info->method = r.u.ivalue;
    return 0;
}

static int env_dhcp_start(void *ctx, const char *name, uint32_t first, uint32_t last, bool router)
{
    (void)ctx;
    struct duneos_ifreq r;
    memset(&r, 0, sizeof(r));
    strncpy(r.ifr_name, name, DUNEOS_IF_NAMESIZE - 1);
    r.u.dhcps.first = first;
    r.u.dhcps.last = last;
    r.u.dhcps.flags = router ? DUNEOS_DHCPS_ROUTER : 0;
    return ioctl(s_sock, DUNEOS_SIOCSDHCPSTART, &r) == 0 ? 0 : -errno;
}

static int env_dhcp_stop(void *ctx, const char *name)
{
    (void)ctx;
    struct duneos_ifreq r;
    memset(&r, 0, sizeof(r));
    strncpy(r.ifr_name, name, DUNEOS_IF_NAMESIZE - 1);
    return ioctl(s_sock, DUNEOS_SIOCSDHCPSTOP, &r) == 0 ? 0 : -errno;
}

static int env_read_file(void *ctx, const char *path, char *buf, size_t cap)
{
    (void)ctx;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -errno;
    size_t len = 0;
    for (;;) {
        ssize_t n = read(fd, buf + len, cap - len);
        if (n <= 0) break;
        len += (size_t)n;
        if (len == cap) {
            char extra;
            if (read(fd, &extra, 1) > 0) len = cap + 1;
            break;
        }
    }
    close(fd);
    if (len > cap) return -E2BIG;
    buf[len] = '\0';
    return (int)len;
}

static int env_configured(void *ctx, const char *name)
{
    char buf[512];
    int n = env_read_file(ctx, IFU_STATE_PATH, buf, sizeof(buf) - 1);
    if (n <= 0) return 0;
    size_t l = strlen(name);
    for (const char *p = buf; p; ) {
        if (strncmp(p, name, l) == 0 && p[l] == '=') return 1;
        p = strchr(p, 10);
        if (p) p++;
    }
    return 0;
}

/* Written once, then in place: with WiFi up /tmp's free internal RAM sits under its
 * chunk threshold, and O_TRUNC keeps the chunk the first write took. */
static void env_publish(void *ctx, const char *text, size_t len)
{
    (void)ctx;
    mkdir("/tmp/state", 0755);
    int fd = open(DM_STATE_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    if (len > 0 && write(fd, text, len) != (ssize_t)len) say("dnsmasq: short write of the state file");
    close(fd);
}

static const dm_env_t s_env = {
    .iface      = env_iface,
    .configured = env_configured,
    .dhcp_start = env_dhcp_start,
    .dhcp_stop  = env_dhcp_stop,
    .read_file  = env_read_file,
    .publish    = env_publish,
    .say        = env_say,
};

void app_main(void)
{
    char abuf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[MAX_ARGS];
    char *cwd;
    int argc = duneos_bin_args(abuf, sizeof(abuf), &cwd, argv, MAX_ARGS);

    const char *path = NULL;
    char rpath[64];
    bool test = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-C") == 0 && i + 1 < argc) {
            if (strlen(argv[++i]) + strlen(cwd ? cwd : "") + 2 > sizeof(rpath)) {
                say("dnsmasq: file name too long");
                duneos_exit(1);
            }
            duneos_bin_resolve(argv[i], cwd ? cwd : "", rpath, sizeof(rpath));
            path = rpath;
        } else if (strcmp(argv[i], "--test") == 0) {
            test = true;
        } else {
            if (argv[i][0] == '-' && argv[i][1] && strcmp(argv[i], "-C") != 0)
                duneos_bin_badopt("dnsmasq", argv[i][1], USAGE);
            else say(USAGE);
            duneos_exit(1);
        }
    }

    dm_t d;
    dm_init(&d, path);
    if (test) duneos_exit(dm_check(&d, &s_env));

    s_sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (s_sock < 0) {
        say("dnsmasq: no socket");
        duneos_exit(1);
    }

    dm_load(&d, &s_env);
    dm_poll(&d, &s_env);
    dm_publish(&d, &s_env, false);
    duneos_service_ready();

    for (;;) {
        duneos_msg_t msg;
        int n = duneos_recv(&msg, RECV_MS);
        if (n > 0) {
            msg.data[sizeof(msg.data) - 1] = '\0';
            if (strcmp(msg.data, "RELOAD") == 0) {
                dm_reload(&d, &s_env);
            } else if (strcmp(msg.data, "STATUS") == 0) {
                dm_publish(&d, &s_env, true);
            }
            continue;
        }
        dm_poll(&d, &s_env);
    }
}
