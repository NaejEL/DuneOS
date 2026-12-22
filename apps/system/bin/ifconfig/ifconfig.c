/*
 * ifconfig — the network interfaces, as the kernel's registry lists them.
 *
 *   ifconfig          every interface, then the default route
 *   ifconfig <name>   one interface
 *   ifconfig <name> up|down   set or clear IFF_UP (permission NET_ADMIN)
 *
 * Listing needs NET: getifaddrs for the list and the counters, SIOCGIFHWADDR for
 * the MAC, the private default-route read for the last line. An administrative
 * down takes the link down and gives the radio back when nothing else needs it.
 */

#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <errno.h>

#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include "duneos/wifi.h"
#include "duneos/net.h"
#include "duneos/eth_ioctl.h"
#include "duneos/bin_args.h"

#include "ifconfig_fmt.h"

static void out(const char *s) { write(STDOUT_FILENO, s, strlen(s)); }
static void outf(const char *fmt, ...)
{
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    out(buf);
}

static uint32_t sin_addr(const struct sockaddr *sa)
{
    return ((const struct sockaddr_in *)sa)->sin_addr.s_addr;
}

static void fill_view(ifc_view_t *v, const struct ifaddrs *ifa, int sock)
{
    memset(v, 0, sizeof(*v));
    v->name  = ifa->ifa_name;
    v->flags = ifa->ifa_flags;
    if (ifa->ifa_addr) {
        v->has_addr = true;
        v->ip       = sin_addr(ifa->ifa_addr);
        v->mask     = ifa->ifa_netmask ? sin_addr(ifa->ifa_netmask) : 0;
    }
    if (ifa->ifa_data) {
        const struct duneos_if_stats *st = ifa->ifa_data;
        v->rx_packets = st->rx_packets;
        v->rx_bytes   = st->rx_bytes;
        v->rx_errors  = st->rx_errors;
        v->rx_dropped = st->rx_dropped;
        v->tx_packets = st->tx_packets;
        v->tx_bytes   = st->tx_bytes;
        v->tx_errors  = st->tx_errors;
        v->tx_dropped = st->tx_dropped;
    }
    if (sock >= 0) {
        struct ifreq r;
        memset(&r, 0, sizeof(r));
        strncpy(r.ifr_name, ifa->ifa_name, IF_NAMESIZE - 1);
        if (ioctl(sock, SIOCGIFHWADDR, &r) == 0) {
            v->has_mac = true;
            memcpy(v->mac, r.ifr_hwaddr.sa_data, sizeof(v->mac));
        }
    }
}

static void print_link(const char *name)
{
    eth_link_status_t lnk = { 0 };
    int efd = open("/dev/eth0", O_RDWR);
    if (efd < 0) return;
    ioctl(efd, ETH_GET_LINK_STATUS, &lnk);
    close(efd);

    if (name) {
        if (lnk.up)
            outf("       link: up, %lu Mbps %s-duplex\r\n",
                 (unsigned long)lnk.speed_mbps, lnk.full_duplex ? "full" : "half");
        else
            out("       link: down\r\n");
        return;
    }

    /* No registry entry for the wired link yet: the old report. */
    duneos_net_info_t info;
    if (duneos_eth_get_info(&info) == 0) {
        outf("eth0:  inet %s  netmask %s  gateway %s\r\n", info.ip, info.netmask, info.gw);
        outf("       ether %s\r\n", info.mac);
    } else if (lnk.up) {
        out("eth0:  link up, no IP yet (DHCP pending)\r\n");
    } else {
        out("eth0:  no link\r\n");
    }
    if (lnk.up)
        outf("       link: up, %lu Mbps %s-duplex\r\n",
             (unsigned long)lnk.speed_mbps, lnk.full_duplex ? "full" : "half");
}

static void print_extra(void *ctx, const ifc_view_t *v)
{
    (void)ctx;
    if (strncmp(v->name, "eth", 3) == 0) {
        print_link(v->name);
        return;
    }
    if (strcmp(v->name, "wlan0") != 0) return;
    duneos_net_info_t info;
    if (duneos_wifi_get_info(&info) == 0)
        outf("       ssid: %s  signal: %d dBm\r\n", info.ssid, (int)info.rssi);
}


typedef struct {
    struct ifaddrs *list;
} run_t;

static int env_sock_open(void *ctx)
{
    (void)ctx;
    return socket(AF_INET, SOCK_DGRAM, 0);
}

static void env_sock_close(void *ctx, int fd)
{
    (void)ctx;
    close(fd);
}

static int env_iface(void *ctx, int idx, int sock, ifc_view_t *v)
{
    run_t *r = ctx;
    if (idx == 0 && !r->list && getifaddrs(&r->list) != 0) r->list = NULL;
    const struct ifaddrs *ifa = r->list;
    for (int i = 0; ifa && i < idx; i++) ifa = ifa->ifa_next;
    if (!ifa) return 0;
    fill_view(v, ifa, sock);
    return 1;
}

static void env_no_eth(void *ctx)
{
    (void)ctx;
    print_link(NULL);
}

static int env_default_route(void *ctx, int sock, char *dev, size_t devsz, uint32_t *gw)
{
    (void)ctx;
    struct ifreq r;
    memset(&r, 0, sizeof(r));
    if (ioctl(sock, DUNEOS_SIOCGDEFROUTE, &r) != 0) return -1;
    r.ifr_name[IF_NAMESIZE - 1] = '\0';
    strncpy(dev, r.ifr_name, devsz - 1);
    dev[devsz - 1] = '\0';
    *gw = sin_addr(&r.ifr_addr);
    return 0;
}

static int env_set_up(void *ctx, int sock, const char *name, bool up)
{
    (void)ctx;
    struct ifreq r;
    memset(&r, 0, sizeof(r));
    strncpy(r.ifr_name, name, IF_NAMESIZE - 1);
    r.ifr_flags = up ? IFF_UP : 0;
    return ioctl(sock, SIOCSIFFLAGS, &r) == 0 ? 0 : -errno;
}

static void env_out(void *ctx, const char *text)
{
    (void)ctx;
    out(text);
}

static void env_err(void *ctx, const char *text)
{
    (void)ctx;
    write(STDERR_FILENO, text, strlen(text));
}

int app_main(void)
{
    char  argbuf[128];
    char *argv[4];
    char *cwd = NULL;
    int   argc = duneos_bin_args(argbuf, sizeof(argbuf), &cwd, argv, 4);

    run_t run = { 0 };
    const ifc_env_t env = {
        .ctx           = &run,
        .sock_open     = env_sock_open,
        .sock_close    = env_sock_close,
        .iface         = env_iface,
        .iface_extra   = print_extra,
        .no_eth        = env_no_eth,
        .default_route = env_default_route,
        .out           = env_out,
        .err           = env_err,
        .set_up        = env_set_up,
    };
    ifc_cmd_t cmd;
    if (argc > 1 && argv[1][0] == '-' && argv[1][1]) {
        duneos_bin_badopt("ifconfig", argv[1][1], "usage: ifconfig [<if> [up|down]]");
        return 2;
    }
    if (ifc_parse(argc, argv, &cmd) != 0) {
        write(STDERR_FILENO, IFC_USAGE, strlen(IFC_USAGE));
        return 2;
    }
    int status = cmd.act == IFC_LIST ? ifc_run(&env, cmd.name)
                                     : ifc_run_set(&env, cmd.name, cmd.act == IFC_SET_UP);
    if (run.list) freeifaddrs(run.list);
    return status;
}
