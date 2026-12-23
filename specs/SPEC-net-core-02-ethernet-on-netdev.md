Status: PROPOSED (split 2026-12-22: the one stack start, the any-link condition, the `eth0` link unit on the host, the Linux faces and the `/dev/eth0` deprecation are NET-CORE-02a, `specs/SPEC-net-core-02a-one-stack-start-and-eth0-semantics.md`; what is left here is NET-CORE-02b: `hal_eth` on the registry through 02a's seam, `eth_netif.c` in the image, the `ifconfig` fallback removed, the kincony-A16 run)
Blocking questions: none
Priority: 4
Files scope: specs/SPEC-net-core-02-ethernet-on-netdev.md, kernel/duneos_kernel/include/duneos/hal_eth.h, kernel/duneos_kernel/include/duneos/net.h, kernel/duneos_kernel/include/duneos/net_stack.h, kernel/duneos_kernel/include/duneos/abi.h, kernel/duneos_kernel/src/drivers/net/drv_eth.c, kernel/duneos_kernel/src/drivers/net/eth_netif.c, kernel/duneos_kernel/src/drivers/net/eth_netif.h, kernel/duneos_kernel/src/drivers/net/netdev*.c, kernel/duneos_kernel/src/drivers/net/drv_wifi.c, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/CMakeLists.txt, arch/xtensa_esp32/hal/hal_eth.c, arch/xtensa_esp32/arch.cmake, arch/xtensa_esp32s3/hal/lwip_start_idf.c, apps/system/bin/ifconfig/**, tests/host/Makefile, tests/host/.gitignore, tests/host/test_eth_netif.c, tests/host/test_netdev*.c, tests/host/stubs/**, tests/board/**, tools/dbt/tests/**, .github/workflows/ci.yml, docs/**, mkdocs.yml, ROADMAP.md, CHANGELOG.md, CLAUDE.md, project/port-inventory.md, .knowledge/**
Depends on: NET-CORE-01
Delivered when: the verifier approves AC1-AC6, and the kincony-A16 board run (AC7) passes before merge. The kincony-A16 is not on the bench today, so this spec waits for it: LEG-37 forbids merging a change to a board's link path untested on that board.

Not in scope: every bspgen-generated file, `boards/**`, `profiles/**`, `apps/system/**` except `bin/ifconfig`, `libdune/**`.

# SPEC — NET-CORE-02: Ethernet on the netdev layer, one stack start for every link

## Context
- `hal_eth.c` (plain ESP32, LAN8720 RMII on the kincony-A16) brings Ethernet up through `esp_netif`:
- `esp_netif_init`, `ESP_NETIF_DEFAULT_ETH`, `esp_eth_new_netif_glue`;
- esp_netif's DHCP client;
- its own default-route handling.
- `drv_eth.c` exposes `/dev/eth0` (`ETH_GET_MAC`, `ETH_GET_LINK_STATUS`) and `duneos_eth_get_info`.
- The WiFi side starts lwIP itself (`hal_lwip_start`, whose header says a second call starts a second thread).
- On a board with both (the kincony has `wifi: true` and `network:`), the two starts are not coordinated in the code I read.
- `duneos_net_stack_up()` was true only after WiFi init until NET-CORE-01.
- The socket exports are compiled only under `CONFIG_DUNEOS_DRV_WIFI` (`symbols.c:973-1015`), so an Ethernet-only board exports no socket.
- The `hal_eth.c` header already plans the move ("will switch from esp_netif to duneos_netif_*").

## Scope
1. **Ethernet becomes a netdev link driver `eth0`.**
 - Type `ethernet`, kernel-owned `struct netif`.
 - A data-path seam in `hal_eth.h`: rx callback, tx, MAC, link events. It names no ESP-IDF type.
 - `esp_netif` is no longer used by `hal_eth.c`.
 - Defaults: method `dhcp`, metric 100.
2. **One lwIP start** shared by every link, whichever starts first. A second start is a no-op.
3. **Socket exports, `getifaddrs` and the `SIOC*` ioctls** are compiled when any network link is enabled (a `CONFIG_DUNEOS_NET`-style condition), not only with WiFi.
4. **Compatibility.** `/dev/eth0` ioctls and `duneos_eth_get_info` keep their behaviour. `ifconfig` shows `eth0` from the registry.
5. Docs, ROADMAP, CHANGELOG, port inventory. An ABI bump only if an export appears on a board where it was absent (additive bullet).

## Acceptance criteria
- [ ] AC1 — **Builds.** `flash kernel --build-only` passes with no new warning for kincony-A16, m5stack-cardputer, lilygo-t-embed-cc1101 and guition-jc4880p443c.
- [ ] AC2 — **No esp_netif.** A pytest on the index asserts `hal_eth.c` names no `esp_netif_`, and `hal_eth.h` names no ESP-IDF type. The PR records the negative case.
- [ ] AC3 — **Link driver.** `tests/host/test_eth_netif.c` covers, with a fake `hal_eth`:
- register gives `eth0` listed;
- link up starts DHCP;
- link down stops it and drops carrier;
- frames counted in the stats;
- a static address via ioctl;
- default route preferred over `wlan0` at equal carrier.
- [ ] AC4 — **One start.** A host case calls the stack start from the Ethernet and the WiFi paths in both orders and sees exactly one TCP/IP thread start.
- [ ] AC5 — **Exports on Ethernet-only boards.** A pytest on `symbols.c` asserts that the socket and `getifaddrs` rows are under the any-link condition. A build of a test board config with Ethernet and no WiFi links `socket`.
- [ ] AC6 — **Records.** Docs, CHANGELOG, ROADMAP, port-inventory rows updated; CI `FLOOR` raised.
- [ ] AC7 — **kincony-A16 run** (bench availability required). 3 cold boots:
- `ifconfig` shows `eth0` with a DHCP address and `default via … dev eth0`;
- `ping -c 3 <gateway>` gets 3 replies;
- pulling the cable drops carrier, and with wifi_daemon on a known network the default moves to `wlan0`;
- plugging it back returns it to `eth0`;
- `klog` has no alert.

## Out of scope
- SPI Ethernet chips (W5500 and others), PPP, USB networking, NAT.

## Risks
- Untestable until the kincony is on the bench.
- esp_eth's internal callbacks must not keep reaching esp_netif's glue once it is gone.
- `CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE` on the kincony is a raw `kconfig:` override: event-handler stack use changes.

## Open questions (defaults taken)
- Q1 — Keep `/dev/eth0`?
Default: yes, for compatibility. `ifconfig` stops needing it.
- Q2 — Merge into NET-CORE-01?
Default: no. It can't be board-tested now, and NET-CORE-01 must not wait on hardware.
