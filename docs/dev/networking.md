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
| `SIOCDEVPRIVATE + 0..5` | address method (none, DHCP, static), start or stop an interface's DHCP server, read a lease (the default route is read from `/proc/net/route`, the Linux table, which needs `FS_READ`) | `NET` to read the method, `NET_ADMIN` for the rest |

`SIOCSIFFLAGS` with `IFF_UP` clear takes a WiFi interface administratively down (needs `NET_ADMIN`): the link is dropped, the interface leaves the stack, and once nothing needs the radio the driver is released; with `IFF_UP` set it comes back. While down, scan, survey, connect and access-point start answer `ENETDOWN`. `lo` answers `EPERM`, and a link driver with no administrative state answers `EOPNOTSUPP`. Interfaces are listed with `getifaddrs`. The loopback interface `lo` is listed when the stack has one, read-only.

`getifaddrs`, `freeifaddrs`, `if_nametoindex` and `if_indextoname` work as on Linux; the list `getifaddrs` returns is released when the app ends if it forgets. `NET_ADMIN` is bit 14 of the manifest `permissions` and is checked at every call: an app without it gets `EPERM` and one line in `klog`.

`ifconfig` is the command-line face of these calls.

## The wired link

The hardware address of an Ethernet port is `SIOCGIFHWADDR`, and whether its cable is plugged in is `IFF_RUNNING` in `getifaddrs` or `SIOCGIFFLAGS`, or, as on Linux, `SIOCETHTOOL` with `ETHTOOL_GLINK`: put the interface name in `ifr_name`, point `ifr_data` at a `struct ethtool_value` whose `cmd` is `ETHTOOL_GLINK`, and `data` comes back 1 with carrier and 0 without. Any registered interface answers, `wlan0` and `lo` included; any other `cmd` answers `EOPNOTSUPP`, and an `ifr_data` outside the app's memory answers `EFAULT`.

`eth0` is a normal interface: it is listed before its cable is plugged in, keeps its address method, static address, netmask, metric and gateway across any number of unplugs and replugs, and a replug on a DHCP interface starts the client again. `ifconfig eth0 down` stops the port, powers its PHY down and gives its frame buffers back, and `ifconfig eth0 up` starts it again. A frame lost because no buffer was free is counted in `dropped`.

On a board whose ESP32 makes the 50 MHz clock of the Ethernet PHY (`clk_mode: ETH_CLOCK_GPIO16_OUT` or `GPIO17_OUT`, as on the KinCony A16), Ethernet is not reliable while WiFi runs: item 3.22 of Espressif's errata for the ESP32, which no setting avoids. The kernel log says so once when both are up. A KinCony A16 ran both at room temperature for some minutes with no error, no lost frame and no link drop; nothing longer or warmer was tried, so a system that must not lose its network uses one or the other.

The device node `/dev/eth0` (`ETH_GET_MAC`, `ETH_GET_LINK_STATUS` from `<duneos/eth_ioctl.h>`) and the `duneos_eth_get_info` export are **deprecated**: Linux has neither. They still work, for apps built against that header, and go in the next release that changes the ABI. Use the faces above.

## Default route

The default route goes to the interface with carrier, an address and a gateway that has the lowest metric; on a tie, the one registered first. The WiFi station no longer forces itself to be the default.

## Adding a link

A driver registers a descriptor (name, type, hardware address, MTU, metric, address method, transmit callback) and reports carrier. An Ethernet controller, on the chip or behind SPI, does less: it implements `duneos/hal_eth.h` (start, stop, transmit, a callback for frames and one for the link) and `eth0` is made from it. It never touches lwIP for addressing; see [Adding a driver](adding-a-driver.md) and the [ABI](abi.md) page for the layouts.

## Addresses and gateways

Switching an interface to DHCP removes its static address at once, whether or not the link is up. A gateway set with `SIOCADDRT` is the administrator's: on a DHCP interface it wins over the router the lease offers, stays through renewals and new leases, and goes when `SIOCDELRT` removes it, or when the interface's address changes to one that does not contain it. When a DHCP interface that keeps its lwIP interface across carrier loss (`eth0`, `wlan0`) loses its address with carrier, the gateway is kept as a pending route, routes nothing while there is no address, and applies again once a lease whose subnet contains it comes back. On an interface that leaves with its link (the soft access point), the gateway goes with the address, after which the lease's router applies again. `SIOCDELRT` removes only a route `SIOCADDRT` set: naming the router a lease offered answers `ESRCH`. A gateway the interface's address no longer contains (a new lease on another subnet, a static address elsewhere, the address removed) is dropped with it. Reading an interface reports the gateway in effect. A lease with no router and no administrator gateway leaves the interface out of the default route.

A frame that arrives while the soft access point is stopping or restarting is dropped and counted in the interface's `rx_dropped`; it never reaches the stack through a half-removed interface.

## Sending on a TCP socket

A TCP socket is writable in `select()` and `poll()` as soon as one byte of its send buffer is free, so a sender that writes small blocks is woken after every acknowledgement and keeps the link busy. A non-blocking `send()` may therefore move fewer bytes than asked: it returns the count it took, and the app sends the rest on its next wake, or when `send()` answers `EAGAIN`. A short send is not an error.

Set `TCP_NODELAY` on a socket that sends small messages and waits for an answer (a request, a command line). Without it the stack holds a small segment back while an earlier one is unacknowledged, and the peer's delayed acknowledgement can add up to 250 ms to each exchange. A socket that streams data needs no such option.

## One TCP/IP start

Whichever link driver starts first starts lwIP, once: the WiFi and the Ethernet drivers call the same entry in either order, and a second start finds the TCP/IP thread running and returns. The socket calls, the interface ioctls and `getifaddrs` are present on any board with a network link, wired or WiFi.

## One network daemon at a time

A board with no PSRAM (the CardPuter) cannot hold `wpa_supplicant` and `hostapd`: they share the
radio, and their code does not fit the exec pool together with a foreground app. As NetworkManager
does for a Wi-Fi device, the rule is kept by the programs a person uses, not by the kernel or the
daemons: Settings (access point) and the `wifi` and `wifiscan` apps (station) start a daemon only
through `sdk/net/net_exclusive.c`. When the board's `/board.info` reports no PSRAM and the other
daemon runs, `netx_start()` says what will stop, stops it, waits until its slot is gone (3 s), and
starts the other; if it does not leave, nothing starts and the app says so. `netx_release_access_point()`
(Settings' **AP: turn off**) stops `hostapd` instead of leaving it resident. A board with PSRAM stops
nothing. `netx_*` is pure: a host test fakes the slot list, the stop, the launch and `/board.info`.

The shell stays free, as `ifup`, `hostapd` and `wpa_supplicant` do on Linux. Starting both by hand
(`wpa_supplicant &`, `hostapd &`) is allowed and at your own risk: on a board without PSRAM an
app may then fail to load.

The loader places apps of at most `DUNEOS_EXEC_POOL_TOP_MAX` bytes (daemons, services, commands) at
the high end of the exec pool and the others at the low end, so a daemon started while a foreground
app is resident does not split the room that app leaves.

## Boards without a network layer

`ifconfig` runs on every board. Where the kernel has no network layer (no WiFi and no Ethernet), `socket()` fails with `EAFNOSUPPORT`, the interface list is empty and the command prints nothing for them. `lo` is listed whenever the stack runs.

## Services

Addressing, the access point and the DHCP server are small programs that read plain
text files, the way their Linux namesakes do. Each has a page that documents the subset it
accepts, and refuses a key outside it by name instead of ignoring it.

| Program | Reads | Does |
| --- | --- | --- |
| [`networking`](../../apps/system/networking/README.md) | `/etc/network/interfaces` | applies each stanza when its interface first appears; exits when all are applied |
| [`ifup`](../../apps/system/bin/ifup/README.md), [`ifdown`](../../apps/system/bin/ifdown/README.md) | the same file | address, route, metric and method of one interface, or `-a` for every `auto` one |
| [`hostapd`](../../apps/system/hostapd/README.md) | `/etc/hostapd/hostapd.conf` | runs the soft access point `ap0` from the file; [`hostapd_cli`](../../apps/system/bin/hostapd_cli/README.md) drives it |
| [`dnsmasq`](../../apps/system/dnsmasq/README.md) | `/etc/dnsmasq.conf` | serves DHCP on an interface that `ifup` addressed |
| [`wpa_supplicant`](../../apps/system/wpa_supplicant/README.md) | `/etc/wpa_supplicant/wpa_supplicant.conf` | keeps the station association and the saved networks; [`wpa_cli`](../../apps/system/bin/wpa_cli/README.md) drives it |
| [`ntpd`](../../apps/system/ntpd/README.md) | `/etc/ntp.conf` | sets the clock over SNTP when the board has a default route |
| [`telnetd`](../../apps/system/telnetd/README.md) | `/data/etc/shadow` (`/etc/shadow`), written by [`passwd`](../../apps/system/bin/passwd/README.md) | the shell over TCP, after [`login`](../../apps/system/bin/login/README.md); cleartext, trusted networks only |

A file in `/data/<name>/` replaces the one in `/etc` as a whole (`/data/network/interfaces`,
`/data/hostapd/hostapd.conf`, `/data/dnsmasq/dnsmasq.conf`). `/data` is the board's
internal flash, not the SD card, and is not visible over MTP. Write the files on the device
with `edit` or `echo ... >`.

### The files under `/run`

The services and the kernel publish their state as files under `/run`. It is a second mount of
the same RAM store as `/tmp`, so it costs no extra RAM and is empty after every boot.

| File | Written by | Holds |
| --- | --- | --- |
| `/run/wifi` | `wpa_supplicant` | the WiFi state that Settings and the status bars read (binary) |
| `/run/net_status` | `wpa_supplicant` | text `ip=`, `gw=`, `netmask=`, `ssid=`, `rssi=`, for the WiFi app |
| `/run/wpa_req`, `/run/wpa_reply` | `wpa_cli` and apps, `wpa_supplicant` | a request and its answer, see [the control interface](../../apps/system/wpa_supplicant/control-interface.md) |
| `/run/hostapd`, `/run/dnsmasq` | `hostapd`, `dnsmasq` | their state |
| `/run/network/ifstate` | `ifup`, `ifdown`, `networking` | the configured interfaces |
| `/run/ntpd_streak` | `ntpd` | two counters of failures in a row, so that a repeated failure is logged only a few times |
| `/run/kbd` | `kb_iomatrix` | the keyboard modifiers that are on (binary) |
| `/run/companions` | `companion check` | the companion chips found |
| `/run/recover` | the kernel | text `app=`, `error=`: the app the [`recover`](../../apps/user/recover/README.md) screen reports |
| `/run/stack` | the kernel | the boot stack record (binary) |
| `/run/netmem`, `/run/lwipstats` | the kernel | the network memory ledger and, in calibration builds, lwIP's pools |

### Boot flow

No image ships a configuration file, and `hostapd` and `dnsmasq` are never started at boot.
The full profiles start `networking` with `restart: no`: with no `interfaces` file it exits at
once and costs nothing. With one, it applies `auto` stanzas at start and each `allow-hotplug`
stanza (and any `auto` interface not registered yet) when the interface first appears,
`getifaddrs` polled every 2 s. It exits when every listed interface has been applied; the
registry keeps the configuration across link loss. An image of your own opts in with
`path: /bin/networking.dap`, `restart: no`.

`hostapd` and `dnsmasq` are started by hand (`hostapd &`) or from your own `init.yaml`.
`hostapd` uses 192.168.4.1/24 and a built-in pool of .2 to .9 until `ifup` gives `ap0` a
static address, then restarts the link with that address alone. `dnsmasq` never sets an
address: it waits for the `inet static` one, and says `EADDRNOTAVAIL` when the interface has
a built-in or DHCP-client address.

### Examples

Each is a file written on the device. None of them contains a real passphrase.

**Station only.** Nothing to write: `wpa_supplicant` keeps the association and the kernel's DHCP
client addresses `wlan0`. To pin the metric:

```text
allow-hotplug wlan0
iface wlan0 inet dhcp
    metric 600
```

**Access point only, hostapd alone** (`/data/hostapd/hostapd.conf`), then `hostapd &`.
The address is the built-in 192.168.4.1/24 with a DHCP pool of .2 to .9:

```text
interface=ap0
ssid=duneos-ap
channel=1
hw_mode=g
```

**Access point with ifupdown and dnsmasq.** Your own subnet, and DHCP only where `ifup`
addressed the interface:

```text
# /data/network/interfaces
allow-hotplug ap0
iface ap0 inet static
    address 192.168.5.1/24
```

```text
# /data/dnsmasq/dnsmasq.conf
interface=ap0
listen-address=192.168.5.1
dhcp-range=192.168.5.2,192.168.5.9,255.255.255.0
port=0
```

**Station and access point.** Both stanzas in one `interfaces` file, `networking`, `hostapd`
and `dnsmasq` started. The default route stays on `wlan0` because the access point is
never the default. The radio has one channel: the access point follows the station's.

**Ethernet.** An `eth0` stanza is accepted now and applied when the interface appears:

```text
allow-hotplug eth0
iface eth0 inet static
    address 192.168.1.20/24
    gateway 192.168.1.1
    metric 100
```

### `ifdown wlan0`

`ifdown wlan0` clears `IFF_UP`: `wpa_supplicant` publishes the link down and stops reconnecting.
`ifup wlan0` sets it up again; reconnecting is `wpa_cli reconnect`.

### Who can read the passphrase

`/data/hostapd/hostapd.conf` holds the passphrase in clear text. It is readable by every app
whose manifest declares `FS_READ` (`cat`, `grep`, `edit`, the shells, Settings, hostapd) and
writable by every app with `FS_WRITE`. It is not served over MTP and is never on the SD card.
`/data/wpa_supplicant/wpa_supplicant.conf` has the same exposure. A per-path permission for `/data` secrets is
not there yet.
