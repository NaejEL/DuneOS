#include "ifconfig_fmt.h"

#include <stdarg.h>
#include <stdio.h>

#define IFF_UP_BIT        0x0001
#define IFF_BROADCAST_BIT 0x0002
#define IFF_LOOPBACK_BIT  0x0008
#define IFF_RUNNING_BIT   0x0040
#define IFF_MULTICAST_BIT 0x1000

static size_t put(char *out, size_t cap, size_t at, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));

static size_t put(char *out, size_t cap, size_t at, const char *fmt, ...)
{
    if (at >= cap) return at;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(out + at, cap - at, fmt, ap);
    va_end(ap);
    if (n < 0) return at;
    size_t end = at + (size_t)n;
    return end < cap ? end : cap - 1;
}

static void dotted(char buf[16], uint32_t a)
{
    snprintf(buf, 16, "%u.%u.%u.%u", (unsigned)(a & 0xff), (unsigned)((a >> 8) & 0xff),
             (unsigned)((a >> 16) & 0xff), (unsigned)((a >> 24) & 0xff));
}

size_t ifc_format_iface(char *out, size_t cap, const ifc_view_t *v)
{
    if (cap == 0) return 0;
    out[0] = '\0';

    char flags[48] = "";
    static const struct { unsigned bit; const char *name; } names[] = {
        { IFF_UP_BIT, "UP" },           { IFF_LOOPBACK_BIT, "LOOPBACK" },
        { IFF_BROADCAST_BIT, "BROADCAST" }, { IFF_RUNNING_BIT, "RUNNING" },
        { IFF_MULTICAST_BIT, "MULTICAST" },
    };
    size_t fl = 0;
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (!(v->flags & names[i].bit)) continue;
        fl += (size_t)snprintf(flags + fl, sizeof(flags) - fl, "%s%s", fl ? "," : "", names[i].name);
    }

    size_t at = put(out, cap, 0, "%s: flags=%u<%s>\r\n", v->name, v->flags, flags);
    if (v->has_addr) {
        char ip[16], mask[16];
        dotted(ip, v->ip);
        dotted(mask, v->mask);
        at = put(out, cap, at, "       inet %s  netmask %s\r\n", ip, mask);
    }
    if (v->has_mac)
        at = put(out, cap, at, "       ether %02x:%02x:%02x:%02x:%02x:%02x\r\n", v->mac[0],
                 v->mac[1], v->mac[2], v->mac[3], v->mac[4], v->mac[5]);
    at = put(out, cap, at, "       RX packets %u  bytes %u  errors %u  dropped %u\r\n",
             (unsigned)v->rx_packets, (unsigned)v->rx_bytes, (unsigned)v->rx_errors,
             (unsigned)v->rx_dropped);
    at = put(out, cap, at, "       TX packets %u  bytes %u  errors %u  dropped %u\r\n",
             (unsigned)v->tx_packets, (unsigned)v->tx_bytes, (unsigned)v->tx_errors,
             (unsigned)v->tx_dropped);
    return at;
}

size_t ifc_format_default(char *out, size_t cap, const char *dev, uint32_t gw)
{
    if (cap == 0) return 0;
    out[0] = '\0';
    if (!dev) return put(out, cap, 0, "no default route\r\n");

    char g[16];
    dotted(g, gw);
    return put(out, cap, 0, "default via %s dev %s\r\n", g, dev);
}
