# ADR 079 — Network interfaces: one netdev layer in the kernel, policy in userspace

Status: Accepted 2026-12-20. Extends [ADR 013](013-network-architecture.md); the kernel/userspace split follows [ADR 009](009-driver-boundary.md).

## Context

Each link driver (WiFi station, soft AP, Ethernet) built and drove its own lwIP `struct netif`, picked its own default route and answered its own ioctls. An app could not list interfaces, set an address or run a DHCP server on a chosen link without a link-specific call. Worse, a request passed to the TCP/IP thread lived on the calling task's stack: a caller that timed out or was killed left lwIP pointing at freed memory.

## Decision

1. **A registry, in the kernel.** `netdev.c` holds a static table of at most four named interfaces (`wlan0`, `ap0`, `eth0` and `lo`; `lo` is lwIP's own loopback interface, listed read-only when the stack has one, and no setter or frame path reaches it). A link driver registers a `netdev_desc_t` (name, type, MAC, MTU, metric, address method, transmit callback, flags) and reports carrier. The registry owns the lwIP `struct netif` lifecycle (add, address, up, down, remove) on the TCP/IP thread, the flags, the address, mask, gateway and metric, the address method (none, DHCP, static), the DHCP server settings and the packet counters. A driver never touches lwIP for these.
2. **Mechanism in the kernel, policy in userspace.** The kernel offers addresses, flags, methods, routes and servers. Which link to use, which network to join and when to serve DHCP is decided by daemons and configuration.
3. **The default route** is the usable interface (carrier, address, gateway) with the lowest metric; a tie goes to the earliest registered. A default that ESP-IDF itself set and that is still usable is left alone.
4. **The face for apps is Linux's.** Flag, address, netmask, MTU, hardware address and metric requests, `SIOCADDRT`/`SIOCDELRT` for the default route (`SIOCSIFFLAGS` sets the administrative state, see the addendum; interfaces are enumerated by `getifaddrs`, there is no `SIOCGIFCONF`), on any socket descriptor; `getifaddrs`, `freeifaddrs`, `if_nametoindex`, `if_indextoname` exported; `SIOCDEVPRIVATE + 0..5` for what Linux does elsewhere (method, DHCP server start and stop, lease, default route). Layouts (ILP32, offsets in bytes): `ifreq` 32 (`ifr_name` 0, `ifr_ifru` 16); `ifaddrs` 28 (`ifa_next` 0, `ifa_name` 4, `ifa_flags` 8, `ifa_addr` 12, `ifa_netmask` 16, `ifa_dst` 20, `ifa_data` 24); `rtentry` 84 (`rt_pad1` 0, `rt_dst` 4, `rt_gateway` 20, `rt_genmask` 36, `rt_flags` 52, `rt_pad2` 54, `rt_pad3` 56, `rt_pad4` 60, `rt_metric` 64, `rt_dev` 68, `rt_mtu` 72, `rt_window` 76, `rt_irtt` 80); `if_stats` 32 (eight counters at 0, 4, ... 28). `socket_abi_freeze.c` freezes the kernel structs against the real headers, and `tests/host/test_netdev_layout.c` compares every one of these offsets between the kernel structs and the app headers (`<net/if.h>`, `<ifaddrs.h>`, `<net/route.h>`), so the two cannot drift.
5. **Permissions.** Reading needs `NET`. Changing an interface, a route or a server, and reading a lease, needs the new `DUNEOS_PERM_NET_ADMIN` (bit 14), judged at call time (one `klog_w`, `-EPERM`), because the ioctl reaches the kernel through a descriptor the load-time check never sees (ADR 046).
6. **A request to the TCP/IP thread is driver-owned.** `netdev_call()` and the DHCP-server seam hand lwIP a block that outlives the caller, one in flight at a time, and wait a bounded time (`-ETIMEDOUT`, `-EBUSY`). A sequence number is the completion, so a late answer to an abandoned request cannot satisfy the next caller. A caller deleted between claiming the slot and posting the request would leave the slot taken: the slot records its owner and the supervisor's reap (`netdev_task_reap`, `hal_lwip_task_reap`) releases a claim that was never posted. A DHCP-server start whose caller timed out is assumed started (the abandoned request still runs), so the registry's state follows the stack and a stop reaches it. This closes the dead-stack defect for the netdev layer and the DHCP seam; the socket layer's own `api_msg` on the caller's stack is recorded as an open item in the roadmap.
7. **One DHCP server per interface** (`hal_lwip_dhcps.c`, up to four), started with the interface when its method asks, stopped before the interface goes. The router option is offered only when asked; DNS never.
8. **The soft AP** is `ap0`, listed from WiFi init; its configuration survives a stop and a start. `DUNEOS_WIFI_AP_LINK_ONLY` brings the link up without the old station-address conflict check.
9. **`duneos_net_stack_up()`** answers for any link that started lwIP; it lives in the registry, not in the WiFi driver.

## Consequences

- ABI 13: four exports, one permission bit, the interface ioctls, one flag; additive.
- `ifconfig` becomes a thin tool over the ioctls; the daemons of the next phase need no kernel edit.
- Ethernet joins the same layer later; the registry is linked on every board with a network.
- The registry's static footprint is stated in the roadmap with the board measurements.

## Addendum (2026-12-20): receive path, method switch, gateway

- **A frame never meets an interface that is leaving.** `netdev_rx` counts the frame in flight before it leaves the registry lock, checks readiness again just before the hand-off to the TCP/IP thread, and a frame that finds the interface gone is freed and counted in `rx_dropped` (`-ENETDOWN`). The removal or re-add of a transient interface (`ap0`) first clears `ready`, then waits a bounded time (`NETDEV_FRAME_DRAIN_MS`, a few instructions in practice) for frames already in flight, and only then rewrites the `struct netif`. A frame already queued to the TCP/IP thread when the interface is removed is processed there against a netif that is down; the `struct netif` is static, so nothing is freed under it.
- **Switching to DHCP removes a static address from the stack at once**, with or without carrier, so lwIP and `getifaddrs`/`SIOCGIFADDR` agree before any lease.
- **A gateway set by `SIOCADDRT` is an administrator route**, whatever the method. On a DHCP interface it wins over the lease's router, survives renewals and rebinds, and is removed by `SIOCDELRT` or by the loss of the address (carrier loss on a DHCP interface releases the lease and clears the address), after which the lease's router applies again. `SIOCDELRT` names only an administrator route: asking it to delete the lease's router (no administrator gateway set) answers `-ESRCH`, as Linux does for a route that does not exist. An administrator gateway the address no longer contains (a lease or static address on another subnet, or the address removed) is dropped, as Linux drops a route whose next hop is unreachable. Reads report the effective gateway. A lease with no router option and no administrator gateway gives the interface no default route.
- **`duneos_supervisor_perm_permit`** (`supervisor.h`) is the call-time check behind `NET_ADMIN`: kernel-internal, not exported, judged on the same owner rule as the file-system checks (a captured run by its own manifest, an API thread by its creator's, an unattributed task holds nothing), one `klog_w` and `-EPERM` on denial. It lives in `netdev_perm.c` over `duneos_supervisor_current_owner()` so a host test compiles it as shipped.
- **ABI 14**: `socket` is exported on every build. Without the network layer it returns -1 with `EAFNOSUPPORT`, so `ifconfig` loads on a board with no WiFi and lists nothing.

## Addendum: the daemon's administrative-down policy

`wifi_daemon` reads the interface flags (`SIOCGIFFLAGS` on `wlan0`) when the link is lost, on a `STATUS`
request, and before each automatic connect; an unreadable answer counts as up, so a failed read never keeps
the radio off. The decisions live in `wifi_policy.c` and are host-tested:

- A station lost while `wlan0` is administratively down is published `down` at once (never `connecting`)
  and is the user's drop: no scan and no connect run until `RECONNECT` or a `JOIN`, with or without saved
  networks. Bringing the interface up does not reconnect by itself.
- With the interface up and a saved network, a lost link is `connecting` and the backoff retry runs as before.
- A receive timeout asks the policy for the next step; with the interface down it returns "publish down" and
  the daemon calls neither `duneos_wifi_scan` nor `duneos_wifi_sta_connect`.

`IFF_UP` alone cannot carry the user's choice: the kernel also clears it whenever it releases the radio (no
holder left), which is not the user's doing. `SIOCGIFFLAGS` therefore also reports `DUNEOS_IFF_ADMIN_DOWN`
(0x2000, a DuneOS-only bit) while `SIOCSIFFLAGS` has cleared `IFF_UP`, and the daemon reads only that bit
(`wp_iface_up_from_flags`). A released radio, a daemon restart or `iw reconnect` after `ifconfig up` therefore
keep the automatic connect running.

No kernel notification and no export is added: the daemon polls the flag it needs, when it needs it.

## Addendum: administrative down and driver teardown

`SIOCSIFFLAGS` now carries `IFF_UP`. The registry keeps an `admin_down` and a `detached` state per interface and asks the link driver, through a hook it registers, to carry the change out first; `lo` answers `EPERM`, a link with no hook `EOPNOTSUPP`. An interface that is administratively down or detached is not wanted by the stack, whatever its carrier.

The WiFi driver keeps a table of holders: a process is a holder after its first successful init, scan, survey, station connect or access-point start, and an open `/dev/raw80211` descriptor counts apart. The radio is needed while a descriptor is open, the access point is not down, a kernel task or an overflowing table pins it, or a holder with a station (access point) hold has `wlan0` (`ap0`) up. When none holds, the driver cancels a connect in flight, waits for the calls in flight (up to 6 s, longer than a passive survey), disconnects, stops the netif and de-initialises the radio, then detaches `wlan0`. A later call brings it all back. lwIP's TCP/IP thread is not released and the ledger lists it as the permanent part; NVS and the default event loop, which the WiFi start brings up, are freed on the last down (`wifi_shared_down`, NET-SVC-01B) and started again by the next bring-up. A hosted radio (`-EOPNOTSUPP` from `hal_wifi_deinit`) stays up, with one log line saying so.

While `wlan0` is administratively down `duneos_wifi_init()` refuses with `-ENETDOWN`, as scan, survey and connect do. The in-flight count is anonymous: a task the supervisor deletes inside a radio call never leaves, and the reap cannot tell it from one still inside (a reaped owner's own connect must be waited for), so with another holder present the count stays raised until the next teardown, which then waits the whole 6 s once before it proceeds. It never releases the driver under a live call; the cost is a delay, kept over a per-task count that would free the driver under a task the reap only believes dead.

The daemon reads `ENETDOWN` from a connect as a user disconnect and stops retrying until the interface is up. `iw dev wlan0 connect <ssid>` joins an open network through the daemon without saving it; the daemon refuses it for a network the last scan lists as secured.


## Addendum - WiFi pre-flight thresholds are per board

The two thresholds of `duneos_wifi_init()`, free internal RAM and the largest free block, are board figures: `wifi_min_free_internal` and `wifi_min_largest_block` in `board.yaml`, written by bspgen as `DUNEOS_WIFI_MIN_FREE_INTERNAL` and `DUNEOS_WIFI_MIN_LARGEST_BLOCK`. A board that declares neither keeps 56320 B and 16384 B. The refusal is unchanged: `-ENOMEM` and one warning, never an ESP-IDF abort. `wifi_static_rx_buffers` sets the static receive buffer count the same way.

## Addendum (2026-12-22): one stack start, any link, `eth0` on the registry (NET-CORE-02a)

- **One start, whoever comes first.** `netdev_stack_start()` is the single entry and is safe against concurrent callers: one caller runs `hal_lwip_start()`, the others wait for its outcome and, if it failed, one of them retries. `hal_lwip_start()` itself returns 0 without a second `tcpip_init` when a TCP/IP thread already runs (`sys_thread_tcpip(LWIP_CORE_IS_TCPIP_INITIALIZED)`), which covers `esp_netif_init()` of the Ethernet HAL. `drv_eth.c` calls `netdev_stack_start()` before the HAL; if it fails, `/dev/eth0` is not registered and one error is logged.
- **"A link is built", not "WiFi is built".** `CONFIG_DUNEOS_NET` is `y` exactly when `CONFIG_DUNEOS_DRV_WIFI` or `CONFIG_DUNEOS_DRV_ETH` is. The registry, the ioctl face, the call-time permission, `netmem`, the socket bridge, the socket exports, `duneos_netif_wait_ip` and the real `getifaddrs` family follow it; `drv_wifi.c`, `wifi_netif.c`, `wifi_ap_netif.c` and the `duneos_wifi_*` rows stay under WiFi, and `netdev_nosocket.c` is built only with no link at all. `symcheck.py` and `capability_map.py` read the same condition.
- **`eth0` is a registry interface.** `eth_netif.c` registers it as `NETDEV_ETHERNET`, non-transient, with the kernel defaults (DHCP, metric 100, MTU 1500, the HAL's MAC), written against a data-path seam in `hal_eth.h` (receive callback, transmit, link events, MAC) that names no SDK type. A carrier change touches only the carrier and the DHCP client; the method, static address, netmask, metric, administrator gateway and index an `ifup` stanza set are the registry's and survive any number of unplugs. The plain ESP32's HAL runs on it since 2026-12-26, with an administrative down that stops the controller, and frames enter through `netdev_rx_split()`: up to two parts, copied once, into a buffer of the frame's size and not of the pool's (1494 bytes, twice for a full frame).
- **Linux faces.** `SIOCETHTOOL` (0x8946) with `ETHTOOL_GLINK` answers 1 or 0 from the carrier of any registered interface, through `ifr_data` (offset 16 in `struct ifreq`, size unchanged), validated as a writable app pointer first. `SIOCGIFHWADDR` keeps answering `eth0` from the registry. `/dev/eth0`, `ETH_GET_*` and `duneos_eth_get_info` are deprecated (no Linux equivalent, ADR 083 section 4); no command uses them.
- **Gateway rule amended.** The 2026-12-20 addendum dropped an administrator gateway as soon as the address went. For an interface that is not transient and is on DHCP, it is now kept as a pending route while the interface has no address (carrier lost, lease released): it routes nothing and is dropped only when a lease arrives whose subnet does not contain it. Static addresses already held; a transient interface (`ap0`) and an explicit method or address change still clear it. This is what lets one `iface eth0 inet dhcp` stanza with a `gateway` apply once and hold across a replug.
- `DUNEOS_ABI_VERSION` 17, additive.

## Addendum - the services over the netdev layer (NET-SVC-01)

The kernel keeps the mechanism and three userspace programs hold the policy, each over a Linux name and file format (ADR 083).

- **The AP security request.** `duneos_wifi_ap_start()` takes key management, pairwise cipher and PMF in three bit fields of `flags` (ABI 21), mapped to a `hal_wifi_ap_sec_t` by `wifi_ap_auth.c` and to the ESP-IDF fields only inside `hal_wifi.c`. A combination that cannot exist gives `-EINVAL` (TKIP with SAE, SAE without PMF required), a mode the radio or build lacks `-ENOTSUP` (SAE without `CONFIG_ESP_WIFI_SOFTAP_SAE_SUPPORT`, GCMP without `SOC_WIFI_GCMP_SUPPORT`, any AP on the hosted backend). Flags of 0 are what every earlier caller got. `duneos_wifi_ap_status_t` reports the key management and cipher in former reserved bytes.
- **`hostapd`** owns the link of `ap0`. With no static address on `ap0` it starts the access point with the built-in 192.168.4.1/24 and pool; with a static method set by `ifup` it starts `DUNEOS_WIFI_AP_LINK_ONLY` and the address is ifupdown's. If `ifup` addresses `ap0` after a built-in start, `hostapd` restarts the link `LINK_ONLY` within 2 s.
- **`ifup`, `ifdown`, `networking`** apply `/etc/network/interfaces` through `SIOCSIFADDR`, `SIOCSIFNETMASK`, `SIOCSIFMETHOD`, `SIOCSIFMETRIC`, `SIOCADDRT` and `SIOCSIFFLAGS`, all under `NET_ADMIN`; `ifdown wlan0` is the administrative down of the addendum above, and `ifup wlan0` followed by `iw reconnect` brings the station back.
- **`dnsmasq`** never sets an address. It starts the kernel DHCP server (`SIOCSDHCPSTART`) only on an interface whose address ifupdown applied (the interface is listed in `/tmp/state/ifstate` and its method is static), and answers `EADDRNOTAVAIL` for any other address: the built-in access-point addressing is a static address too (192.168.4.1), so the method alone cannot tell the two apart.
- The control plane is ADR 044's: text verbs over `duneos_send`, state in `/tmp/state/<name>`, no secret in a state file, a log or an argv. The passphrase lives in `/data/hostapd/hostapd.conf`, readable by every app with `FS_READ` (ADR 046/047); a per-path rule is a follow-up.
