/*
 * The layouts an app sees (sdk/net/include/posix: <net/if.h>, <ifaddrs.h>, <net/route.h>) are
 * the kernel's (<duneos/net.h>): every size and every offset the interface calls use, compared
 * pair by pair at compile time, so a header that drifts fails the build instead of corrupting
 * the argument of an ioctl on a board. The ILP32 numbers are the ones ADR 079 records and
 * socket_abi_freeze.c freezes against the real lwIP.
 */
#include <stddef.h>
#include <stdio.h>

#include <ifaddrs.h>
#include <linux/ethtool.h>
#include <linux/sockios.h>
#include <net/if.h>
#include <net/route.h>

#include "duneos/net.h"

#define SAME(what, a, b) _Static_assert((a) == (b), what)

/* struct ifreq */
SAME("sizeof ifreq", sizeof(struct ifreq), sizeof(struct duneos_ifreq));
SAME("IF_NAMESIZE", IF_NAMESIZE, DUNEOS_IF_NAMESIZE);
SAME("ifr_name offset", offsetof(struct ifreq, ifr_name), offsetof(struct duneos_ifreq, ifr_name));
SAME("ifr_name size", sizeof(((struct ifreq *)0)->ifr_name), sizeof(((struct duneos_ifreq *)0)->ifr_name));
SAME("ifr_ifru offset", offsetof(struct ifreq, ifr_ifru), offsetof(struct duneos_ifreq, u));
SAME("ifr_ifru size", sizeof(((struct ifreq *)0)->ifr_ifru), sizeof(((struct duneos_ifreq *)0)->u));
SAME("sockaddr size", sizeof(struct sockaddr), sizeof(struct duneos_sin));
SAME("sa_family offset", offsetof(struct sockaddr, sa_family), offsetof(struct duneos_sin, sin_family));
SAME("ifr_flags", sizeof(((struct ifreq *)0)->ifr_flags), sizeof(int16_t));
SAME("ifr_ifindex", sizeof(((struct ifreq *)0)->ifr_ifindex), sizeof(int32_t));
SAME("ifr_dhcps first", offsetof(struct ifreq, ifr_ifru.ifru_dhcps.first),
     offsetof(struct duneos_ifreq, u.dhcps.first));
SAME("ifr_dhcps last", offsetof(struct ifreq, ifr_ifru.ifru_dhcps.last),
     offsetof(struct duneos_ifreq, u.dhcps.last));
SAME("ifr_dhcps flags", offsetof(struct ifreq, ifr_ifru.ifru_dhcps.flags),
     offsetof(struct duneos_ifreq, u.dhcps.flags));
SAME("ifr_lease mac", offsetof(struct ifreq, ifr_ifru.ifru_lease.mac),
     offsetof(struct duneos_ifreq, u.lease.mac));
SAME("ifr_lease ip", offsetof(struct ifreq, ifr_ifru.ifru_lease.ip),
     offsetof(struct duneos_ifreq, u.lease.ip));
SAME("ifr_data offset", offsetof(struct ifreq, ifr_ifru.ifru_data), offsetof(struct duneos_ifreq, u.data));
SAME("ifr_data offset 16", offsetof(struct ifreq, ifr_data), 16);
SAME("ifr_data size", sizeof(((struct ifreq *)0)->ifr_data), sizeof(void *));

/* SIOCETHTOOL and struct ethtool_value */
SAME("SIOCETHTOOL", SIOCETHTOOL, 0x8946);
SAME("SIOCETHTOOL kernel", SIOCETHTOOL, DUNEOS_SIOCETHTOOL);
SAME("ETHTOOL_GLINK", ETHTOOL_GLINK, 0x0000000a);
SAME("ETHTOOL_GLINK kernel", ETHTOOL_GLINK, DUNEOS_ETHTOOL_GLINK);
SAME("sizeof ethtool_value", sizeof(struct ethtool_value), 8);
SAME("ethtool_value size kernel", sizeof(struct ethtool_value), sizeof(struct duneos_ethtool_value));
SAME("ethtool_value.cmd", offsetof(struct ethtool_value, cmd), 0);
SAME("ethtool_value.cmd kernel", offsetof(struct ethtool_value, cmd), offsetof(struct duneos_ethtool_value, cmd));
SAME("ethtool_value.data", offsetof(struct ethtool_value, data), 4);
SAME("ethtool_value.data kernel", offsetof(struct ethtool_value, data), offsetof(struct duneos_ethtool_value, data));

/* struct ifaddrs */
SAME("sizeof ifaddrs", sizeof(struct ifaddrs), sizeof(struct duneos_ifaddrs));
SAME("ifa_next", offsetof(struct ifaddrs, ifa_next), offsetof(struct duneos_ifaddrs, ifa_next));
SAME("ifa_name", offsetof(struct ifaddrs, ifa_name), offsetof(struct duneos_ifaddrs, ifa_name));
SAME("ifa_flags", offsetof(struct ifaddrs, ifa_flags), offsetof(struct duneos_ifaddrs, ifa_flags));
SAME("ifa_flags size", sizeof(((struct ifaddrs *)0)->ifa_flags),
     sizeof(((struct duneos_ifaddrs *)0)->ifa_flags));
SAME("ifa_addr", offsetof(struct ifaddrs, ifa_addr), offsetof(struct duneos_ifaddrs, ifa_addr));
SAME("ifa_netmask", offsetof(struct ifaddrs, ifa_netmask), offsetof(struct duneos_ifaddrs, ifa_netmask));
SAME("ifa_dstaddr", offsetof(struct ifaddrs, ifa_ifu), offsetof(struct duneos_ifaddrs, ifa_dst));
SAME("ifa_data", offsetof(struct ifaddrs, ifa_data), offsetof(struct duneos_ifaddrs, ifa_data));

/* struct rtentry */
SAME("sizeof rtentry", sizeof(struct rtentry), sizeof(struct duneos_rtentry));
SAME("rt_pad1", offsetof(struct rtentry, rt_pad1), offsetof(struct duneos_rtentry, rt_pad1));
SAME("rt_dst", offsetof(struct rtentry, rt_dst), offsetof(struct duneos_rtentry, rt_dst));
SAME("rt_gateway", offsetof(struct rtentry, rt_gateway), offsetof(struct duneos_rtentry, rt_gateway));
SAME("rt_genmask", offsetof(struct rtentry, rt_genmask), offsetof(struct duneos_rtentry, rt_genmask));
SAME("rt_flags", offsetof(struct rtentry, rt_flags), offsetof(struct duneos_rtentry, rt_flags));
SAME("rt_pad2", offsetof(struct rtentry, rt_pad2), offsetof(struct duneos_rtentry, rt_pad2));
SAME("rt_pad3", offsetof(struct rtentry, rt_pad3), offsetof(struct duneos_rtentry, rt_pad3));
SAME("rt_pad4", offsetof(struct rtentry, rt_pad4), offsetof(struct duneos_rtentry, rt_pad4));
SAME("rt_metric", offsetof(struct rtentry, rt_metric), offsetof(struct duneos_rtentry, rt_metric));
SAME("rt_dev", offsetof(struct rtentry, rt_dev), offsetof(struct duneos_rtentry, rt_dev));
SAME("rt_mtu", offsetof(struct rtentry, rt_mtu), offsetof(struct duneos_rtentry, rt_mtu));
SAME("rt_window", offsetof(struct rtentry, rt_window), offsetof(struct duneos_rtentry, rt_window));
SAME("rt_irtt", offsetof(struct rtentry, rt_irtt), offsetof(struct duneos_rtentry, rt_irtt));

/* The values ADR 079 records, on the 32-bit target. */
#if __SIZEOF_POINTER__ == 4
SAME("ILP32 ifreq", sizeof(struct ifreq), 32);
SAME("ILP32 ifaddrs", sizeof(struct ifaddrs), 28);
SAME("ILP32 ifa_data", offsetof(struct ifaddrs, ifa_data), 24);
SAME("ILP32 rtentry", sizeof(struct rtentry), 84);
SAME("ILP32 rt_dev", offsetof(struct rtentry, rt_dev), 68);
#endif

int main(void)
{
    printf("test_netdev_layout: app and kernel layouts agree\n");
    return 0;
}
