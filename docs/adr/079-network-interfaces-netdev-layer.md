# ADR 079 — Network interfaces: one netdev layer in the kernel, policy in userspace

Status: Accepted 2026-12-20. Extends [ADR 013](013-network-architecture.md); the kernel/userspace split follows [ADR 009](009-driver-boundary.md).

## Context

Each link driver (WiFi station, soft AP, Ethernet) built and drove its own lwIP `struct netif`, picked its own default route and answered its own ioctls. An app could not list interfaces, set an address or run a DHCP server on a chosen link without a link-specific call. Worse, a request passed to the TCP/IP thread lived on the calling task's stack: a caller that timed out or was killed left lwIP pointing at freed memory.

## Decision

1. **A registry, in the kernel.** `netdev.c` holds a static table of at most four named interfaces (`wlan0`, `ap0`, `eth0` and `lo`; `lo` is lwIP's own loopback interface, listed read-only when the stack has one, and no setter or frame path reaches it). A link driver registers a `netdev_desc_t` (name, type, MAC, MTU, metric, address method, transmit callback, flags) and reports carrier. The registry owns the lwIP `struct netif` lifecycle (add, address, up, down, remove) on the TCP/IP thread, the flags, the address, mask, gateway and metric, the address method (none, DHCP, static), the DHCP server settings and the packet counters. A driver never touches lwIP for these.
2. **Mechanism in the kernel, policy in userspace.** The kernel offers addresses, flags, methods, routes and servers. Which link to use, which network to join and when to serve DHCP is decided by daemons and configuration.
3. **The default route** is the usable interface (carrier, address, gateway) with the lowest metric; a tie goes to the earliest registered. A default that ESP-IDF itself set and that is still usable is left alone.
4. **The face for apps is Linux's.** Flag, address, netmask, MTU, hardware address and metric requests, `SIOCADDRT`/`SIOCDELRT` for the default route (`SIOCSIFFLAGS` answers `EOPNOTSUPP`; interfaces are enumerated by `getifaddrs`, there is no `SIOCGIFCONF`), on any socket descriptor; `getifaddrs`, `freeifaddrs`, `if_nametoindex`, `if_indextoname` exported; `SIOCDEVPRIVATE + 0..5` for what Linux does elsewhere (method, DHCP server start and stop, lease, default route). Layouts (ILP32, offsets in bytes): `ifreq` 32 (`ifr_name` 0, `ifr_ifru` 16); `ifaddrs` 28 (`ifa_next` 0, `ifa_name` 4, `ifa_flags` 8, `ifa_addr` 12, `ifa_netmask` 16, `ifa_dst` 20, `ifa_data` 24); `rtentry` 84 (`rt_pad1` 0, `rt_dst` 4, `rt_gateway` 20, `rt_genmask` 36, `rt_flags` 52, `rt_pad2` 54, `rt_pad3` 56, `rt_pad4` 60, `rt_metric` 64, `rt_dev` 68, `rt_mtu` 72, `rt_window` 76, `rt_irtt` 80); `if_stats` 32 (eight counters at 0, 4, ... 28). `socket_abi_freeze.c` freezes the kernel structs against the real headers, and `tests/host/test_netdev_layout.c` compares every one of these offsets between the kernel structs and the app headers (`<net/if.h>`, `<ifaddrs.h>`, `<net/route.h>`), so the two cannot drift.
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
