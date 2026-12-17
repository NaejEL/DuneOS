# SPEC-net-n3 — kernel owns the WiFi `struct netif` (esp_netif off the WiFi path)

Status: APPROVED
Blocking questions: none
Files scope: kernel/duneos_kernel/src/drivers/net/drv_wifi.c, kernel/duneos_kernel/src/drivers/net/wifi_netif.c, kernel/duneos_kernel/src/drivers/net/wifi_netif.h, arch/xtensa_esp32s3/hal/hal_wifi.c, kernel/duneos_kernel/include/duneos/hal_wifi.h, kernel/duneos_kernel/CMakeLists.txt, arch/xtensa_esp32s3/arch.cmake, arch/xtensa_esp32/arch.cmake, tests/host/, docs/adr/013-network-architecture.md, docs/dev/architecture.md, ROADMAP.md
Depends on: N1 (hal_wifi seam), N2 (drv_wifi on OSAL)
Priority: high (Phase 27)
Supersedes: PR #89 (same design, written against a tree that has since moved)

## Decisions (owner, 2026-12-12)

- The kernel owns the WiFi `struct netif`. TX and RX go through the N1 `hal_wifi` data seam.
- ESP-IDF's bundled lwIP stays. Vendoring `third_party/lwip` is a later stage.
- ABI-neutral: no change to `abi.h`, `symbols.c`, `wifi.h`. No exported symbol added.
- No unified `hal_net.h` (ADR 013 rejects it).
- Hardware-gated: no merge on green. A board run on the CardPuter and the T-Embed decides.

## Scope

- `wifi_netif.c` (new, no esp_* type): the STA interface. `netif_add` with `tcpip_input`, `linkoutput` to `hal_wifi_tx_packet`, RX from `hal_wifi_set_rx_cb` copied into pbufs and passed to `netif->input`, DHCP through `dhcp_start`, IP-up read from lwIP's extended netif callback, the connect handshake and `wait_ip` (level-triggered fast path and the connect/disconnect abort race kept).
- `drv_wifi.c`: radio bring-up and the public API. Keeps the internal-RAM pre-flight first, ahead of the radio and lwIP bring-up. Starts the TCP/IP thread (`tcpip_init`, TCP ISN seed as `esp_netif_init` did). No `esp_netif`, no `IP_EVENT`.
- `hal_wifi.c`: no `esp_netif_init`, no `IP_EVENT` handler; `HAL_WIFI_EVENT_STA_GOT_IP` is removed (IP belongs to the interface owner).
- CMake: `lwip` required directly; `esp_netif` leaves the common list and is required only for `IDF_TARGET esp32` (Ethernet HAL).
- Host suite `tests/host/test_wifi_netif.c` compiled from the shipped source against a fake lwIP and a fake seam.

## Acceptance criteria

- AC1 — `grep -nE 'esp_netif|IP_EVENT|esp_wifi_internal' kernel/duneos_kernel/src/drivers/net/drv_wifi.c kernel/duneos_kernel/src/drivers/net/wifi_netif.c` returns nothing; `hal_wifi.c` has no `esp_netif` and no `IP_EVENT`.
- AC2 — `wifi_netif.c` registers the interface (`netif_add`, `netif_set_default`, `tcpip_input`), `linkoutput` calls `hal_wifi_tx_packet`, RX is registered with `hal_wifi_set_rx_cb`.
- AC3 — `esp_netif` is not in the common `DUNEOS_KERNEL_REQUIRES`; `lwip` is.
- AC4 — `git diff origin/main -- kernel/duneos_kernel/include/duneos/abi.h kernel/duneos_kernel/src/symbols.c kernel/duneos_kernel/include/duneos/wifi.h` is empty.
- AC5 — no `esp_vfs` use added (VFS slot budget unchanged).
- AC6 — the pre-flight floor is still the first thing `duneos_wifi_init` does.
- AC7 — both ESP32-S3 boards build with no new warning; `python3 tools/dbt.py test` is green; `dbt system size` stays rc 0 on every profile it passed before.
- AC8 — host suite: a single and a chained pbuf leave through the seam byte for byte; a received frame (single and chained) reaches `netif->input`, a failed allocation or input drops it without leaking a pbuf; link up/down and DHCP start/stop follow the association events; IP up/down, `wait_ip` (immediate when already up, blocks otherwise, wakes every waiter), and the connect handshake (ok, fail, stale event, timeout) behave as before.
- AC9 (board, both boards, before merge) — `wifi_daemon` up, `iw scan`, join, DHCP lease, `ping`, `ifconfig`, reconnect after AP loss, `free` before and after; no Backtrace, liveness or watchdog line in `klog`.

## Out of scope

Vendored lwIP, native VFS and `poll()` (N4), the network-config API (`netif.h`), Ethernet, `drv_raw80211.c`, IPv6 on the WiFi interface.

## Risks

- LEG-37: a live IP path neither gate exercises. The board run is the gate. No new stack-heavy locals on boot paths; the interface lives in static storage.
- The RX path copies each frame into pbufs (the old path handed lwIP a reference to the driver buffer). Internal RAM per frame is transient and bounded by lwIP's pbuf pool.
- The station receive callback is registered at association, as esp_netif's glue did.
