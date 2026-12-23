#pragma once
/*
 * Network interfaces, Linux shapes (ADR 079): names, indexes, flags and the SIOC*
 * requests an app issues with ioctl() on any socket fd. A read needs the NET
 * permission, a write the NET_ADMIN permission. The numbers and the private
 * DuneOS requests are <duneos/net.h>'s.
 */
#include <duneos/net.h>
#include <duneos/socket.h>

#define IF_NAMESIZE  DUNEOS_IF_NAMESIZE
#define IFNAMSIZ     DUNEOS_IF_NAMESIZE

#define IFF_UP        DUNEOS_IFF_UP
#define IFF_BROADCAST DUNEOS_IFF_BROADCAST
#define IFF_LOOPBACK  DUNEOS_IFF_LOOPBACK
#define IFF_RUNNING   DUNEOS_IFF_RUNNING
#define IFF_MULTICAST DUNEOS_IFF_MULTICAST

#define SIOCADDRT      DUNEOS_SIOCADDRT
#define SIOCDELRT      DUNEOS_SIOCDELRT
#define SIOCGIFFLAGS   DUNEOS_SIOCGIFFLAGS
#define SIOCSIFFLAGS   DUNEOS_SIOCSIFFLAGS
#define SIOCGIFADDR    DUNEOS_SIOCGIFADDR
#define SIOCSIFADDR    DUNEOS_SIOCSIFADDR
#define SIOCGIFNETMASK DUNEOS_SIOCGIFNETMASK
#define SIOCSIFNETMASK DUNEOS_SIOCSIFNETMASK
#define SIOCGIFMETRIC  DUNEOS_SIOCGIFMETRIC
#define SIOCSIFMETRIC  DUNEOS_SIOCSIFMETRIC
#define SIOCGIFMTU     DUNEOS_SIOCGIFMTU
#define SIOCGIFHWADDR  DUNEOS_SIOCGIFHWADDR
#define SIOCGIFINDEX   DUNEOS_SIOCGIFINDEX
#define SIOCETHTOOL    DUNEOS_SIOCETHTOOL
#define SIOCDEVPRIVATE DUNEOS_SIOCDEVPRIVATE

struct ifreq {
    char ifr_name[IF_NAMESIZE];
    union {
        struct sockaddr ifru_addr;
        struct sockaddr ifru_dstaddr;
        struct sockaddr ifru_broadaddr;
        struct sockaddr ifru_netmask;
        struct sockaddr ifru_hwaddr;
        short           ifru_flags;
        int             ifru_ivalue;
        int             ifru_metric;
        int             ifru_mtu;
        int             ifru_ifindex;
        void           *ifru_data;
        /* DuneOS requests, SIOCSDHCPSTART and SIOCGDHCPLEASE. */
        struct { unsigned first, last, flags; } ifru_dhcps;
        struct { unsigned char mac[6]; unsigned char pad[2]; unsigned ip; } ifru_lease;
    } ifr_ifru;
};

#define ifr_addr      ifr_ifru.ifru_addr
#define ifr_dstaddr   ifr_ifru.ifru_dstaddr
#define ifr_broadaddr ifr_ifru.ifru_broadaddr
#define ifr_netmask   ifr_ifru.ifru_netmask
#define ifr_hwaddr    ifr_ifru.ifru_hwaddr
#define ifr_flags     ifr_ifru.ifru_flags
#define ifr_ifindex   ifr_ifru.ifru_ifindex
#define ifr_metric    ifr_ifru.ifru_metric
#define ifr_mtu       ifr_ifru.ifru_mtu
#define ifr_data      ifr_ifru.ifru_data
#define ifr_dhcps     ifr_ifru.ifru_dhcps
#define ifr_lease     ifr_ifru.ifru_lease

unsigned if_nametoindex(const char *ifname);
char    *if_indextoname(unsigned ifindex, char *ifname);
