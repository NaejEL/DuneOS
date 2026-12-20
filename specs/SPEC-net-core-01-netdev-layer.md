Status: APPROVED (orchestrator, owner autonomy mandate of 2026-12-20; drafted by factory-planner after the owner's design corrections)
Blocking questions: none
Priority: 2
Files scope: specs/SPEC-net-core-01-netdev-layer.md, kernel/duneos_kernel/include/duneos/abi.h, kernel/duneos_kernel/include/duneos/wifi.h, kernel/duneos_kernel/include/duneos/net.h, kernel/duneos_kernel/include/duneos/net_stack.h, kernel/duneos_kernel/include/duneos/netdev.h, kernel/duneos_kernel/include/duneos/hal_lwip.h, kernel/duneos_kernel/src/drivers/net/drv_wifi.c, kernel/duneos_kernel/src/drivers/net/wifi_netif.c, kernel/duneos_kernel/src/drivers/net/wifi_netif.h, kernel/duneos_kernel/src/drivers/net/wifi_ap_netif.c, kernel/duneos_kernel/src/drivers/net/wifi_ap_netif.h, kernel/duneos_kernel/src/drivers/net/netdev*.c, kernel/duneos_kernel/src/drivers/net/netdev*.h, kernel/duneos_kernel/src/drivers/net/socket_abi_freeze.c, kernel/duneos_kernel/src/vfs/vfs_socket.c, kernel/duneos_kernel/src/fs_perm.c, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/Kconfig, arch/xtensa_esp32s3/hal/hal_lwip_dhcps.c, arch/xtensa_esp32s3/hal/lwip_start_idf.c, sdk/net/include/posix/**, apps/system/bin/ifconfig/**, apps/user/ap_smoke/**, tools/dbt/capabilities.py, tools/dbt/capability_map.py, tools/dbt/symcheck.py, tools/dbt/posix_profile.yaml, tools/dbt/posix_probe.json, tools/dbt/libc_layout.json, tests/host/Makefile, tests/host/.gitignore, tests/host/test_netdev*.c, tests/host/test_lwip_dhcps.c, tests/host/test_wifi_ap.c, tests/host/test_wifi_netif.c, tests/host/test_drv_wifi.c, tests/host/test_wifi_hosted.c, tests/host/test_vfs_socket.c, tests/host/test_fs_perm.c, tests/host/stubs/**, tests/host/stubs_hosted/**, tests/board/**, tools/dbt/tests/**, .github/workflows/ci.yml, docs/**, mkdocs.yml, ROADMAP.md, CHANGELOG.md, CLAUDE.md, project/port-inventory.md, project/legacy-audit.md, apps/user/posix_suite/**, tests/board/posix-suite.yaml, .knowledge/**
Depends on: WIFI-AP-01 (merged, PR #264)
Delivered when: the verifier approves AC1-AC24, and before merge the LEG-37 run (AC25) passes on the CardPuter (USB 3-2), the T-Embed (USB 3-4) and the Guition JC4880P443C (USB 3-1, its station interface moves too), and the kill loop (AC26) and the RAM record (AC27) pass on the CardPuter. The kincony-A16 is not on the bench: this spec does not touch its Ethernet path (that is NET-CORE-02), and its build gate is AC1.
Verified: factory-run-20261220-034215

Not in scope: every bspgen-generated file, `dependencies.lock`, `boards/**`, `profiles/**`, `apps/system/wifi_daemon/**`, `apps/system/bin/iw/**`, `libdune/**`, `kernel/duneos_kernel/src/drivers/net/drv_eth.c`, `arch/xtensa_esp32/**`, `third_party/**`.

# SPEC — NET-CORE-01: one network-interface layer (netdev) under every link, WiFi migrated onto it

## Context

- **Owner direction (2026-12-20).**
- Network configuration follows the Linux split ([ADR 019](docs/adr/019-linux-device-interface-semantics.md): copy Linux where an equivalent exists). The kernel provides mechanisms: named interfaces, addressing, routes, a query surface. Userspace daemons and declarative config files provide policy. Apps are ordinary socket programs that don't care about the link.
- The model is link-agnostic: WiFi station, WiFi AP, Ethernet, and later PPP/modem or USB networking each register an interface of the same shape.
- This spec is the kernel layer. NET-SVC-01 is the policy (daemons, config). NET-CORE-02 moves Ethernet onto this layer.
- **What exists today.**
- Station: `wifi_netif.c` owns a static lwIP `struct netif` named `wl`.
  - It makes itself the default netif at attach (`wifi_netif.c` `netifapi_netif_set_default`, unconditionally).
  - It starts the DHCP client on every association (`on_wifi_event`, `HAL_WIFI_EVENT_STA_CONNECTED`).
- AP: `wifi_ap_netif.c` (WIFI-AP-01) adds and removes a second static netif `ap`.
  - It has a fixed 192.168.4.1/24 address and pool .2-.9.
  - The DHCP server goes through `hal_lwip_dhcps_start/stop/lease`, whose one global `s_dhcps` serves a single interface (`hal_lwip_dhcps.c`).
- Ethernet: `drv_eth.c` calls `duneos_hal_eth_*`. `arch/xtensa_esp32/hal/hal_eth.c` still uses `esp_netif`: `esp_netif_init`, `ESP_NETIF_DEFAULT_ETH` and esp_netif's DHCP client.
- The query surface is per link:
  - `duneos_wifi_get_info` and `duneos_eth_get_info` fill `duneos_net_info_t` (`net.h`);
  - `ifconfig` prints a hard-coded `wlan0` line and opens `/dev/eth0` for the link status;
  - no enumeration exists.
- `duneos_net_stack_up()` (`net_stack.h`) is true only once `duneos_wifi_init()` has run (`drv_wifi.c:76`).
- The socket exports sit inside `#ifdef CONFIG_DUNEOS_DRV_WIFI` (`symbols.c:973-1015`).
- **Dead-stack defect (found by the WIFI-AP-01 verifier).**
- `wifi_ap_netif.c` and `wifi_netif.c` call `netifapi_*` from the caller's task.
- `hal_lwip_dhcps.c` calls `tcpip_api_call` with a `struct dhcps_call` on the caller's stack.
- If the supervisor deletes the caller while it waits (forced stop after `DUNEOS_STOP_GRACE_MS`, app watchdog), lwIP's TCP/IP thread later writes into the freed stack and signals the dead task's completion. The reap path is `supervisor.c:1213`, `osal_task_delete`, then reuse of `stack_mem`.
- `duneos_supervisor_io_enter` only defers a forced stop (≤ `DUNEOS_STOP_DEFER_MAX_MS`). It does not cover the immediate exits (codes 125-127, `duneos_supervisor_exit_is_immediate`).
- The socket layer has the same pattern (lwIP `api_msg` on the caller's stack). It is recorded here, not fixed.
- **ABI.**
- `DUNEOS_ABI_VERSION` is 12, string "0.12.0" (`abi.h:96-97`).
- Permission bits 0-13 are taken (`abi.h:125-138`); `DUNEOS_PERM_NET_RAW` and `DUNEOS_PERM_TIME` set the precedent for a narrower network bit.
- App POSIX headers live in `sdk/net/include/posix/` (`sys/socket.h`, `netinet/in.h`, `arpa/inet.h`, `netdb.h`). There is no `<ifaddrs.h>` and no `<net/if.h>`.
- **Board capabilities** (`tools/dbt/capabilities.py:246`): `wifi` is a marker on `board_key: ["wifi"]`. There is no generic network capability and no Ethernet capability, although `kincony-A16/board.yaml` declares `network:` (LAN8720 RMII) and `wifi: true`.

## Scope

1. **netdev registry** (kernel-internal `duneos/netdev.h` and `drivers/net/netdev*.c`).
 - Every link driver registers a named interface with the same operations: transmit, receive into the stack, carrier, MAC, MTU.
 - The registry owns everything link-independent:
   - the lwIP `struct netif` lifecycle;
   - the interface index;
   - flags (`IFF_UP`, `IFF_RUNNING`, `IFF_BROADCAST`, `IFF_LOOPBACK`, `IFF_MULTICAST`);
   - IPv4 address, netmask and gateway;
   - metric;
   - the addressing method;
   - the DHCP server attachment;
   - statistics: rx/tx packets, bytes, errors, dropped.
 - Interface type is an enum with room to grow: `loopback`, `ethernet`, `wifi_sta`, `wifi_ap`, `ppp`, `usb`.
 - Names follow Linux: `wlan0` (station), `ap0` (soft-AP), `eth0` (used by NET-CORE-02), `lo` (lwIP's loopback netif, listed if one exists).
 - Storage is static: the table holds a named constant number of entries, at least 4 (wlan0, ap0, eth0, lo).
2. **Addressing mechanisms, attachable to any interface.**
 - Method `none`, `dhcp` (lwIP's DHCP client, started on carrier-up and stopped on carrier-down) or `static` (address/netmask/gateway).
 - A DHCP server per interface (pool first/last, an option to offer the interface's address as router).
 - Kernel defaults keep today's behaviour with no daemon running: `wlan0` is `dhcp` with metric 600, and `ap0` is `none`.
 - **Named deviation:** on Linux the DHCP client is a userspace program. Here it is lwIP's, enabled by the method.
3. **Default route.**
 - The default netif is the lowest-metric interface that has carrier, an address and a gateway. Ties go to the earliest registered.
 - It is recomputed on every carrier, address, gateway or metric change. The WiFi station no longer forces itself default.
 - Only the default route is supported: `SIOCADDRT`/`SIOCDELRT` with a destination other than 0.0.0.0/0 return `-ENETUNREACH`… see AC14 for the exact errno. The design leaves room for a table (NAT and forwarding are out of scope).
4. **Query and control surface for userspace (Linux shapes).**
 - `getifaddrs`/`freeifaddrs` (`<ifaddrs.h>`): one entry per interface. `ifa_addr` is AF_INET, or NULL with no address. `ifa_data` points to `struct duneos_if_stats`. The list is allocated like `getaddrinfo`'s and released by the reap if the app never frees it.
 - `if_nametoindex`/`if_indextoname` (`<net/if.h>`).
 - `ioctl` on any socket fd with `struct ifreq`. The numbers are Linux's.
   - Read: `SIOCGIFFLAGS`, `SIOCGIFHWADDR`, `SIOCGIFADDR`, `SIOCGIFNETMASK`, `SIOCGIFMTU`, `SIOCGIFINDEX`, `SIOCGIFMETRIC`.
   - Write: `SIOCSIFADDR`, `SIOCSIFNETMASK`, `SIOCSIFMETRIC`, `SIOCADDRT`/`SIOCDELRT` (`struct rtentry`, default route of one interface).
 - Named DuneOS deviations, in the private range `SIOCDEVPRIVATE`..+15:
   - get/set addressing method;
   - DHCP server start/stop/leases;
   - read the current default route (interface and gateway).
 - Permissions: the reads need `DUNEOS_PERM_NET`. Every write and the DHCP calls need a new bit, `DUNEOS_PERM_NET_ADMIN` (`1u << 14`, Linux `CAP_NET_ADMIN`), checked at call time. Without it the call returns -1/`EPERM` with one `klog_w`.
5. **lwIP requests survive the caller (dead-stack fix).**
 - Every request the netdev layer and `hal_lwip_dhcps.c` hand to the TCP/IP thread uses memory and a completion owned by the driver, never the caller's stack or a per-thread semaphore.
 - The caller's wait is bounded by a named constant. When it times out, the call returns `-ETIMEDOUT` and the request stays owned by the driver.
 - While an abandoned request is pending, a new one returns `-EBUSY` until the TCP/IP side completes it.
 - No lock is held across the wait that a deleted caller would leave taken.
6. **WiFi migrated.**
 - `wifi_netif.c` and `wifi_ap_netif.c` become link drivers of the registry.
 - `ap0` is listed from WiFi init onwards on a radio that can host an AP. `IFF_UP` and `IFF_RUNNING` are clear while the AP link is down.
 - An address or DHCP server set on `ap0` through the ioctls survives an AP stop and start.
 - The WIFI-AP-01 API keeps its signatures and behaviour (owner pid, reap, `-EBUSY`, `-EADDRINUSE`, pre-flight), with one additive flag, `DUNEOS_WIFI_AP_LINK_ONLY`:
   - with the flag, the start brings the link up and touches no address or DHCP state;
   - without it, the start applies the WIFI-AP-01 defaults (192.168.4.1/24, pool .2-.9, no router) through the generic mechanisms, and its stop removes them.
7. **Link-agnostic waits.**
 - `duneos_netif_wait_ip` returns as soon as a default route exists (any link). It returns -1 at once when no interface is registered.
 - `duneos_wifi_get_info` stays STA-only.
8. **`ifconfig`.**
 - It lists every interface from `getifaddrs` in a Linux-like layout: name, flags, `inet`/`netmask`, `ether`, rx/tx counters. It keeps the `ssid`/`signal` line for `wlan0` and the link line for an Ethernet interface.
 - It ends with one `default via <gw> dev <if>` line, or `no default route`.
 - `ifconfig <name>` shows one interface. No setting form.
9. **Capabilities** (`tools/dbt/capabilities.py`):
 - a `net` marker, true when the board declares `wifi: true` or a non-empty `network:` list;
 - an `eth` marker on `network:`;
 - `wifi` unchanged.
10. **ABI and docs.**
  - `DUNEOS_ABI_VERSION` goes to the next free number (13 unless something lands first). It is additive: new exports, the new flag, the new bit, the new structs with frozen layouts (`socket_abi_freeze.c`).
  - A new ADR at the next free number (079: 077 and 078 were taken on `main`): "Network interfaces: one netdev layer in the kernel, policy in userspace".
  - Plus ADR 013 addendum pointers, `docs/dev` networking pages, `docs/dev/abi.md`, the POSIX conformance page, CHANGELOG, ROADMAP, `project/port-inventory.md` rows, and CLAUDE.md where it lists `net/`.
11. **Builder rules.**
  - Never `git commit --amend`.
  - `git add`/commit before any test that reads the index.
  - `git submodule update --init` if the worktree lacks submodules.
  - No WiFi credential in any file, commit, log or argv.
  - Never read or print `/data/wifi/known.yaml` or `/etc/wifi/known.yaml`.
  - No sound on boards.
  - `docs/` is product documentation (no ticket IDs).

## Acceptance criteria

### Build and seams
- [ ] AC1 — **Builds.**
- `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for m5stack-cardputer, lilygo-t-embed-cc1101, guition-jc4880p443c and kincony-A16.
- `python3 tools/dbt.py buildall` passes.
- CI kernel builds are green.
- [ ] AC2 — **Confinement.**
- `test_wifi_driver_portable.py`, `test_lwip_confinement.py` and `test_esp_vfs_allowlist.py` pass. The new netdev files are in the portable set.
- No file under `kernel/` names `dhcps_`/`dhcpserver` or includes `esp_*.h`.
- The PR records one negative case per test (a crafted forbidden include is caught).

### Registry, addressing, routes
A new suite, `tests/host/test_netdev.c`, compiles the shipped netdev sources against the lwIP stubs and fake link drivers. It runs under `make -C tests/host test`, and its binary is in `.gitignore`. Each AC below is one named case.
- [ ] AC3 — **Enumeration.**
- Three fake links register (`wlan0` wifi_sta, `ap0` wifi_ap, `eth0` ethernet).
- `getifaddrs` returns three entries with those names, distinct indexes and correct flags.
- `if_nametoindex("ap0")` round-trips through `if_indextoname`.
- Registering past the table size returns `-ENOSPC`.
- [ ] AC4 — **Default route by metric.**
- `eth0` (metric 100) and `wlan0` (600) both have carrier, an address and a gateway: the default is `eth0`.
- Carrier loss on `eth0` makes it `wlan0`.
- Carrier back gives `eth0` again.
- An interface with no gateway never becomes default.
- Equal metrics: the earliest registered wins.
- [ ] AC5 — **Methods.**
- `dhcp` starts the fake DHCP client on carrier-up and stops it on carrier-down.
- `static` sets the address, netmask and gateway and starts no client.
- `none` clears the address.
- Switching from `dhcp` to `static` stops the client.
- [ ] AC6 — **DHCP server per interface.**
- Servers start on two fake interfaces with different pools. Stopping one leaves the other serving.
- A pool outside the subnet, or one containing the interface's own, network or broadcast address, returns `-EINVAL`.
- A second start on the same interface returns `-EBUSY`.
- The router option is offered only when asked.
- [ ] AC7 — **Statistics.** N frames through a fake link's rx and tx raise `rx_packets`/`tx_packets` by N and the byte counters by the summed lengths. A refused tx raises `tx_errors`.
- [ ] AC8 — **Subnet overlap.** Configuring an address whose subnet overlaps another interface's returns `-EADDRINUSE`. This generalises WIFI-AP-01's check.
- [ ] AC9 — **Wait.**
- `duneos_netif_wait_ip(10)` returns 0 once any interface becomes default.
- It returns -1 when only `ap0` (no gateway) has an address.
- It returns -1 at once with no interface registered.

### Userspace surface
- [ ] AC10 — **ioctls.** `tests/host/test_vfs_socket.c` (or a new `test_netdev_ioctl.c`) drives each listed `SIOC*` through the socket fd path.
- Each read fills `struct ifreq` as Linux does.
- Each write changes the registry.
- An unknown interface name returns -1/`ENODEV`.
- An unknown request is still passed to lwIP (`FIONBIO` keeps working).
- [ ] AC11 — **NET_ADMIN at call time.**
- Every write ioctl and DHCP request from a task whose manifest lacks `DUNEOS_PERM_NET_ADMIN` returns -1/`EPERM` and logs exactly one `klog_w`. The reads succeed with `DUNEOS_PERM_NET` alone.
- `test_perm_bits_match_abi.py` passes with the new bit.
- The permission table in the docs lists it.
- [ ] AC12 — **getifaddrs reap.** A fake task that never calls `freeifaddrs` has its list released by the reap entry (count returned, as `duneos_sock_task_reap` does for `getaddrinfo`).
- [ ] AC13 — **Layouts frozen.** `socket_abi_freeze.c` and a host case assert `sizeof`/`offsetof` of `struct ifreq`, `struct ifaddrs`, `struct rtentry` (the fields used) and `struct duneos_if_stats`. The values are recorded in the new ADR, and `dbt libc-layout` / `test_libc_layout.py` pass.
- [ ] AC14 — **Route ioctls.**
- `SIOCADDRT` with destination 0.0.0.0/0 sets that interface's gateway.
- Any other destination returns -1/`ENOTSUP`.
- `SIOCDELRT` clears the gateway.
- The private "default route" read returns the interface and gateway chosen by AC4's rule.
- [ ] AC15 — **POSIX headers.**
- An app including `<ifaddrs.h>` and `<net/if.h>` builds and links: `ifconfig` uses them, and `symcheck` resolves `getifaddrs`, `freeifaddrs`, `if_nametoindex` and `if_indextoname`.
- `test_posix_inventory.py` passes, with the conformance page listing the four names.

### Dead-stack fix
- [ ] AC16 — **No caller memory reaches lwIP.**
- A host case runs every netdev and DHCP-server entry, and every AP start/stop path, from a pthread whose stack is a test-owned buffer (`pthread_attr_setstack`).
- The lwIP stubs (`netifapi_*`, `tcpip_api_call`, `tcpip_callback`) record every pointer and semaphore they receive.
- No recorded pointer lies inside that buffer, and none is a per-thread semaphore.
- The PR records the negative case: the case fails on the pre-fix `hal_lwip_dhcps.c`.
- [ ] AC17 — **Abandoned request.**
1. The stub queues a request without running it, and the fake semaphore times out.
2. The call returns `-ETIMEDOUT`.
3. The test fills the caller's stack buffer with a poison pattern and then runs the queued request.
4. The pattern is intact afterwards.
5. A request issued before completion returns `-EBUSY`; one issued after returns 0.
6. No call blocks beyond the bound.
- [ ] AC18 — **Same for `hal_lwip_dhcps.c`.** `tests/host/test_lwip_dhcps.c` compiles the shipped `hal_lwip_dhcps.c` against a stub `dhcpserver` and `tcpip`, runs AC16/AC17's checks, and asserts one server instance per netif (two netifs give two `dhcps_new`).

### WiFi on the registry
- [ ] AC19 — **No regression.**
- `test_wifi_ap.c`, `test_wifi_netif.c`, `test_drv_wifi.c` and `test_wifi_hosted.c` pass.
- Every case that existed on `origin/main` at 8047c04e still exists under its name; a changed case differs only in fixture setup. The verifier diffs the case list.
- [ ] AC20 — **`ap0` persistence.**
- `ap0` is listed after WiFi init with `IFF_UP` clear.
- A `DUNEOS_WIFI_AP_LINK_ONLY` start sets `IFF_UP|IFF_RUNNING` with no address and no DHCP server.
- An address and DHCP server then set by ioctl survive `duneos_wifi_ap_stop` and a new LINK_ONLY start.
- A start without the flag applies 192.168.4.1/24 and pool .2-.9, and its stop removes them.
- [ ] AC21 — **Station not forced default.**
- With `wlan0` and a fake `eth0` (metric 100) both up with a gateway, a `wlan0` association leaves `eth0` default.
- With `wlan0` alone, `wlan0` becomes default, as today.
- [ ] AC22 — **Stack start independent of WiFi.** `duneos_net_stack_up()` is true once any link driver has started lwIP. A pytest on the index asserts it is no longer defined in `drv_wifi.c`.

### Tools, capabilities, docs
- [ ] AC23 — **ifconfig and capabilities.**
- A host test of ifconfig's pure formatting unit prints the expected lines for a fixed `getifaddrs` fake (wlan0 up with an address, ap0 down, a default route line).
- `tools/dbt/tests/test_net_capability.py` builds, in `tmp_path`, board.yaml fixtures with `wifi: true` only, `network:` only, both, and neither, and asserts `net`/`eth`/`wifi` for each.
- [ ] AC24 — **ABI and docs.**
- `abi.h`: the version is one above base, the string minor matches, and an additive history bullet names the exports, the flag and the bit. `docs/dev/abi.md` matches.
- The new ADR exists and is listed in `docs/adr/README.md`.
- `test_wiki_is_product_docs.py` and `dbt port-inventory --check` pass.
- The CI pytest `FLOOR` is raised by the new count, with a comment.
- The socket-layer stack instance is a new open row in `project/legacy-audit.md` and ROADMAP §5.

### Board runs
- [ ] AC25 — **LEG-37.** On the CardPuter (3-2), the T-Embed (3-4) and the Guition (3-1), default profiles, 3 cold boots each:
- the launcher (or the shell on the headless Guition) is reached;
- `ifconfig`, `iw scan`, `iw status`, `ps` and `free` each run;
- `klog` shows no stack canary, end-of-stack watchpoint or task-watchdog report.

On the T-Embed, wifi_daemon's existing known network gives `wlan0` an address, and `ifconfig` prints `default via … dev wlan0`. The PR records the transcripts.
- [ ] AC26 — **Kill loop.** On the CardPuter, 20 iterations of `start ap_smoke duneos-kill-test --open` immediately followed by `kill ap_smoke`, as a checked-in `tests/board/*.yaml` script with no PSK. Afterwards:
- no reboot;
- `klog` has no alert;
- one more `ap_smoke` start serves `GET /`;
- `free` (internal) is within 1 KiB of its value before the loop.
- [ ] AC27 — **RAM.** The PR records `free` (internal free, largest block) on the CardPuter at idle and after WiFi init, before and after this change. The static growth of the registry is stated in bytes, and the idle drop is at most 1 KiB. WIFI-AP-01's AC23 measurement is taken here if it is still pending, and the measured AP cost replaces the 16 KiB `WIFI_AP_MIN_FREE_INTERNAL` placeholder.

## Out of scope
- Ethernet's migration, one lwIP start for every link, and socket exports on boards without WiFi: NET-CORE-02.
- Daemons, config files, the `ap` CLI and the settings app: NET-SVC-01.
- Forwarding, NAT, a routing table beyond the default route, IPv6, `SO_BINDTODEVICE`, netlink, interface events pushed to userspace.
- PPP, USB networking, mDNS.
- `SIOCSIFFLAGS` (admin up/down) on WiFi interfaces: their link is driven by the WiFi API. The call returns -1/`EOPNOTSUPP`.
- Fixing the socket layer's `api_msg` on the caller's stack: recorded only.
- `wifi_daemon`, `iw`, `libdune/`, `boards/**`, `profiles/**`, generated files.

## Risks
- **LEG-37 on three boards.** The default-route rule, the DHCP start point and the netif lifecycle change for every WiFi board, including the hosted-radio Guition. AC25 runs all three.
- **ESP-IDF's netif callbacks.** Esp_netif (still used by Ethernet until NET-CORE-02) and the kernel's registry share one lwIP. On the kincony, a registry recomputing the default route could fight esp_netif's own default handling. The kincony is not on the bench, so NET-CORE-01 must leave any netif it does not own untouched as the default unless it has a lower metric. NET-CORE-02 removes the question.
- **Bounded waits change timing.** A request that times out returns `-ETIMEDOUT` where it used to block. Callers that retried forever (wifi_daemon's connect path) see a new errno. The bound must be well above the TCP/IP thread's worst latency.
- **RAM.** Static registry, stats counters, and one request block per concurrent request on the no-PSRAM CardPuter (~45 KiB WiFi + lwIP already). AC27 measures it.
- **Permission split.** Apps that call none of the new write ioctls are unaffected. `ap_smoke` keeps working on `NET` (the AP calls stay under `NET`).

## Open questions (defaults taken)
- Q1 — Interface names: Linux (`wlan0`, `ap0`, `eth0`, `lo`), or lwIP's (`wl0`, `ap0`)?
Default: Linux names. `ifconfig` already prints `wlan0`, and ADR 019 asks for Linux shapes.
- Q2 — Control surface: BSD `SIOC*` ioctls on a socket, a netlink-like message channel, or DuneOS calls?
Default: `SIOC*` with Linux numbers plus named private ioctls. It is what net-tools uses on Linux, and it adds no new mechanism.
- Q3 — Who may change addressing: any `NET` app, or a new `NET_ADMIN` bit?
Default: `NET_ADMIN` (bit 14), on the `NET_RAW` precedent. Linux gates the same calls on `CAP_NET_ADMIN`.
- Q4 — Is the DHCP client a kernel method or a userspace program?
Default: a kernel method (lwIP's client), named as a deviation. A userspace client would cost a resident app on boards with no daemon.
- Q5 — Does `ap0` exist while the AP is down?
Default: yes, listed down. A config daemon can then set its address before the link comes up, as on Linux.
- Q6 — Routes beyond the default?
Default: no. Only the default route plus a read of it; the registry keeps per-interface gateways so a table can be added later without changing the ioctls.
- Q7 — Stats source: lwIP MIB2 counters or registry counters?
Default: registry counters in the link rx/tx paths. MIB2 needs `LWIP_STATS`, which costs RAM on every board.
- Q8 — Where does the dead-stack fix belong?
Default: here, not in NET-SVC-01. Every request of the new layer goes through it, and fixing the old paths first would be done twice.
