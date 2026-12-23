#pragma once
/*
 * The one ethtool command DuneOS answers: ETHTOOL_GLINK, whether the interface has
 * carrier, on any registered interface (Ethernet, WiFi or loopback). Use it as on
 * Linux: put the interface name in ifr_name, point ifr_data at a struct ethtool_value
 * with cmd = ETHTOOL_GLINK, and ioctl(fd, SIOCETHTOOL, &ifr) on any socket; `data` is
 * 1 with carrier, 0 without. Any other command fails with EOPNOTSUPP.
 */
#include <stdint.h>

#include <duneos/net.h>
#include <linux/sockios.h>

#define ETHTOOL_GLINK DUNEOS_ETHTOOL_GLINK

struct ethtool_value {
    uint32_t cmd;
    uint32_t data;
};
