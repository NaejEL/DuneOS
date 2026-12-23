#include "ifconfig_fmt.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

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

static void ifc_diag(const ifc_env_t *e, const char *text)
{
    (e->err ? e->err : e->out)(e->ctx, text);
}

size_t ifc_format_legacy_eth(char *out, size_t cap, const ifc_legacy_eth_t *l)
{
    if (cap == 0) return 0;
    out[0] = '\0';
    size_t at = 0;
    if (l->has_info) {
        at = put(out, cap, at, "eth0:  inet %s  netmask %s  gateway %s\r\n", l->ip, l->netmask, l->gw);
        at = put(out, cap, at, "       ether %s\r\n", l->mac);
    } else if (l->up) {
        at = put(out, cap, at, "eth0:  link up, no IP yet (DHCP pending)\r\n");
    } else {
        at = put(out, cap, at, "eth0:  no link\r\n");
    }
    if (l->up)
        at = put(out, cap, at, "       link: up, %lu Mbps %s-duplex\r\n",
                 (unsigned long)l->speed_mbps, l->full_duplex ? "full" : "half");
    return at;
}

int ifc_run(const ifc_env_t *e, const char *only)
{
    const int sock = e->sock_open(e->ctx);
    bool shown = false, eth_listed = false;
    char buf[400];
    ifc_view_t v;

    for (int i = 0; e->iface(e->ctx, i, sock, &v); i++) {
        if (strncmp(v.name, "eth", 3) == 0) eth_listed = true;
        if (only && strcmp(only, v.name) != 0) continue;
        ifc_format_iface(buf, sizeof(buf), &v);
        e->out(e->ctx, buf);
        if (e->iface_extra) e->iface_extra(e->ctx, &v);
        shown = true;
    }

    if (only && !shown) {
        snprintf(buf, sizeof(buf), "ifconfig: %s: no such interface\r\n", only);
        ifc_diag(e, buf);
    } else if (!only) {
        if (!eth_listed && e->no_eth) e->no_eth(e->ctx);
        char dev[16];
        uint32_t gw = 0;
        const bool have = sock >= 0 && e->default_route(e->ctx, sock, dev, sizeof(dev), &gw) == 0;
        ifc_format_default(buf, sizeof(buf), have ? dev : NULL, gw);
        e->out(e->ctx, buf);
    }

    if (sock >= 0) e->sock_close(e->ctx, sock);
    return 0;
}

int ifc_parse(int argc, char *const argv[], ifc_cmd_t *out)
{
    out->act  = IFC_LIST;
    out->name = NULL;
    if (argc <= 1) return 0;
    out->name = argv[1];
    if (argc == 2) return 0;
    if (argc != 3) return 2;
    if (strcmp(argv[2], "up") == 0) out->act = IFC_SET_UP;
    else if (strcmp(argv[2], "down") == 0) out->act = IFC_SET_DOWN;
    else return 2;
    return 0;
}

static const char *errno_name(int e)
{
    switch (e) {
    case 1:   return "operation not permitted";
    case 19:  return "no such device";
    case 95:  return "not supported";
    default:  return "refused";
    }
}

int ifc_run_set(const ifc_env_t *e, const char *name, bool up)
{
    const int sock = e->sock_open(e->ctx);
    bool found = false;
    ifc_view_t v;
    for (int i = 0; sock >= 0 && e->iface(e->ctx, i, sock, &v); i++)
        if (strcmp(name, v.name) == 0) found = true;

    char buf[160];
    int status = 0;
    if (!found) {
        snprintf(buf, sizeof(buf), "ifconfig: %s: no such interface\r\n", name);
        ifc_diag(e, buf);
        status = 1;
    } else {
        int rc = e->set_up ? e->set_up(e->ctx, sock, name, up) : -95;
        if (rc != 0) {
            snprintf(buf, sizeof(buf), "ifconfig: %s: %s\r\n", name, errno_name(-rc));
            ifc_diag(e, buf);
            status = 1;
        }
    }
    if (sock >= 0) e->sock_close(e->ctx, sock);
    return status;
}
