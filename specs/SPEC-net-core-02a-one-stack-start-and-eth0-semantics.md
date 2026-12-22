Status: APPROVED (owner launched NET-CORE-02a 2026-12-22; orchestrator kept every default, Q4 (b) not taken)
Blocking questions: none
Priority: 4
Files scope: tests/host/test_drv_wifi.c, specs/SPEC-net-core-02a-one-stack-start-and-eth0-semantics.md, specs/SPEC-net-core-02-ethernet-on-netdev.md, kernel/duneos_kernel/include/duneos/abi.h, kernel/duneos_kernel/include/duneos/net.h, kernel/duneos_kernel/include/duneos/net_stack.h, kernel/duneos_kernel/include/duneos/netdev.h, kernel/duneos_kernel/include/duneos/hal_eth.h, kernel/duneos_kernel/include/duneos/hal_lwip.h, kernel/duneos_kernel/include/duneos/eth_ioctl.h, kernel/duneos_kernel/src/drivers/net/drv_eth.c, kernel/duneos_kernel/src/drivers/net/eth_netif.c, kernel/duneos_kernel/src/drivers/net/eth_netif.h, kernel/duneos_kernel/src/drivers/net/netdev*.c, kernel/duneos_kernel/src/drivers/net/socket_abi_freeze.c, kernel/duneos_kernel/src/vfs/vfs_socket.c, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/CMakeLists.txt, arch/xtensa_esp32s3/hal/lwip_start_idf.c, arch/xtensa_esp32s3/arch.cmake, arch/riscv32/arch.cmake, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/include/duneos/socket.h, kernel/duneos_kernel/include/duneos/wifi.h, docs/adr/013-network-architecture.md, project/roadmap/**, sdk/net/include/posix/**, apps/system/bin/ifconfig/**, tools/dbt/symcheck.py, tools/dbt/capability_map.py, tests/host/Makefile, tests/host/.gitignore, tests/host/test_eth_netif.c, tests/host/test_net_ethonly.c, tests/host/test_drv_eth.c, tests/host/test_netdev*.c, tests/host/test_vfs_socket.c, tests/host/stubs/**, tests/board/net-core-02a*.yaml, tools/dbt/tests/**, .github/workflows/ci.yml, docs/dev/**, docs/adr/079-network-interfaces-netdev-layer.md, mkdocs.yml, ROADMAP.md, CHANGELOG.md, CLAUDE.md, project/port-inventory.md, .knowledge/**
Depends on: NET-CORE-01 (on main: the registry, `netdev_stack_start`, `SIOCGIFHWADDR`, ADR 079). ADR 083 (on main, Status Proposed) is cited for the `/dev/eth0` decision. NET-SVC-01 (`ifup`/`networking`, approved, not on main) is not required. See Q10.
Delivered when: the verifier approves AC1-AC14 (AC1 inside the cycle is the active board's build only, because dbt reads the board from `.duneos_board`; the builds of the T-Embed, the Guition and the kincony-A16 are run by the orchestrator before merge, together with AC15 and AC16). Then, before merge, the orchestrator runs AC15 (LEG-37 boots) and AC16 (WiFi regression) on the CardPuter (USB 3-2) and the T-Embed (USB 3-4). The kincony-A16 is not on the bench. Its only runtime change here is the stack start in `drv_eth.c` (Q2), and its build is gated by AC1. Its run is listed in ROADMAP §6 "Pending board runs" and carried by NET-CORE-02b.
Verified: factory-run-20261222-205219

Not in scope: every bspgen-generated file, `dependencies.lock`, `boards/**`, `profiles/**`, `arch/xtensa_esp32/**` (`hal_eth.c`, `hal_phy.c`, `arch.cmake`), `apps/system/wifi_daemon/**`, `apps/system/bin/iw/**`, `libdune/**`, `third_party/**`.

# SPEC — NET-CORE-02a: one lwIP start for every link, network exports on any link, `eth0` semantics on netdev, Linux faces for the wired link

## Context
This is the first half of `specs/SPEC-net-core-02-ethernet-on-netdev.md`. The owner split it on 2026-12-22 so this half can go ahead without the kincony-A16. NET-CORE-02b (`hal_eth` moved onto netdev, plus the kincony run) is the other half.

**Two stack starts that do not know about each other.**
- `netdev_stack_start()` (`kernel/duneos_kernel/src/drivers/net/netdev.c:557-570`) starts lwIP through `hal_lwip_start()`.
  - Its guard is a check-then-act on `s_up` (`:559`). Two concurrent callers can both pass it.
  - `hal_lwip_start()` calls `tcpip_init` without a check (`arch/xtensa_esp32s3/hal/lwip_start_idf.c:30-43`). Its header says a second call starts a second thread (`kernel/duneos_kernel/include/duneos/hal_lwip.h:16-21`).
- Only WiFi calls `netdev_stack_start()` today (`drv_wifi.c:306-312`).
- The plain-ESP32 Ethernet HAL starts lwIP its own way.
  - `duneos_hal_eth_init()` calls `esp_netif_init()` (`arch/xtensa_esp32/hal/hal_eth.c:76-85`).
  - It then attaches an `esp_netif` netif (`:126-159`).
  - `drv_eth.c` calls it at driver-init time (`drv_eth.c:93-112`, `DUNEOS_DRIVER_REGISTER(5, …)`).
- In ESP-IDF v6.0.1, `esp_netif_init()` starts the TCP/IP thread only when `sys_thread_tcpip(LWIP_CORE_IS_TCPIP_INITIALIZED)` is false (`~/.espressif/v6.0.1/esp-idf/components/esp_netif/lwip/esp_netif_lwip.c:552-554`).
- So on the kincony-A16 (`wifi: true` and a `network:` LAN8720, `boards/kincony-A16/board.yaml:41-50`):
  - WiFi then Ethernet gives one thread.
  - Ethernet then WiFi gives two, because `hal_lwip_start()` does not check.
  - With Ethernet alone, `duneos_net_stack_up()` (`netdev.c:113`) is never true, and the socket layer refuses (`vfs_socket.c:365`, `:635`).

**Exports gated on WiFi, not on "a network".**
- `symbols.c` compiles the lwIP includes and `vfs_socket.h` (`:33-39`), and the socket wrappers (`:852-877`), only under `CONFIG_DUNEOS_DRV_WIFI`. The same goes for:
  - the socket rows, from `bind` to `inet_pton`;
  - `duneos_netif_wait_ip` (`:1178-1219`).
- Without WiFi, `getifaddrs`, `if_nametoindex` and `if_indextoname` are stubs (`:57-76`).
- `sources.cmake:224-238` builds `netdev.c`, `netdev_ioctl.c`, `netdev_perm.c`, `netmem.c`, `vfs_socket.c` and `socket_abi_freeze.c` only with WiFi. `netdev_nosocket.c` is built otherwise.
- `vfs_socket.c:2` includes `netmem.h`.
- The tooling copies the same rule:
  - `tools/dbt/symcheck.py:42`, `:58-59` (guard `CONFIG_DUNEOS_DRV_WIFI` set from `has_wifi`);
  - `tools/dbt/capability_map.py:49`, `:60` (`NET` and `NET_ADMIN` need `CONFIG_DUNEOS_DRV_WIFI`).
- `tools/dbt/capabilities.py:183-186` `board_has_network()` already means "WiFi or a `network:` list".

**`eth0` is not in the registry.**
- The registry expects `eth0` (`netdev.h:68`, ADR 079 §1). `test_netdev.c:227` registers a fake one.
- A non-transient interface keeps its lwIP netif and its static address across carrier loss (`netdev.h:63-65`, `reconcile` at `netdev.c:413-460`).
- Carrier loss on a DHCP interface releases the lease and clears the address. An administrator gateway the address no longer contains is then dropped (ADR 079 addendum, "A gateway set by `SIOCADDRT`…").
- NET-SVC-01 (`/home/naej/repos/DuneOS.harness-wt/net-svc-01/specs/SPEC-net-svc-01-network-mode-and-web-services.md`, section "NET-CORE-02 against ADR 083") asks two things:
  - `eth0` is registered non-transient;
  - it keeps its configuration across carrier loss and replug, so that one `allow-hotplug eth0` / `iface eth0 inet dhcp|static` stanza applies once and holds.
- The policy defaults (`dhcp`, metric 100) stay kernel defaults. Policy comes from `/etc/network/interfaces`.

**`/dev/eth0` is a DuneOS invention.**
- `drv_eth.c:40-56` answers `ETH_GET_MAC` and `ETH_GET_LINK_STATUS` (`eth_ioctl.h:23-30`).
- `duneos_eth_get_info` is exported (`drv_eth.c:69-86`, `symbols.c:1225`, with a `-ENODEV` stub at `:54-56`).
- `ifconfig` opens `/dev/eth0` for the link and falls back to `duneos_eth_get_info` (`apps/system/bin/ifconfig/ifconfig.c:80-110`, `:112-118`).
- Linux has neither. The MAC is `SIOCGIFHWADDR`: DuneOS already has it (`net.h:57`, `netdev_ioctl.c:61`). The link is `IFF_RUNNING` (`net.h`, `DUNEOS_IFF_RUNNING 0x0040`) or `SIOCETHTOOL` with `ETHTOOL_GLINK`, which DuneOS lacks.
- ADR 019 makes device interfaces Linux-faithful. ADR 083 §4 allows a non-Linux name only with a written reason.

**ABI.** `DUNEOS_ABI_VERSION` is 16 (`abi.h:119`).

## Scope
1. **One stack start for every link, in any order, at most once.**
   - `netdev_stack_start()` stays the single entry point and is safe against concurrent callers.
   - `hal_lwip_start()` does not start a second TCP/IP thread when one already runs, whoever started it (`esp_netif_init`, the other link).
   - `drv_eth.c` calls `netdev_stack_start()` before `duneos_hal_eth_init()`. After that, `duneos_net_stack_up()` is true on an Ethernet-only board (Q2).
2. **"Any link" condition.**
   - Add one Kconfig symbol that is `y` exactly when `CONFIG_DUNEOS_DRV_WIFI` or `CONFIG_DUNEOS_DRV_ETH` is `y`. The builder picks the name, for example `CONFIG_DUNEOS_NET`.
   - These follow it, not WiFi:
     - the network-layer sources: `netdev.c`, `netdev_ioctl.c`, `netdev_perm.c`, `netmem.c`, `vfs_socket.c`, `socket_abi_freeze.c`;
     - the socket wrappers and socket rows of `symbols.c`;
     - `duneos_netif_wait_ip`;
     - the real `getifaddrs` / `freeifaddrs` / `if_nametoindex` / `if_indextoname`;
     - `symcheck.py`;
     - the `NET` / `NET_ADMIN` rows of `capability_map.py`.
   - These stay under WiFi: the `duneos_wifi_*` rows, `drv_wifi.c`, `wifi_netif.c`, `wifi_ap_netif.c`.
   - `netdev_nosocket.c` is built only with no link.
3. **The `eth0` link driver unit (`eth_netif.c`).** It is written against a data-path seam declared in `hal_eth.h`: rx-frame callback registration, tx, link events and MAC. The seam names no ESP-IDF type.
   - It registers `eth0` as `NETDEV_ETHERNET`, non-transient, with kernel defaults method `dhcp`, metric 100, MTU 1500, and the MAC from the HAL.
   - It maps link events to `netdev_set_carrier`, frames to `netdev_rx`, and the netdev `tx` callback to the HAL's tx.
   - Across any number of carrier transitions it keeps every setting an `ifup` stanza makes: method, static address and netmask, metric, administrator gateway (Q3), and the interface index.
   - In this half it is compiled and tested on the host only (Q1). Wiring it into the image, and implementing the seam in `hal_eth.c`, is NET-CORE-02b.
4. **Linux faces for the wired link.** In `net.h` and the SDK headers:
   - `SIOCETHTOOL` (0x8946);
   - `ETHTOOL_GLINK` (0x0000000a);
   - `struct ethtool_value { uint32_t cmd; uint32_t data; }`;
   - `ifr_data` in `struct ifreq`.

   `netdev_ioctl.c` answers `SIOCETHTOOL`/`ETHTOOL_GLINK` from the registry's carrier, for any registered interface. `SIOCGIFHWADDR` keeps answering `eth0` from the registry.
5. **`ifconfig` uses the Linux faces.**
   - For a registered interface it uses `getifaddrs` flags (`RUNNING`), `SIOCGIFHWADDR`, and `SIOCETHTOOL` where it needs the link. It does not open `/dev/eth0`.
   - The old `/dev/eth0` + `duneos_eth_get_info` report remains as one fallback, used only when the registry has no `eth0` and `/dev/eth0` exists. This is the kincony until NET-CORE-02b.
6. **`/dev/eth0` is a deprecated compatibility path.**
   - `ETH_GET_MAC`, `ETH_GET_LINK_STATUS` and the `duneos_eth_get_info` export keep their behaviour.
   - They are marked deprecated, with the written ADR 083 §4 reason: no Linux equivalent, kept only for apps built against `eth_ioctl.h` and for boards whose `eth0` is not yet in the registry.
   - They get a removal plan (Q7).
7. **Records.**
   - Dated addendum to ADR 079: one start; any-link condition; `eth0` non-transient and config holds; `SIOCETHTOOL`; the gateway rule of Q3.
   - `docs/dev/networking.md`.
   - `CHANGELOG.md`: Added and Deprecated.
   - `ROADMAP.md`: rows for NET-CORE-02a and 02b, the deprecation row, and §6 for the pending kincony run.
   - `project/port-inventory.md`, if the `lwip_start_idf.c` row changes.
   - The CI pytest `FLOOR`.
   - `DUNEOS_ABI_VERSION` +1 (Q8).
8. **Construction rules** (binding on the Builder):
   - Never run `git reset`, `git restore`, `git checkout -- <path>`, `git stash`, `git worktree remove` or `git commit --amend`.
   - Never commit or restore `dependencies.lock`.
   - Every factory cycle runs `--no-ship`.
   - `git add` or commit before running any test that reads the git index (CLAUDE.md "Commit before you measure").
   - `docs/` is product documentation: no ticket IDs, phase numbers or board runs (`test_wiki_is_product_docs.py`).
   - No worktree and no build under `/tmp`. Use `DuneOS.harness-wt/_tmp/wt`.
   - A board config used by a test is regenerated into `tmp_path` (the `regenerated_root` fixture), never written under `boards/**`.

## Acceptance criteria
- [ ] AC1 — **Builds.**
  - `python3 tools/dbt.py flash kernel --build-only` passes for m5stack-cardputer, lilygo-t-embed-cc1101, guition-jc4880p443c and kincony-A16, with no warning absent from the same build on `origin/main`. The PR records the four warning counts, before and after.
  - `python3 tools/dbt.py buildall` passes.
- [ ] AC2 — **One stack start.** A host test (in `tests/host/test_netdev.c` or a new file) with a fake `hal_lwip_start` that counts TCP/IP thread starts:
  - `netdev_stack_start()` called from the WiFi path then the Ethernet path, and in the reverse order, gives exactly 1 start;
  - two threads calling it at once, repeated 100 times on fresh state, give exactly 1 start each time;
  - `duneos_net_stack_up()` is true after each of these;
  - a failing `hal_lwip_start` leaves it false and a later call retries.

  For the IDF side, an index-reading pytest asserts that `lwip_start_idf.c` tests `sys_thread_tcpip(LWIP_CORE_IS_TCPIP_INITIALIZED)` (or an equivalent running-thread check) before `tcpip_init`, and returns 0 without calling `tcpip_init` when the thread runs. The PR records this test failing on `origin/main`.
- [ ] AC3 — **Ethernet start order.** `tests/host/test_drv_eth.c` drives `drv_eth_register` against a fake `hal_eth` and a counting `netdev_stack_start`:
  - `netdev_stack_start` is called before `duneos_hal_eth_init`;
  - when it fails, `/dev/eth0` is not registered and one `klog_e` is logged;
  - `ETH_GET_MAC` returns the fake MAC;
  - `ETH_GET_LINK_STATUS` returns the fake `up`/`speed`/`duplex`;
  - an unknown request gives -1/`ENOTTY`, as on `origin/main`.
- [ ] AC4 — **Any-link condition, statically.** A pytest on the git index asserts:
  - (a) `Kconfig` defines one symbol whose value is `DUNEOS_DRV_WIFI || DUNEOS_DRV_ETH`;
  - (b) in `sources.cmake`, the six network-layer sources are under that symbol, `drv_wifi.c`/`wifi_netif.c`/`wifi_ap_netif.c` under `CONFIG_DUNEOS_DRV_WIFI`, and `netdev_nosocket.c` only in its negation;
  - (c) in `symbols.c`, every socket row (`bind` … `inet_pton`), `duneos_netif_wait_ip`, the socket wrappers and the lwIP includes are under the new symbol, and no `duneos_wifi_*` row is;
  - (d) `symcheck.exported_names()` for a `board:` mapping with a `network:` list and `wifi: false` contains `bind`, `connect`, `getaddrinfo`, `duneos_netif_wait_ip` and `getifaddrs`, and for a board with neither it contains none of the first four;
  - (e) `capability_map.PERM_TO_CONFIG` maps `NET` and `NET_ADMIN` to the any-link symbol.
- [ ] AC5 — **Ethernet-only configuration.**
  - A pytest copies `boards/kincony-A16/board.yaml` into `tmp_path` with `wifi: false` and runs bspgen into `tmp_path`. It asserts the generated `sdkconfig.board` has `CONFIG_DUNEOS_DRV_ETH=y` and no `CONFIG_DUNEOS_DRV_WIFI=y`. Nothing under `boards/` changes (`git status --porcelain boards/` empty after the run).
  - A host link test `tests/host/test_net_ethonly.c` (`make -C tests/host test_net_ethonly`) links these, compiled with `-DCONFIG_DUNEOS_DRV_ETH=1` and without `CONFIG_DUNEOS_DRV_WIFI`, against the fake `hal_eth` and the lwIP simulator, with no undefined symbol:
    - the network-layer sources;
    - `eth_netif.c`;
    - `drv_eth.c`.
  - On that build, `socket(AF_INET, SOCK_STREAM, 0)` after the Ethernet start returns a descriptor ≥ 0.
- [ ] AC6 — **`eth0` registration.** `tests/host/test_eth_netif.c`, with a fake `hal_eth`:
  - after attach, `netdev_find("eth0")` ≥ 0, and `netdev_info` gives:
    - type `NETDEV_ETHERNET`;
    - `NETDEV_F_TRANSIENT` clear;
    - method `NETDEV_ADDR_DHCP`;
    - metric 100, MTU 1500;
    - the fake MAC;
  - `getifaddrs` lists `eth0` before any carrier, with `IFF_UP` set and `IFF_RUNNING` clear;
  - fake link up gives `IFF_RUNNING` and a DHCP client start recorded by the lwIP simulator;
  - fake link down gives `IFF_RUNNING` clear, the DHCP client stopped, the lease address cleared, the same index, the same `netdev_count()` and the netif still present;
  - a frame given to the rx callback increments `rx_packets`/`rx_bytes`;
  - a stack tx reaches the fake HAL tx and increments `tx_packets`/`tx_bytes`.
- [ ] AC7 — **A stanza applies once and holds.** In `test_eth_netif.c`, the ioctl sequence `ifup` issues is applied once, before the first carrier, through the socket ioctl path.
  - **Static case:** `SIOCSIFADDR` 192.168.7.2, `SIOCSIFNETMASK` 255.255.255.0, `SIOCADDRT` gateway 192.168.7.1, `SIOCSIFMETRIC` 50. Then 5 link down/up cycles. After each up, `SIOCGIFADDR`/`SIOCGIFNETMASK`/`SIOCGIFMETRIC`/`DUNEOS_SIOCGIFMETHOD`/`DUNEOS_SIOCGDEFROUTE` read back exactly those values with no further ioctl, and the index is unchanged.
  - **DHCP case:** `DUNEOS_SIOCSIFMETHOD` dhcp, metric 200, and an administrator gateway. After each of 5 replugs, the method is dhcp, the metric is 200, a new DHCP client start is recorded, and the gateway follows Q3's rule.
- [ ] AC8 — **Default route across links.** In `test_eth_netif.c`:
  - with `eth0` metric 100 and a fake `wlan0` metric 600, both with carrier, address and gateway, `netdev_default` gives `eth0`;
  - `eth0` link down gives `wlan0`;
  - link up again gives `eth0`.
- [ ] AC9 — **`SIOCETHTOOL`.** A host case in `tests/host/test_vfs_socket.c` (socket ioctl path, app-pointer validation included):
  - `ETHTOOL_GLINK` on `eth0` gives `data` 0 without carrier and 1 with carrier;
  - the same holds on `wlan0`, and `lo` gives 1;
  - an unknown name gives -1/`ENODEV`;
  - an unsupported `cmd` gives -1/`EOPNOTSUPP`;
  - an `ifr_data` that is NULL or outside the caller's memory gives -1/`EFAULT`;
  - a caller with `NET` and without `NET_ADMIN` succeeds;
  - `SIOCGIFHWADDR` on `eth0` returns the fake MAC with family `ARPHRD_ETHER`.

  `tests/host/test_netdev_layout.c` asserts:
  - `sizeof(struct ethtool_value)` 8, with `cmd` at 0 and `data` at 4;
  - `ifr_data` at offset 16 of `struct ifreq`;
  - equality between the kernel and app headers.

  `socket_abi_freeze.c` freezes the same values.
- [ ] AC10 — **`ifconfig`.** `tests/host/test_netdev_ifconfig.c`:
  - with `eth0` registered, the `eth0` block shows `RUNNING` iff carrier and `ether <fake MAC>`, and the `/dev/eth0` path (the environment callback that opens it) is called 0 times;
  - with no `eth0` registered and a fake `/dev/eth0`, the output is byte-identical to `origin/main`'s for the same inputs.

  An index pytest asserts that `/dev/eth0`, `ETH_GET_LINK_STATUS` and `duneos_eth_get_info` appear in `ifconfig.c` only inside one function. `tools/dbt/tests/test_ifconfig_every_board.py` passes, with its import tuple updated.
- [ ] AC11 — **Deprecation is written.**
  - `eth_ioctl.h`'s header comment contains `Deprecated`. It names `SIOCGIFHWADDR`, `IFF_RUNNING` and `SIOCETHTOOL`/`ETHTOOL_GLINK` as the replacements, gives the reason (no Linux equivalent; kept for built apps and for boards without a registry `eth0`), and states the removal condition of Q7.
  - The `DUNEOS_DRV_ETH` help in `Kconfig` and the `duneos_eth_get_info` comment in `net.h` say the same.
  - `docs/dev/networking.md` documents the Linux faces as the supported interface and lists `/dev/eth0` as deprecated.
  - `CHANGELOG.md` has a Deprecated entry.
  - `ROADMAP.md` has the removal row.
- [ ] AC12 — **Boundaries held.**
  - `git diff origin/main --stat -- arch/xtensa_esp32 boards profiles libdune apps/system/wifi_daemon dependencies.lock` is empty.
  - An index pytest asserts that `hal_eth.h` matches no `\besp_`, `\bESP_` or `esp_eth_handle_t`.
- [ ] AC13 — **ABI and records.**
  - `DUNEOS_ABI_VERSION` is `origin/main`'s value +1, with a history line naming the additions.
  - ADR 079 has the dated addendum listed in Scope 7.
  - ROADMAP, CHANGELOG and port-inventory are updated as in Scope 7.
  - CI `FLOOR` is raised by the number of new pytest cases.
  - `make -C tests/host test` and `python3 tools/dbt.py test` pass.
- [ ] AC14 — **RAM.**
  - On the CardPuter, the PR records `free` (internal free, largest block) at idle and after WiFi init, on `origin/main` and on this branch. The idle drop is at most 1 KiB, as for NET-CORE-01 AC27.
  - The static growth of `.bss`+`.data` for the CardPuter, from `idf.py size` or the map file, is stated in bytes.

### Board runs (orchestrator, before merge)
- [ ] AC15 — **LEG-37.** On the CardPuter (USB 3-2) and the T-Embed (USB 3-4), with default profiles, 3 cold boots each:
  - the launcher is reached;
  - `ifconfig`, `iw scan`, `iw status`, `ps` and `free` each run;
  - `klog` shows no stack canary, end-of-stack watchpoint or task-watchdog report.

  The PR records the transcripts.
- [ ] AC16 — **WiFi regression.** On both boards, a checked-in `tests/board/net-core-02a.yaml` run by `python3 tools/dbt.py shell script … --usb <port>`. It uses a `GATEWAY` placeholder, as `tests/board/net-fix-01.yaml` does, and contains no credential.
  - wifi_daemon joins the saved network;
  - `ifconfig` shows `wlan0` with an address, `RUNNING` and `default via … dev wlan0`;
  - `ifconfig wlan0` shows the MAC;
  - `ping GATEWAY 3` gets replies;
  - an HTTP fetch succeeds: `wget` if it is on main when the run happens, otherwise `run tcp_client`;
  - `klog` has no alert.

## Out of scope
- **NET-CORE-02b:**
  - `hal_eth.c` moved off `esp_netif` and implementing the data-path seam;
  - `eth_netif.c` linked into the kernel image;
  - removing the `ifconfig` fallback;
  - the kincony-A16 board run.
- Any edit to `arch/xtensa_esp32/**`, `boards/**`, `profiles/**`, bspgen-generated files, `dependencies.lock`, `libdune/**`, `apps/system/wifi_daemon/**`.
- Removing `/dev/eth0`, `ETH_GET_*` or `duneos_eth_get_info` (Q7).
- An `ethtool` command.
- `ETHTOOL_GSET`/`ETHTOOL_GLINKSETTINGS` (Q5).
- SPI Ethernet chips, PPP, USB networking, NAT, IPv6.
- The ifupdown tools themselves (NET-SVC-01).

## Risks
- **The kincony-A16 links a changed Ethernet start that nobody runs (LEG-37).**
  - `drv_eth.c` now starts lwIP through `netdev_stack_start()` at driver-init time, before `esp_netif_init()`.
  - `netdev_ext_cb` then also sees `esp_netif`'s Ethernet netif. The ADR 079 §3 rule "a default ESP-IDF set and still usable is left alone" must hold.
  - Mitigation: AC1 builds it, the run is recorded as pending, and NET-CORE-02b's run covers it.
- **Hidden WiFi coupling in the network layer.** Builds with WiFi will not show an Ethernet-only link failure:
  - `vfs_socket.c` includes `netmem.h`;
  - `netdev.c` may reach WiFi-side helpers.

  AC5's host link test is the only proof. A full IDF build without WiFi is not exercised (Q4).
- **A second TCP/IP thread is silent.** It shows only as a lost task stack and races much later. AC2 pins the count.
- **`ifr_data` is a pointer from the app into the kernel, on a board with no MMU.** It must go through the same writable-pointer check as other ioctl arguments, or it becomes a kernel write anywhere. AC9 covers the `EFAULT` case.
- **ABI and app compatibility.** Apps built against `eth_ioctl.h` must keep loading: AC3 keeps the behaviour. The `ifreq` union gains a member without changing its size: AC9 checks this.
- **RAM.** The CardPuter and T-Embed already link the network layer, so growth should be close to zero. AC14 measures it rather than assuming it.
- **ADR 079 conflict.** Its addendum drops an administrator gateway when the DHCP address goes, which breaks "applies once and holds" for an `inet dhcp` stanza with `gateway`. Q3 settles this, and the ADR addendum must say which way.
- **Index-reading tests run before `git add` measure the previous tree** (CLAUDE.md lesson). Construction rule 4 covers this.

## Open questions
- Q1 — Where does `eth_netif.c` live in this half?
  - (a) host-only, with the seam declared in `hal_eth.h` but implemented nowhere in the image;
  - (b) linked into the kincony image now, with `hal_eth.c` stubs answering `-ENOTSUP`;
  - (c) defer the seam declaration to NET-CORE-02b.

  Default: (a). It proves the registration semantics without touching `arch/xtensa_esp32/**`. It also avoids a second netdev `eth0` netif beside `esp_netif`'s on a board nobody can run.
- Q2 — Should `drv_eth.c` call `netdev_stack_start()` in this half, a runtime change on the unbenched kincony?
  - (a) yes, together with the idempotent `hal_lwip_start`;
  - (b) leave `drv_eth.c` untouched and only make `hal_lwip_start` idempotent.

  Default: (a). Without it an Ethernet-only board never reports `duneos_net_stack_up()`, and its sockets refuse, which defeats Scope 2.
- Q3 — Does an administrator gateway on a DHCP `eth0` survive carrier loss?
  - (a) for a non-transient interface, it is kept as a pending route across carrier loss and reinstalled once an address that contains it is back (ADR 079 addendum amended);
  - (b) keep today's drop and let `networking` reapply.

  Default: (a). NET-SVC-01's `networking` exits once it has applied every stanza, so under (b) a `dhcp` + `gateway` stanza would not hold after a replug. A static configuration already holds.
- Q4 — What evidence does the Ethernet-only build need?
  - (a) the AC5 bspgen pytest plus the host link test;
  - (b) a `dbt` option to build a board directory outside `boards/`. This is a structural tooling change that needs owner approval;
  - (c) a checked-in test board under `boards/`.

  Default: (a). It respects "no edit to `boards/**`" and needs no new `dbt` surface.
- Q5 — How does `ifconfig` show Ethernet speed and duplex for a registry `eth0`?
  - (a) not at all: Linux `ifconfig` has none, that is `ethtool`'s job;
  - (b) add `ETHTOOL_GLINKSETTINGS` now.

  Default: (a). The fallback path keeps its line until NET-CORE-02b.
- Q6 — Where do the SDK constants live?
  - (a) `<linux/sockios.h>` (`SIOCETHTOOL`) and `<linux/ethtool.h>` (`ETHTOOL_GLINK`, `struct ethtool_value`) under `sdk/net/include/posix/`, with `ifr_data` in `<net/if.h>`;
  - (b) everything in `<net/if.h>`.

  Default: (a). These are Linux's paths, so code ports unchanged (ADR 019, 083).
- Q7 — When are `/dev/eth0`, `ETH_GET_*` and the `duneos_eth_get_info` export removed?
  - (a) the `ifconfig` fallback goes in NET-CORE-02b, and the node, ioctls and export go in the first release after 02b, with an ABI bump;
  - (b) all at once in 02b.

  Default: (a). One release ships both faces, so out-of-tree apps can move.
- Q8 — Should `DUNEOS_ABI_VERSION` be bumped?

  Default: yes, +1, additive. A new ioctl and `ifreq` member, plus exports that appear on boards where they were absent. This follows the ABI 13 precedent of ADR 079.
- Q9 — Which interfaces answer `ETHTOOL_GLINK`?
  - (a) every registered interface;
  - (b) `eth0` only.

  Default: (a). Linux answers it for wireless and loopback too.
- Q10 — Should the host tests include an `ifup eth0` case reusing NET-SVC-01's fake layer?

  Default: add it if `apps/system/bin/ifup` and its host fake are on `origin/main` when the cycle starts. Otherwise AC7's ioctl sequence stands in, and NET-SVC-01 adds the case.
- Q11 — If `netdev_stack_start()` fails in `drv_eth.c`:
  - (a) do not register `/dev/eth0` and log once;
  - (b) continue and let `esp_netif_init` start the stack.

  Default: (a). Option (b) brings back the uncoordinated start this spec removes.

Paths read (origin/main unless noted): /home/naej/repos/DuneOS/specs/SPEC-net-core-02-ethernet-on-netdev.md, /home/naej/repos/DuneOS/specs/SPEC-net-core-01-netdev-layer.md, /home/naej/repos/DuneOS/docs/adr/079-network-interfaces-netdev-layer.md, /home/naej/repos/DuneOS/docs/adr/083-linux-userland-names-and-formats.md, /home/naej/repos/DuneOS/docs/adr/019-linux-device-interface-semantics.md, /home/naej/repos/DuneOS/kernel/duneos_kernel/include/duneos/{netdev.h,net.h,hal_eth.h,hal_lwip.h,eth_ioctl.h,abi.h}, /home/naej/repos/DuneOS/kernel/duneos_kernel/src/drivers/net/{netdev.c,netdev_ioctl.c,drv_eth.c,drv_wifi.c}, /home/naej/repos/DuneOS/kernel/duneos_kernel/src/symbols.c, /home/naej/repos/DuneOS/kernel/duneos_kernel/sources.cmake, /home/naej/repos/DuneOS/kernel/duneos_kernel/Kconfig, /home/naej/repos/DuneOS/kernel/duneos_kernel/CMakeLists.txt, /home/naej/repos/DuneOS/arch/xtensa_esp32s3/hal/lwip_start_idf.c, /home/naej/repos/DuneOS/arch/xtensa_esp32/hal/hal_eth.c, /home/naej/repos/DuneOS/arch/xtensa_esp32/arch.cmake, /home/naej/repos/DuneOS/apps/system/bin/ifconfig/ifconfig.c, /home/naej/repos/DuneOS/tools/dbt/{symcheck.py,capability_map.py,capabilities.py}, /home/naej/repos/DuneOS/tools/dbt/tests/test_ifconfig_every_board.py, /home/naej/repos/DuneOS/tests/board/net-fix-01.yaml, /home/naej/repos/DuneOS/boards/kincony-A16/board.yaml, /home/naej/repos/DuneOS.harness-wt/net-svc-01/specs/SPEC-net-svc-01-network-mode-and-web-services.md (branch worktree), /home/naej/.espressif/v6.0.1/esp-idf/components/esp_netif/lwip/esp_netif_lwip.c:552-554. The rgkb status and notes were not consulted: the index tracks the dirty working tree, and every read here was from origin/main.

## Orchestrator note (2026-12-22)
- ABI number: PWR-03, BALA-03 and NET-SVC-01 also bump the ABI on their branches; take the next free number at merge time.
- Board runs (AC15-AC16) are the orchestrator's; builders do not open serial ports.

## Board runs, round 1 (orchestrator, 2026-12-22)
- Builds: T-Embed 0 warnings, Guition 0, kincony-A16 3 (bspgen's `ETH_PHY_LAN8720`, `ETH_RMII_CLK_OUTPUT`, `ETH_RMII_CLK_OUT_GPIO` unknown-symbol warnings from `sdkconfig.board`; the same 3 on origin/main, so none is new).
- T-Embed (`t-embed-default`, kernel + sysbin flashed): 3 boots (flash reset, then two `reboot`s; the battery board has no cold boot without the owner), each with `smoke.yaml` 8/8, `ifconfig`/`iw status`/`ps`/`free` exit 0, no canary/watchpoint/task-watchdog line in `klog`. The profile starts no launcher (usb_shell, btn_gpio, battery_daemon), so "launcher reached" does not apply to it.
- T-Embed WiFi (AC16, `wifi_daemon` started with `run -b`, not in this profile): wlan0 address, RUNNING, `default via … dev wlan0`, MAC shown; `run tcp_client` OK; klog clean. `ping GATEWAY 3` got no reply, but the same router answers the PC, and `ping 1.1.1.1 4` from the board through that gateway got 4/4: the box does not answer ICMP from its WiFi clients. Not a regression; the script's ping target should be an internet address or a peer.
- CardPuter: not plugged in; AC15/AC16 on it are still open. No merge before they pass.

## Board runs, round 2 (orchestrator, 2026-12-23), on c06a5a0c (merged with origin/main 857fbcd5)
- CardPuter (`cardputer-default`): kernel + sysbin flashed, `smoke.yaml` 8/8 three times (each with its reboot), WiFi regression (`net-core-02a.yaml`, ping target 1.1.1.1) 7/7. AC15 + AC16 pass.
- T-Embed (`t-embed-default`, `run -b wifi_daemon` first: the profile does not start it): smoke 8/8 ×3, WiFi regression 9/9. AC15 + AC16 pass.
- AC14 RAM, CardPuter, same profile, main 857fbcd5 vs this branch, WiFi up (the profile starts wifi_daemon at boot): internal free 124516 → 124480 (−36 B), largest 63488 → 63488, low-water 118676 → 118644; lwIP start −4016 → −4024, WiFi driver init −31908 → −31920. Static `.dram0.bss`+`.data`: 60477 → 60477 B (0). Within the 1 KiB bound.
- Builds: T-Embed, Guition 0 warnings; kincony-A16 3, equal to main.
