# Network interfaces

Every network link DuneOS drives shows up as a named interface, the way it does on Linux: `wlan0` (the WiFi station), `ap0` (the soft access point), `eth0` where there is an Ethernet port and `lo`. The kernel keeps what only it can: the TCP/IP interface, its address, flags, metric, DHCP server and the default route. Which link to use and when is up to apps and daemons.

## From an app

Open any socket and use the interface ioctls from `<duneos/net.h>` (or the Linux names from `<net/if.h>`):

| Request | What it does | Permission |
| --- | --- | --- |
| `SIOCGIFFLAGS`, `SIOCGIFADDR`, `SIOCGIFNETMASK`, `SIOCGIFMTU`, `SIOCGIFHWADDR`, `SIOCGIFMETRIC` | read one interface | `NET` |
| `SIOCETHTOOL` with `ETHTOOL_GLINK` | whether the link has carrier (`<linux/ethtool.h>`) | `NET` |
| `SIOCSIFADDR`, `SIOCSIFNETMASK`, `SIOCSIFMETRIC` | change one interface | `NET_ADMIN` |
| `SIOCADDRT`, `SIOCDELRT` | set or clear the default route | `NET_ADMIN` |
| `SIOCDEVPRIVATE + 0..5` | address method (none, DHCP, static), start or stop an interface's DHCP server, read a lease, read the default route | `NET` to read the method and the default route, `NET_ADMIN` for the rest |

`SIOCSIFFLAGS` with `IFF_UP` clear takes a WiFi interface administratively down (needs `NET_ADMIN`): the link is dropped, the interface leaves the stack, and once nothing needs the radio the driver is released; with `IFF_UP` set it comes back. While down, scan, survey, connect and access-point start answer `ENETDOWN`. `lo` answers `EPERM`, and a link driver with no administrative state answers `EOPNOTSUPP`. Interfaces are listed with `getifaddrs`. The loopback interface `lo` is listed when the stack has one, read-only.

`getifaddrs`, `freeifaddrs`, `if_nametoindex` and `if_indextoname` work as on Linux; the list `getifaddrs` returns is released when the app ends if it forgets. `NET_ADMIN` is bit 14 of the manifest `permissions` and is checked at every call: an app without it gets `EPERM` and one line in `klog`.

`ifconfig` is the command-line face of these calls.

## The wired link

The hardware address of an Ethernet port is `SIOCGIFHWADDR`, and whether its cable is plugged in is `IFF_RUNNING` in `getifaddrs` or `SIOCGIFFLAGS`, or, as on Linux, `SIOCETHTOOL` with `ETHTOOL_GLINK`: put the interface name in `ifr_name`, point `ifr_data` at a `struct ethtool_value` whose `cmd` is `ETHTOOL_GLINK`, and `data` comes back 1 with carrier and 0 without. Any registered interface answers, `wlan0` and `lo` included; any other `cmd` answers `EOPNOTSUPP`, and an `ifr_data` outside the app's memory answers `EFAULT`.

Once a board's `eth0` is in the interface list, it is a normal interface: it is listed before its cable is plugged in, keeps its address method, static address, netmask, metric and gateway across any number of unplugs and replugs, and a replug on a DHCP interface starts the client again.

The device node `/dev/eth0` (`ETH_GET_MAC`, `ETH_GET_LINK_STATUS` from `<duneos/eth_ioctl.h>`) and the `duneos_eth_get_info` export are **deprecated**: Linux has neither. They still work, for apps built against that header and for a board whose `eth0` is not in the interface list yet, and they go in the first release after every wired board is on the interface list. Use the faces above.

## Default route

The default route goes to the interface with carrier, an address and a gateway that has the lowest metric; on a tie, the one registered first. The WiFi station no longer forces itself to be the default.

## Adding a link

A driver registers a descriptor (name, type, hardware address, MTU, metric, address method, transmit callback) and reports carrier. It never touches lwIP for addressing; see [Adding a driver](adding-a-driver.md) and the [ABI](abi.md) page for the layouts.

## Addresses and gateways

Switching an interface to DHCP removes its static address at once, whether or not the link is up. A gateway set with `SIOCADDRT` is the administrator's: on a DHCP interface it wins over the router the lease offers, stays through renewals and new leases, and goes when `SIOCDELRT` removes it, or when the interface's address changes to one that does not contain it. When a DHCP interface that keeps its lwIP interface across carrier loss (`eth0`, `wlan0`) loses its address with carrier, the gateway is kept as a pending route, routes nothing while there is no address, and applies again once a lease whose subnet contains it comes back. On an interface that leaves with its link (the soft access point), the gateway goes with the address, after which the lease's router applies again. `SIOCDELRT` removes only a route `SIOCADDRT` set: naming the router a lease offered answers `ESRCH`. A gateway the interface's address no longer contains (a new lease on another subnet, a static address elsewhere, the address removed) is dropped with it. Reading an interface reports the gateway in effect. A lease with no router and no administrator gateway leaves the interface out of the default route.

A frame that arrives while the soft access point is stopping or restarting is dropped and counted in the interface's `rx_dropped`; it never reaches the stack through a half-removed interface.

## Sending on a TCP socket

A TCP socket is writable in `select()` and `poll()` as soon as one byte of its send buffer is free, so a sender that writes small blocks is woken after every acknowledgement and keeps the link busy. A non-blocking `send()` may therefore move fewer bytes than asked: it returns the count it took, and the app sends the rest on its next wake, or when `send()` answers `EAGAIN`. A short send is not an error.

Set `TCP_NODELAY` on a socket that sends small messages and waits for an answer (a request, a command line). Without it the stack holds a small segment back while an earlier one is unacknowledged, and the peer's delayed acknowledgement can add up to 250 ms to each exchange. A socket that streams data needs no such option.

## One TCP/IP start

Whichever link driver starts first starts lwIP, once: the WiFi and the Ethernet drivers call the same entry in either order, and a second start finds the TCP/IP thread running and returns. The socket calls, the interface ioctls and `getifaddrs` are present on any board with a network link, wired or WiFi.

## Boards without a network layer

`ifconfig` runs on every board. Where the kernel has no network layer (no WiFi and no Ethernet), `socket()` fails with `EAFNOSUPPORT`, the interface list is empty and the command prints `no default route`. `lo` is listed whenever the stack runs.
