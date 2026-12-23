/*
 * The userspace face of the network-interface layer (ADR 079): the Linux SIOC*
 * interface ioctls an app issues on any socket fd, getifaddrs and the index
 * calls. Pure registry code, no lwIP: it is host-tested against fake links.
 *
 * Permissions: a read needs DUNEOS_PERM_NET, every write needs
 * DUNEOS_PERM_NET_ADMIN, both judged at call time on the calling app.
 */

#include "duneos/netdev.h"

#include "duneos/abi.h"
#include "duneos/hal_lwip.h"
#include "duneos/klog.h"
#include "duneos/net_stack.h"
#include "duneos/osal.h"
#include "duneos/supervisor.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define AF_INET_VALUE  2
#define MASK_24        0x00FFFFFFu   /* 255.255.255.0 as lwIP stores it */

/* The requests that need DUNEOS_PERM_NET_ADMIN: every write, and the DHCP server's
 * lease read, which is part of the server's own interface. */
static bool is_write(int cmd)
{
    switch (cmd) {
    case DUNEOS_SIOCGDHCPLEASE:
    case DUNEOS_SIOCSIFFLAGS:
    case DUNEOS_SIOCSIFADDR:
    case DUNEOS_SIOCSIFNETMASK:
    case DUNEOS_SIOCSIFMETRIC:
    case DUNEOS_SIOCADDRT:
    case DUNEOS_SIOCDELRT:
    case DUNEOS_SIOCSIFMETHOD:
    case DUNEOS_SIOCSDHCPSTART:
    case DUNEOS_SIOCSDHCPSTOP:
        return true;
    default:
        return false;
    }
}

bool netdev_ioctl_claims(int cmd)
{
    switch (cmd) {
    case DUNEOS_SIOCADDRT:
    case DUNEOS_SIOCDELRT:
    case DUNEOS_SIOCGIFFLAGS:
    case DUNEOS_SIOCSIFFLAGS:
    case DUNEOS_SIOCGIFADDR:
    case DUNEOS_SIOCSIFADDR:
    case DUNEOS_SIOCGIFNETMASK:
    case DUNEOS_SIOCSIFNETMASK:
    case DUNEOS_SIOCGIFMETRIC:
    case DUNEOS_SIOCSIFMETRIC:
    case DUNEOS_SIOCGIFMTU:
    case DUNEOS_SIOCGIFHWADDR:
    case DUNEOS_SIOCETHTOOL:
    case DUNEOS_SIOCGIFINDEX:
    case DUNEOS_SIOCGIFMETHOD:
    case DUNEOS_SIOCSIFMETHOD:
    case DUNEOS_SIOCSDHCPSTART:
    case DUNEOS_SIOCSDHCPSTOP:
    case DUNEOS_SIOCGDHCPLEASE:
    case DUNEOS_SIOCGDEFROUTE:
        return true;
    default:
        return false;
    }
}

static void put_in(struct duneos_sin *sin, uint32_t addr)
{
    memset(sin, 0, sizeof(*sin));
    sin->sin_len    = sizeof(*sin);
    sin->sin_family = AF_INET_VALUE;
    sin->sin_addr   = addr;
}

/* The request's interface name, bounded: the array is the app's. */
static int find_named(const struct duneos_ifreq *r)
{
    char name[DUNEOS_IF_NAMESIZE];
    memcpy(name, r->ifr_name, sizeof(name));
    name[sizeof(name) - 1] = '\0';
    return netdev_find(name);
}

/* An app's NUL-terminated name, read one checked byte at a time: a short name ending at
 * the edge of the app's memory is valid, and nothing past the last checked byte is read.
 * 0, -EFAULT for a byte outside the app's bounds, -ENAMETOOLONG without a NUL in range. */
static int copy_user_name(const char *src, char out[DUNEOS_IF_NAMESIZE])
{
    for (size_t i = 0; i < DUNEOS_IF_NAMESIZE; i++) {
        if (!duneos_supervisor_check_user_ptr(src + i, sizeof(char))) return -EFAULT;
        out[i] = src[i];
        if (out[i] == '\0') return 0;
    }
    return -ENAMETOOLONG;
}

static int route_iface(const struct duneos_rtentry *rt, uint32_t gw)
{
    if (rt->rt_dev) {
        char name[DUNEOS_IF_NAMESIZE];
        int rc = copy_user_name(rt->rt_dev, name);
        if (rc == -ENAMETOOLONG) return -ENODEV;
        if (rc != 0) return rc;
        return netdev_find(name);
    }
    for (int i = 0; i < netdev_count(); i++) {
        netdev_info_t in;
        if (netdev_info(i, &in) == 0 && in.ip && (gw & in.mask) == (in.ip & in.mask))
            return i;
    }
    return -ENETUNREACH;
}

static int route_ioctl(int cmd, struct duneos_rtentry *rt)
{
    if (rt->rt_dst.sin_addr != 0 || rt->rt_genmask.sin_addr != 0) return -ENOTSUP;
    uint32_t gw = rt->rt_gateway.sin_addr;

    if (cmd == DUNEOS_SIOCADDRT) {
        if (gw == 0) return -EINVAL;
        int h = route_iface(rt, gw);
        if (h < 0) return h;
        netdev_info_t in;
        if (netdev_info(h, &in) != 0) return -ENODEV;
        if (!in.ip || (gw & in.mask) != (in.ip & in.mask)) return -ENETUNREACH;
        return netdev_set_gateway(h, gw);
    }

    int h = -ENODEV;
    if (rt->rt_dev) {
        h = route_iface(rt, gw);
        netdev_info_t in;
        if (h >= 0 && (netdev_info(h, &in) != 0 || !in.gw_admin || (gw != 0 && in.gw_admin != gw)))
            return -ESRCH;
    } else {
        for (int i = 0; i < netdev_count(); i++) {
            netdev_info_t in;
            if (netdev_info(i, &in) == 0 && in.gw_admin && (gw == 0 || in.gw_admin == gw)) {
                h = i;
                break;
            }
        }
    }
    if (h < 0) return h == -ENODEV ? -ESRCH : h;
    return netdev_set_gateway(h, 0);
}

int netdev_ioctl(int cmd, void *arg)
{
    if (!netdev_ioctl_claims(cmd)) return -ENOTTY;
    bool write = is_write(cmd);
    int rc = duneos_supervisor_perm_permit(write ? DUNEOS_PERM_NET_ADMIN : DUNEOS_PERM_NET,
                                           write ? "interface ioctl (write)" : "interface ioctl");
    if (rc != 0) return rc;
    if (!arg) return -EFAULT;

    if (cmd == DUNEOS_SIOCADDRT || cmd == DUNEOS_SIOCDELRT) return route_ioctl(cmd, arg);

    struct duneos_ifreq *r = arg;
    if (cmd == DUNEOS_SIOCGDEFROUTE) {
        uint32_t gw = 0;
        int d = netdev_default(&gw);
        if (d < 0) return -ENETUNREACH;
        netdev_info_t in;
        if (netdev_info(d, &in) != 0) return -ENODEV;
        memset(r->ifr_name, 0, sizeof(r->ifr_name));
        memcpy(r->ifr_name, in.name, sizeof(r->ifr_name));
        put_in(&r->u.in, gw);
        return 0;
    }

    int h = find_named(r);
    if (h < 0) return -ENODEV;
    netdev_info_t in;
    if (netdev_info(h, &in) != 0) return -ENODEV;

    switch (cmd) {
    case DUNEOS_SIOCGIFFLAGS:
        r->u.flags = (int16_t)in.flags;
        return 0;
    case DUNEOS_SIOCGIFADDR:
        if (!in.ip) return -EADDRNOTAVAIL;
        put_in(&r->u.in, in.ip);
        return 0;
    case DUNEOS_SIOCGIFNETMASK:
        if (!in.ip) return -EADDRNOTAVAIL;
        put_in(&r->u.in, in.mask);
        return 0;
    case DUNEOS_SIOCGIFMTU:
        r->u.ivalue = in.mtu;
        return 0;
    case DUNEOS_SIOCGIFINDEX:
        r->u.ivalue = in.index;
        return 0;
    case DUNEOS_SIOCGIFMETRIC:
        r->u.ivalue = (int32_t)in.metric;
        return 0;
    case DUNEOS_SIOCGIFHWADDR:
        memset(&r->u, 0, sizeof(r->u));
        r->u.hw.len    = sizeof(r->u);
        r->u.hw.family = DUNEOS_ARPHRD_ETHER;
        memcpy(r->u.hw.data, in.mac, sizeof(in.mac));
        return 0;
    case DUNEOS_SIOCGIFMETHOD:
        r->u.ivalue = (int32_t)in.method;
        return 0;
    case DUNEOS_SIOCETHTOOL: {
        /* ifr_data is an app pointer: it is checked before the kernel reads or writes it. */
        struct duneos_ethtool_value *ev = r->u.data;
        if (!ev || !duneos_supervisor_check_app_writable_ptr(ev, sizeof(*ev))) return -EFAULT;
        if (ev->cmd != DUNEOS_ETHTOOL_GLINK) return -EOPNOTSUPP;
        ev->data = in.carrier ? 1u : 0u;
        return 0;
    }
    case DUNEOS_SIOCGDHCPLEASE: {
        uint32_t ip = 0;
        uint8_t mac[6];
        memcpy(mac, r->u.lease.mac, sizeof(mac));
        rc = netdev_dhcps_lease(h, mac, &ip);
        if (rc == 0) r->u.lease.ip = ip;
        return rc;
    }

    case DUNEOS_SIOCSIFFLAGS:
        return netdev_set_admin(h, (r->u.flags & DUNEOS_IFF_UP) != 0);
    case DUNEOS_SIOCSIFADDR:
        if (r->u.in.sin_family != AF_INET_VALUE) return -EAFNOSUPPORT;
        return netdev_set_addr(h, r->u.in.sin_addr, in.mask ? in.mask : MASK_24);
    case DUNEOS_SIOCSIFNETMASK:
        if (r->u.in.sin_family != AF_INET_VALUE) return -EAFNOSUPPORT;
        if (!in.ip) return -EADDRNOTAVAIL;
        return netdev_set_addr(h, in.ip, r->u.in.sin_addr);
    case DUNEOS_SIOCSIFMETRIC:
        if (r->u.ivalue < 0) return -EINVAL;
        return netdev_set_metric(h, (uint32_t)r->u.ivalue);
    case DUNEOS_SIOCSIFMETHOD:
        return netdev_set_method(h, (netdev_method_t)r->u.ivalue);
    case DUNEOS_SIOCSDHCPSTART:
        return netdev_dhcps_start(h, r->u.dhcps.first, r->u.dhcps.last,
                                  (r->u.dhcps.flags & DUNEOS_DHCPS_ROUTER) != 0);
    case DUNEOS_SIOCSDHCPSTOP:
        return netdev_dhcps_stop(h);
    default:
        return -ENOTTY;
    }
}

/* ------------------------------------------------------------------ */
/* getifaddrs                                                          */
/* ------------------------------------------------------------------ */

/*
 * A list is one allocation (entries, addresses, statistics and names side by
 * side), so freeifaddrs is one free of the head. It is the kernel's heap, so a
 * killed app would leak it: the list is remembered with its task until
 * freeifaddrs, and netdev_task_reap releases what is left. The table is fixed:
 * when it is full the call fails with ENOMEM and no list leaves untracked.
 */
#define IFADDRS_MAX 8

static struct {
    const void            *owner;
    struct duneos_ifaddrs *list;
} s_lists[IFADDRS_MAX];
static osal_spinlock_t s_lists_lock = OSAL_SPINLOCK_INIT;

static bool list_track(const void *owner, struct duneos_ifaddrs *list)
{
    bool ok = false;
    osal_critical_enter(&s_lists_lock);
    for (int i = 0; i < IFADDRS_MAX && !ok; i++) {
        if (s_lists[i].list) continue;
        s_lists[i].owner = owner;
        s_lists[i].list  = list;
        ok = true;
    }
    osal_critical_exit(&s_lists_lock);
    return ok;
}

static bool list_untrack(const struct duneos_ifaddrs *list)
{
    bool found = false;
    osal_critical_enter(&s_lists_lock);
    for (int i = 0; i < IFADDRS_MAX && !found; i++) {
        if (s_lists[i].list != list) continue;
        s_lists[i].list = NULL;
        found = true;
    }
    osal_critical_exit(&s_lists_lock);
    return found;
}

int duneos_getifaddrs(struct duneos_ifaddrs **ifap)
{
    if (!ifap || !duneos_supervisor_check_app_writable_ptr(ifap, sizeof(*ifap))) {
        errno = EFAULT;
        return -1;
    }
    *ifap = NULL;

    int n = netdev_count();
    if (n == 0) return 0;

    const size_t per = sizeof(struct duneos_ifaddrs) + 2 * sizeof(struct duneos_sin) +
                       sizeof(struct duneos_if_stats) + DUNEOS_IF_NAMESIZE;
    uint8_t *blk = calloc((size_t)n, per);
    if (!blk) {
        errno = ENOMEM;
        return -1;
    }
    struct duneos_ifaddrs *ent   = (struct duneos_ifaddrs *)blk;
    struct duneos_sin     *addr  = (struct duneos_sin *)(ent + n);
    struct duneos_sin     *mask  = addr + n;
    struct duneos_if_stats *st   = (struct duneos_if_stats *)(mask + n);
    char                  *names = (char *)(st + n);

    int used = 0;
    for (int i = 0; i < n; i++) {
        netdev_info_t in;
        if (netdev_info(i, &in) != 0) continue;
        struct duneos_ifaddrs *e = &ent[used];
        memcpy(&names[used * DUNEOS_IF_NAMESIZE], in.name, DUNEOS_IF_NAMESIZE);
        e->ifa_name  = &names[used * DUNEOS_IF_NAMESIZE];
        e->ifa_flags = in.flags;
        if (in.ip) {
            put_in(&addr[used], in.ip);
            put_in(&mask[used], in.mask);
            e->ifa_addr    = &addr[used];
            e->ifa_netmask = &mask[used];
        }
        st[used]    = in.stats;
        e->ifa_data = &st[used];
        if (used > 0) ent[used - 1].ifa_next = e;
        used++;
    }
    if (used == 0) {
        free(blk);
        return 0;
    }
    if (!list_track(osal_task_current(), ent)) {
        free(blk);
        errno = ENOMEM;
        return -1;
    }
    *ifap = ent;
    return 0;
}

void duneos_freeifaddrs(struct duneos_ifaddrs *ifa)
{
    if (ifa && list_untrack(ifa)) free(ifa);
}

int netdev_task_reap(const void *task)
{
    int freed = 0;
    for (int i = 0; i < IFADDRS_MAX; i++) {
        struct duneos_ifaddrs *list = NULL;
        osal_critical_enter(&s_lists_lock);
        if (s_lists[i].list && s_lists[i].owner == task) {
            list = s_lists[i].list;
            s_lists[i].list = NULL;
        }
        osal_critical_exit(&s_lists_lock);
        if (list) {
            free(list);
            freed++;
        }
    }
    return freed + netdev_call_task_reap(task) + hal_lwip_task_reap(task);
}

unsigned duneos_if_nametoindex(const char *name)
{
    char local[DUNEOS_IF_NAMESIZE];
    if (!name || copy_user_name(name, local) != 0) return 0;
    int h = netdev_find(local);
    return h < 0 ? 0 : (unsigned)(h + 1);
}

char *duneos_if_indextoname(unsigned index, char *name)
{
    if (!name || !duneos_supervisor_check_app_writable_ptr(name, DUNEOS_IF_NAMESIZE)) {
        errno = EFAULT;
        return NULL;
    }
    netdev_info_t in;
    int h = netdev_by_index((int)index);
    if (h < 0 || netdev_info(h, &in) != 0) {
        errno = ENXIO;
        return NULL;
    }
    memcpy(name, in.name, DUNEOS_IF_NAMESIZE);
    return name;
}
