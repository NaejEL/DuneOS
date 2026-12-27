#pragma once

/*
 * The network-interface layer (NET-CORE-01, ADR 079). Kernel-internal.
 *
 * A link driver (WiFi station, WiFi soft-AP, later Ethernet, PPP, USB) registers
 * one named interface and feeds frames into netdev_rx(); the registry owns what
 * does not depend on the link: the lwIP netif and its life cycle, the index, the
 * flags, the IPv4 address, netmask, gateway and metric, the addressing method
 * (none, DHCP client, static), a DHCP server per interface, the default route and
 * the statistics. Policy (which network to join, what address to use) is
 * userspace's, through the SIOC* calls of netdev_ioctl.c.
 *
 * Every request to lwIP's TCP/IP thread goes through netdev_call(): the request
 * block and its completion belong to this layer, never to the caller's stack, and
 * the caller's wait is bounded, so a caller the supervisor deletes cannot leave
 * the TCP/IP thread writing into a freed stack.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/net.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NETDEV_MAX        4
#define NETDEV_NAME_MAX   DUNEOS_IF_NAMESIZE

/* How long a caller waits for the TCP/IP thread to finish a request, and how
 * long for the single request slot while another request is pending. */
#ifndef NETDEV_CALL_TIMEOUT_MS
#define NETDEV_CALL_TIMEOUT_MS   5000
#endif
#ifndef NETDEV_SLOT_WAIT_MS
#define NETDEV_SLOT_WAIT_MS      250
#endif

/* How long the removal of a transient interface waits for a frame already on its
 * way into the stack to finish its hand-off (a few instructions in practice). */
#ifndef NETDEV_FRAME_DRAIN_MS
#define NETDEV_FRAME_DRAIN_MS       20
#endif

typedef enum {
    NETDEV_LOOPBACK = 0,
    NETDEV_ETHERNET,
    NETDEV_WIFI_STA,
    NETDEV_WIFI_AP,
    NETDEV_PPP,
    NETDEV_USB,
} netdev_type_t;

typedef enum {
    NETDEV_ADDR_NONE   = DUNEOS_IF_METHOD_NONE,
    NETDEV_ADDR_DHCP   = DUNEOS_IF_METHOD_DHCP,
    NETDEV_ADDR_STATIC = DUNEOS_IF_METHOD_STATIC,
} netdev_method_t;

/* The lwIP interface exists only while the link has carrier (the soft-AP). The
 * address, method and DHCP server configuration outlive it. */
#define NETDEV_F_TRANSIENT   0x1u

typedef struct {
    const char     *name;      /* "wlan0", "ap0", "eth0" */
    netdev_type_t   type;
    uint8_t         mac[6];
    uint16_t        mtu;
    unsigned        flags;     /* NETDEV_F_* */
    netdev_method_t method;    /* the kernel default, before any daemon acts */
    uint32_t        metric;
    /* 0 or -errno. Called on lwIP's TCP/IP thread: it must not block. */
    int           (*tx)(void *ctx, const uint8_t *frame, size_t len);
    void           *ctx;
} netdev_desc_t;

typedef struct {
    char            name[NETDEV_NAME_MAX];
    netdev_type_t   type;
    int             index;     /* 1-based, stable */
    unsigned        flags;     /* DUNEOS_IFF_* */
    uint8_t         mac[6];
    uint16_t        mtu;
    uint32_t        ip, mask, gw;   /* network byte order, 0 when unset */
    uint32_t        gw_admin;       /* the administrator's gateway alone: what SIOCDELRT deletes */
    uint32_t        metric;
    netdev_method_t method;
    bool            carrier;
    bool            dhcps;          /* a DHCP server is configured */
    struct duneos_if_stats stats;
} netdev_info_t;

/*
 * Start lwIP once, for whichever link driver comes first. 0 or -errno. After it
 * duneos_net_stack_up() is true.
 */
int netdev_stack_start(void);

/* The handle of the new interface (>= 0), or -ENOSPC, -EEXIST, -EINVAL. */
int netdev_register(const netdev_desc_t *d);

/* Lists lwIP's own loopback interface as "lo" when the stack has one: read-only
 * (every setter, rx and carrier answer -EOPNOTSUPP). Called by netdev_stack_start.
 * The handle, -ENODEV with no loopback netif, -EEXIST, -ENOSPC. */
int netdev_loopback_register(void);

/* A frame from the link, into the stack. 0, -ENETDOWN with no lwIP interface
 * (the frame is dropped and counted in rx_dropped, also when the interface is
 * removed while the call runs), -ENOMEM when no buffer is free. Counts rx
 * statistics. A frame accepted is handed to the TCP/IP thread; one still queued
 * when the interface is removed is processed there against a netif that is down. */
int netdev_rx(int h, const uint8_t *frame, size_t len);

/* The same for a frame in two parts (tail_len may be 0), into a buffer of the frame's size: the
 * pool's buffers are 1494 bytes each on the heap whatever the frame, and a full Ethernet frame
 * takes two of them. */
int netdev_rx_split(int h, const uint8_t *head, size_t head_len, const uint8_t *tail, size_t tail_len);

/* The link lost n frames before they reached netdev_rx: rx_dropped. */
void netdev_rx_lost(int h, uint32_t n);

/* The link gained or lost carrier. Applies the addressing method (starts or
 * stops the DHCP client), the DHCP server and the default route. 0 or -errno. */
int netdev_set_carrier(int h, bool up);

/* The lwIP netif of h, for a driver that watches stack events (the station's
 * connect result). NULL for a bad handle. */
struct netif;
struct netif *netdev_netif(int h);

/* The link driver's reaction to an administrative state change of h (SIOCSIFFLAGS
 * without or with IFF_UP): it runs before the registry records it, and its error
 * is the call's. Without one the interface is not administrable (-EOPNOTSUPP). */
int netdev_set_admin_hook(int h, int (*cb)(void *ctx, bool up), void *ctx);

/* 0 or -errno: -EPERM for lwIP's loopback, -EOPNOTSUPP with no hook. While down the
 * interface has no lwIP netif and reports no DUNEOS_IFF_UP. */
int netdev_set_admin(int h, bool up);

/* The link driver took its radio away (false) or brought it back (true): the lwIP
 * netif of a non-transient interface goes with it, the registry entry stays. */
int netdev_set_attached(int h, bool attached);

int  netdev_find(const char *name);              /* handle or -ENODEV */
int  netdev_by_index(int index);                 /* handle or -ENODEV */
int  netdev_count(void);
int  netdev_info(int h, netdev_info_t *out);     /* 0 or -ENODEV */

/* Address, netmask: -EADDRINUSE when the subnet overlaps another interface's,
 * -EINVAL for a mask that is not a prefix. Sets the method to static. */
int  netdev_set_addr(int h, uint32_t ip, uint32_t mask);
/* The administrator's gateway, whatever the method: on a DHCP interface it wins
 * over the lease's router and survives renewals until it is set to 0, and it is
 * dropped when the address stops containing it. */
int  netdev_set_gateway(int h, uint32_t gw);
int  netdev_set_metric(int h, uint32_t metric);
int  netdev_set_method(int h, netdev_method_t m);

/* One DHCP server per interface: pool first..last, inside the interface's
 * subnet and not its own, network or broadcast address (-EINVAL); -EBUSY when
 * one is configured. It serves while the link has carrier; the configuration
 * survives carrier loss. */
int  netdev_dhcps_start(int h, uint32_t first, uint32_t last, bool router);
int  netdev_dhcps_stop(int h);
/* -ENODEV for an unknown handle, -EINVAL for a NULL mac or ip, -ENOENT. */
int  netdev_dhcps_lease(int h, const uint8_t mac[6], uint32_t *ip);

/* The default route: the lowest-metric interface with carrier, an address and a
 * gateway (ties: first registered). Its handle, or -ENOENT. */
int  netdev_default(uint32_t *gw);

/* Returns 0 as soon as a default route exists, -1 at once with no interface
 * registered or when timeout_ms (0 = forever) expires. */
int  duneos_netif_wait_ip(uint32_t timeout_ms);

/*
 * Run `fn(arg)` on lwIP's TCP/IP thread and wait for it, bounded. `arg` must
 * outlive the call (it is static or heap, never the caller's stack). 0,
 * -EBUSY when an earlier request is still pending, -ETIMEDOUT when the wait
 * expires (the request stays queued and completes by itself), -ENOMEM.
 */
int  netdev_call(void (*fn)(void *arg), void *arg);

/* Releases the request slot when `task` claimed it and never posted it (it was
 * deleted in between). 1 when it did. netdev_task_reap() calls it. */
int  netdev_call_task_reap(const void *task);

/* The ioctl entry of the socket bridge (netdev_ioctl.c). */
bool netdev_ioctl_claims(int cmd);
/* 0, or -errno (EPERM without DUNEOS_PERM_NET_ADMIN on a write, ENODEV for an
 * unknown interface name). `arg` points to the request's struct, already
 * validated by the caller. */
int  netdev_ioctl(int cmd, void *arg);
/* Releases the getifaddrs lists `task` never freed and the request slots it left
 * claimed (here and in the DHCP-server seam). Returns how many. */
int  netdev_task_reap(const void *task);

#ifdef __cplusplus
}
#endif
