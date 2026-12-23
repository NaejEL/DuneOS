#pragma once
/*
 * Linux's request numbers for the interface ioctls that <net/if.h> does not carry:
 * SIOCETHTOOL reads the link of an interface (see <linux/ethtool.h>). Any socket
 * fd takes it; it needs the NET permission.
 */
#include <duneos/net.h>

#define SIOCETHTOOL DUNEOS_SIOCETHTOOL
