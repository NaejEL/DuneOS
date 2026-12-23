#pragma once
#include <stdint.h>

/*
 * Shared network-interface info, transport-agnostic (WiFi STA, Ethernet, …).
 * Part of the public DuneOS SDK.
 */

typedef struct {
    char   ip[16];       /* "192.168.1.100\0" — empty string if not connected */
    char   gw[16];       /* "192.168.1.1\0"                                   */
    char   netmask[16];  /* "255.255.255.0\0"                                 */
    char   ssid[33];     /* connected AP SSID (WiFi only; empty for Ethernet) */
    int8_t rssi;         /* dBm; 0 if unknown / wired                         */
    char   mac[18];      /* "aa:bb:cc:dd:ee:ff\0"                             */
} duneos_net_info_t;

/*
 * Populate *info with the Ethernet interface's current IP configuration.
 * Returns 0 if /dev/eth0 has a valid (DHCP/static) IPv4 address, -1 otherwise.
 * Only present when CONFIG_DUNEOS_DRV_ETH=y.
 *
 * Deprecated. Linux has no equivalent: the address is getifaddrs() or SIOCGIFADDR,
 * the hardware address SIOCGIFHWADDR, the link IFF_RUNNING or SIOCETHTOOL/ETHTOOL_GLINK
 * (ADR 083 section 4: a non-Linux name needs a written reason). Kept only for apps
 * built against <duneos/eth_ioctl.h> and for boards whose eth0 is not in the interface
 * registry yet; removed, with /dev/eth0, in the first release after that move.
 */
int duneos_eth_get_info(duneos_net_info_t *info);

/*
 * Network-interface layer ABI (ADR 079). Linux numbers and layouts, so <net/if.h>,
 * <ifaddrs.h> and net-tools style code port as they are. The structs below are
 * the kernel's copies: an app's `struct ifreq` / `struct ifaddrs` / `struct
 * rtentry` (sdk/net/include/posix) are byte-for-byte the same, and
 * drivers/net/socket_abi_freeze.c freezes every size and offset.
 */
#define DUNEOS_IF_NAMESIZE   16

/* Interface flags (Linux values). IFF_UP: the interface exists in the stack;
 * IFF_RUNNING: its link has carrier. */
#define DUNEOS_IFF_UP          0x0001
#define DUNEOS_IFF_BROADCAST   0x0002
#define DUNEOS_IFF_LOOPBACK    0x0008
#define DUNEOS_IFF_RUNNING     0x0040
#define DUNEOS_IFF_MULTICAST   0x1000
/* DuneOS only: the user cleared IFF_UP (SIOCSIFFLAGS). IFF_UP alone also reads clear
 * whenever the radio is released, which is not the user's doing. */
#define DUNEOS_IFF_ADMIN_DOWN  0x2000

/* Linux request numbers, plus the private range. */
#define DUNEOS_SIOCADDRT       0x890B
#define DUNEOS_SIOCDELRT       0x890C
#define DUNEOS_SIOCGIFFLAGS    0x8913
#define DUNEOS_SIOCSIFFLAGS    0x8914
#define DUNEOS_SIOCGIFADDR     0x8915
#define DUNEOS_SIOCSIFADDR     0x8916
#define DUNEOS_SIOCGIFNETMASK  0x891B
#define DUNEOS_SIOCSIFNETMASK  0x891C
#define DUNEOS_SIOCGIFMETRIC   0x891D
#define DUNEOS_SIOCSIFMETRIC   0x891E
#define DUNEOS_SIOCGIFMTU      0x8921
#define DUNEOS_SIOCGIFHWADDR   0x8927
#define DUNEOS_SIOCETHTOOL     0x8946
#define DUNEOS_SIOCGIFINDEX    0x8933
#define DUNEOS_SIOCDEVPRIVATE  0x89F0

/* DuneOS deviations, in SIOCDEVPRIVATE..+15: the addressing method, the DHCP
 * server of an interface, and the current default route. */
#define DUNEOS_SIOCGIFMETHOD   (DUNEOS_SIOCDEVPRIVATE + 0)  /* ivalue: DUNEOS_IF_METHOD_* */
#define DUNEOS_SIOCSIFMETHOD   (DUNEOS_SIOCDEVPRIVATE + 1)
#define DUNEOS_SIOCSDHCPSTART  (DUNEOS_SIOCDEVPRIVATE + 2)  /* u.dhcps */
#define DUNEOS_SIOCSDHCPSTOP   (DUNEOS_SIOCDEVPRIVATE + 3)
#define DUNEOS_SIOCGDHCPLEASE  (DUNEOS_SIOCDEVPRIVATE + 4)  /* u.lease: mac in, ip out */
/* + 5 was the default-route read: replaced by the route table file, Linux's net/route (ADR 084). */

/* SIOCETHTOOL: ifr_data points to the command's struct. Only ETHTOOL_GLINK is answered. */
#define DUNEOS_ETHTOOL_GLINK   0x0000000a

#define DUNEOS_IF_METHOD_NONE    0
#define DUNEOS_IF_METHOD_DHCP    1
#define DUNEOS_IF_METHOD_STATIC  2

#define DUNEOS_DHCPS_ROUTER    0x1u   /* u.dhcps.flags: offer the interface as router */

#define DUNEOS_RTF_UP          0x0001
#define DUNEOS_RTF_GATEWAY     0x0002

#define DUNEOS_ARPHRD_ETHER    1

struct duneos_if_stats {
    uint32_t rx_packets;
    uint32_t tx_packets;
    uint32_t rx_bytes;
    uint32_t tx_bytes;
    uint32_t rx_errors;
    uint32_t tx_errors;
    uint32_t rx_dropped;
    uint32_t tx_dropped;
};

/* struct sockaddr_in as the app sees it (a length byte first, like lwIP's). */
struct duneos_sin {
    uint8_t  sin_len;
    uint8_t  sin_family;
    uint16_t sin_port;
    uint32_t sin_addr;
    uint8_t  sin_zero[8];
};

struct duneos_ethtool_value {
    uint32_t cmd;
    uint32_t data;
};

struct duneos_ifreq {
    char ifr_name[DUNEOS_IF_NAMESIZE];
    union {
        struct duneos_sin in;
        struct { uint8_t len, family; uint8_t data[14]; } hw;
        int16_t flags;
        int32_t ivalue;
        void *data;
        struct { uint32_t first, last, flags; } dhcps;
        struct { uint8_t mac[6]; uint8_t pad[2]; uint32_t ip; } lease;
    } u;
};

struct duneos_ifaddrs {
    struct duneos_ifaddrs *ifa_next;
    char                  *ifa_name;
    unsigned int           ifa_flags;
    struct duneos_sin     *ifa_addr;
    struct duneos_sin     *ifa_netmask;
    struct duneos_sin     *ifa_dst;
    void                  *ifa_data;   /* struct duneos_if_stats */
};

struct duneos_rtentry {
    uint32_t          rt_pad1;
    struct duneos_sin rt_dst;
    struct duneos_sin rt_gateway;
    struct duneos_sin rt_genmask;
    uint16_t          rt_flags;
    int16_t           rt_pad2;
    uint32_t          rt_pad3;
    void             *rt_pad4;
    int16_t           rt_metric;
    char             *rt_dev;
    uint32_t          rt_mtu;
    uint32_t          rt_window;
    uint16_t          rt_irtt;
};

/* Every interface, as a list an app releases with freeifaddrs. 0 or -1/errno. */
int  duneos_getifaddrs(struct duneos_ifaddrs **ifap);
void duneos_freeifaddrs(struct duneos_ifaddrs *ifa);
unsigned duneos_if_nametoindex(const char *name);
char *duneos_if_indextoname(unsigned index, char *name);
