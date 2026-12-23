# Network interfaces

Every network link DuneOS drives shows up as a named interface, the way it does on Linux: `wlan0` (the WiFi station), `ap0` (the soft access point), `eth0` where there is an Ethernet port and `lo`. The kernel keeps what only it can: the TCP/IP interface, its address, flags, metric, DHCP server and the default route. Which link to use and when is up to apps and daemons.

## From an app

Open any socket and use the interface ioctls from `<duneos/net.h>` (or the Linux names from `<net/if.h>`):

| Request | What it does | Permission |
| --- | --- | --- |
| `SIOCGIFFLAGS`, `SIOCGIFADDR`, `SIOCGIFNETMASK`, `SIOCGIFMTU`, `SIOCGIFHWADDR`, `SIOCGIFMETRIC` | read one interface | `NET` |
| `SIOCSIFADDR`, `SIOCSIFNETMASK`, `SIOCSIFMETRIC` | change one interface | `NET_ADMIN` |
| `SIOCADDRT`, `SIOCDELRT` | set or clear the default route | `NET_ADMIN` |
| `SIOCDEVPRIVATE + 0..5` | address method (none, DHCP, static), start or stop an interface's DHCP server, read a lease (the default route is read from `/proc/net/route`, the Linux table, which needs `FS_READ`) | `NET` to read the method, `NET_ADMIN` for the rest |

`SIOCSIFFLAGS` with `IFF_UP` clear takes a WiFi interface administratively down (needs `NET_ADMIN`): the link is dropped, the interface leaves the stack, and once nothing needs the radio the driver is released; with `IFF_UP` set it comes back. While down, scan, survey, connect and access-point start answer `ENETDOWN`. `lo` answers `EPERM`, and a link driver with no administrative state answers `EOPNOTSUPP`. Interfaces are listed with `getifaddrs`. The loopback interface `lo` is listed when the stack has one, read-only.

`getifaddrs`, `freeifaddrs`, `if_nametoindex` and `if_indextoname` work as on Linux; the list `getifaddrs` returns is released when the app ends if it forgets. `NET_ADMIN` is bit 14 of the manifest `permissions` and is checked at every call: an app without it gets `EPERM` and one line in `klog`.

`ifconfig` is the command-line face of these calls.

## Default route

The default route goes to the interface with carrier, an address and a gateway that has the lowest metric; on a tie, the one registered first. The WiFi station no longer forces itself to be the default.

## Adding a link

A driver registers a descriptor (name, type, hardware address, MTU, metric, address method, transmit callback) and reports carrier. It never touches lwIP for addressing; see [Adding a driver](adding-a-driver.md) and the [ABI](abi.md) page for the layouts.

## Addresses and gateways

Switching an interface to DHCP removes its static address at once, whether or not the link is up. A gateway set with `SIOCADDRT` is the administrator's: on a DHCP interface it wins over the router the lease offers, stays through renewals and new leases, and goes when `SIOCDELRT` removes it or when the interface loses its address (carrier loss on a DHCP interface releases the lease, so a WiFi reassociation clears it), after which the lease's router applies again. `SIOCDELRT` removes only a route `SIOCADDRT` set: naming the router a lease offered answers `ESRCH`. A gateway the interface's address no longer contains (a new lease on another subnet, a static address elsewhere, the address removed) is dropped with it. Reading an interface reports the gateway in effect. A lease with no router and no administrator gateway leaves the interface out of the default route.

A frame that arrives while the soft access point is stopping or restarting is dropped and counted in the interface's `rx_dropped`; it never reaches the stack through a half-removed interface.

## Boards without a network layer

`ifconfig` runs on every board. Where the kernel has no network layer, `socket()` fails with `EAFNOSUPPORT`, the interface list is empty and the command prints `no default route`. `lo` is listed whenever the stack runs.
