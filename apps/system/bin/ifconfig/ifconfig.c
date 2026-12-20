/*
 * ifconfig — the network interfaces, as the kernel's registry lists them.
 *
 *   ifconfig          every interface, then the default route
 *   ifconfig <name>   one interface
 *
 * Reads only (permission NET): getifaddrs for the list and the counters,
 * SIOCGIFHWADDR for the MAC, the private default-route read for the last line.
 * Changing an interface is a job for a daemon holding NET_ADMIN.
 */

#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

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

static void print_iface(const ifc_view_t *v)
{
    char buf[400];
    ifc_format_iface(buf, sizeof(buf), v);
    out(buf);

    if (strcmp(v->name, "wlan0") != 0) return;
    duneos_net_info_t info;
    if (duneos_wifi_get_info(&info) == 0)
        outf("       ssid: %s  signal: %d dBm\r\n", info.ssid, (int)info.rssi);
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

static void print_default(int sock)
{
    char buf[96];
    struct ifreq r;
    memset(&r, 0, sizeof(r));
    if (sock >= 0 && ioctl(sock, DUNEOS_SIOCGDEFROUTE, &r) == 0) {
        r.ifr_name[IF_NAMESIZE - 1] = '\0';
        ifc_format_default(buf, sizeof(buf), r.ifr_name, sin_addr(&r.ifr_addr));
    } else {
        ifc_format_default(buf, sizeof(buf), NULL, 0);
    }
    out(buf);
}

void app_main(void)
{
    char  argbuf[128];
    char *argv[4];
    char *cwd = NULL;
    int   argc = duneos_bin_args(argbuf, sizeof(argbuf), &cwd, argv, 4);
    const char *only = argc >= 2 ? argv[1] : NULL;

    int sock = socket(AF_INET, SOCK_DGRAM, 0);

    struct ifaddrs *list = NULL;
    if (getifaddrs(&list) != 0) list = NULL;

    bool shown = false, eth_listed = false;
    for (const struct ifaddrs *ifa = list; ifa; ifa = ifa->ifa_next) {
        if (strncmp(ifa->ifa_name, "eth", 3) == 0) eth_listed = true;
        if (only && strcmp(only, ifa->ifa_name) != 0) continue;

        ifc_view_t v;
        fill_view(&v, ifa, sock);
        print_iface(&v);
        if (strncmp(ifa->ifa_name, "eth", 3) == 0) print_link(ifa->ifa_name);
        shown = true;
    }

    if (only && !shown) {
        outf("ifconfig: %s: no such interface\r\n", only);
    } else if (!only) {
        if (!eth_listed) print_link(NULL);
        print_default(sock);
    }

    if (list) freeifaddrs(list);
    if (sock >= 0) close(sock);
}
