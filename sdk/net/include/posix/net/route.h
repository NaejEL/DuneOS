#pragma once
/*
 * The routing request of SIOCADDRT and SIOCDELRT (ADR 079). Only the default route
 * of one interface exists: rt_dst and rt_genmask are 0.0.0.0, rt_gateway the router,
 * rt_dev the interface or NULL for the one whose subnet holds the gateway. Any other
 * destination fails with ENOTSUP. The layout is the kernel's struct duneos_rtentry.
 */
#include <stdint.h>

#include <duneos/net.h>
#include <duneos/socket.h>

#define RTF_UP      DUNEOS_RTF_UP
#define RTF_GATEWAY DUNEOS_RTF_GATEWAY

struct rtentry {
    uint32_t        rt_pad1;
    struct sockaddr rt_dst;
    struct sockaddr rt_gateway;
    struct sockaddr rt_genmask;
    unsigned short  rt_flags;
    short           rt_pad2;
    uint32_t        rt_pad3;
    void           *rt_pad4;
    short           rt_metric;
    char           *rt_dev;
    uint32_t        rt_mtu;
    uint32_t        rt_window;
    unsigned short  rt_irtt;
};
