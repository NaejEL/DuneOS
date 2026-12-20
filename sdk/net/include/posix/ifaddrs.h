#pragma once
/*
 * Interface enumeration (ADR 077). The list is one allocation the app releases with
 * freeifaddrs; one entry per interface, the kernel's registry order. ifa_addr and
 * ifa_netmask are AF_INET, or NULL while the interface has no address. ifa_data
 * points to a struct duneos_if_stats (<duneos/net.h>), the interface's counters.
 * The layout is the kernel's struct duneos_ifaddrs, frozen with it.
 */
#include <duneos/socket.h>

struct ifaddrs {
    struct ifaddrs  *ifa_next;
    char            *ifa_name;
    unsigned int     ifa_flags;
    struct sockaddr *ifa_addr;
    struct sockaddr *ifa_netmask;
    union {
        struct sockaddr *ifu_broadaddr;
        struct sockaddr *ifu_dstaddr;
    } ifa_ifu;
    void            *ifa_data;
};

#define ifa_broadaddr ifa_ifu.ifu_broadaddr
#define ifa_dstaddr   ifa_ifu.ifu_dstaddr

int  getifaddrs(struct ifaddrs **ifap);
void freeifaddrs(struct ifaddrs *ifa);
