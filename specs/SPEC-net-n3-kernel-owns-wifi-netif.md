# SPEC-net-n3 — kernel owns the WiFi `struct netif` (esp_netif off the WiFi path)

Status: APPROVED
Blocking questions: none (Q1 resolved: defer vendoring)
Files scope: kernel/duneos_kernel/src/drivers/net/drv_wifi.c, arch/xtensa_esp32s3/hal/hal_wifi.c, kernel/duneos_kernel/CMakeLists.txt, sdkconfig.defaults, specs/SPEC-net-n3-kernel-owns-wifi-netif.md, ROADMAP.md
Depends on: N1 (hal_wifi seam, merged), N2 (drv_wifi on OSAL, merged)
Priority: high (Phase 27)

## Resolved decisions

- **Q1 — vendoring: DEFERRED.** N3 keeps ESP-IDF's bundled lwIP (ADR 013 §105 permits this on ESP32-S3) and does ONLY the `struct netif` ownership rewrite. Vendoring `third_party/lwip` + the `tools/dbt/toolchain/esp_idf.py` explicit-link change is a later Phase-27 stage.
- **Q2 — filename:** keep `drv_wifi.c` (minimise CMake/Kconfig churn; rename to `wifi_esp.c` when a second backend needs the distinction, Phase 29).
- **Q3 — loopback:** enable `CONFIG_LWIP_NETIF_LOOPBACK=y` so `127.0.0.1` works without hardware.
- **Q4 — DHCP:** drive lwIP's `dhcp_start(netif)` directly (esp_netif's DHCP wrapper goes away with esp_netif); confirm `CONFIG_LWIP_DHCP` is on.

## Context

ADR 013 (binding) fixes the target: POSIX sockets → BSD layer → lwIP → lwIP's `struct netif` as the registry → per-medium link-layer drivers → `hal_wifi.h`/`hal_eth.h`/`hal_phy.h`. No `duneos_netif_t` wrapper, no `esp_netif`. N1 shipped the `hal_wifi.h` data-path seam (`hal_wifi_set_rx_cb` / `hal_wifi_tx_packet`, both currently dead — no caller). N2 routed the control-plane calls through the seam but deliberately left `esp_netif`, `esp_event`, the `IP_EVENT_STA_GOT_IP` handler, `esp_netif_create_default_wifi_sta()`, and `esp_wifi_stop`/`get_mac` on raw esp_* "until N3 removes them wholesale." N3 does that removal for the WiFi IP path.

**ADR-vs-CMakeLists trap (do not skip):** some comments mention a unified `hal_net.h`, but ADR 013 (binding) explicitly REJECTS it. N3 must NOT create `hal_net.h`; the architecture is `hal_wifi.h`/`hal_eth.h`/`hal_phy.h`, all already present.

## Scope

- `kernel/duneos_kernel/src/drivers/net/drv_wifi.c`:
  - Register an lwIP `struct netif` for the STA interface (`netif_add(..., tcpip_input)` + `netif_set_default`), with a `linkoutput` calling `hal_wifi_tx_packet()` and an RX path registered via `hal_wifi_set_rx_cb()` feeding `pbuf`s to `netif->input` (ADR 013 §76–98) — the N1 data-path seam gains its first caller.
  - Remove `esp_netif_create_default_wifi_sta()`, `#include "esp_netif.h"`, and the `IP_EVENT`/`on_ip_event` esp_event handler from this file; bring lwIP's TCP/IP thread up directly (`tcpip_init`) and drive DHCP via lwIP (`dhcp_start`).
  - Reimplement `duneos_netif_wait_ip()` and `s_have_ip`/`s_info` population on `struct netif` up/IP flags + the existing `osal_sem` wake, **preserving the level-triggered "already-have-IP returns immediately" fast path and the connect/disconnect-abort race handling N2 established** (`drv_wifi.c:443–474`, 211–269).
  - Keep the `-ENOMEM` internal-RAM watermark pre-flight (`WIFI_INIT_MIN_FREE_INTERNAL`, `drv_wifi.c:122–140`) FIRST and ahead of every `tcpip_init`/`netif_add`/radio bring-up call so no path reaches an `ESP_ERROR_CHECK` abort on OOM.
- `arch/xtensa_esp32s3/hal/hal_wifi.c`: adjust bring-up so lwIP initialises without esp_netif's default-netif creation (`esp_netif_init()` at `hal_wifi.c:85`); the data-path functions already exist.
- `kernel/duneos_kernel/CMakeLists.txt`: drop `esp_netif` from `DUNEOS_KERNEL_REQUIRES` and add `lwip` explicitly (today `lwip/*.h` resolves transitively through esp_netif; removing it must not break the include path).
- `sdkconfig.defaults`: `CONFIG_LWIP_NETIF_LOOPBACK=y` (if not set); confirm `CONFIG_LWIP_DHCP=y`.
- `ROADMAP.md`: tick the N3 "Link-layer drivers" / `wait_ip`-reimplementation bullets.

## ABI

ABI-neutral for N3: N3 adds NO exported symbol and does not change `abi.h`. `duneos_netif_wait_ip` keeps its signature. (Note: N4 independently bumps `DUNEOS_ABI_VERSION` to 6 for the `poll` repoint; N3 must not edit `abi.h` and must not depend on a specific version value — AC4 checks "no change by N3," not an absolute number.) The network-config API (`netif.h` set_ip/set_dns/get_status/list) would add symbols ⇒ a bump, so it is deferred to a separate stage.

## Acceptance criteria

- AC1 — `grep -nE 'esp_netif|IP_EVENT|esp_wifi_internal' kernel/duneos_kernel/src/drivers/net/drv_wifi.c` returns zero hits.
- AC2 — `drv_wifi.c` registers an lwIP interface: `grep -E 'struct netif|netif_add|netif_set_default|->input|tcpip_input'` finds the registration, a `linkoutput` wired to `hal_wifi_tx_packet`, and an RX callback via `hal_wifi_set_rx_cb`.
- AC3 — `CMakeLists.txt` no longer lists `esp_netif` in `DUNEOS_KERNEL_REQUIRES` and lists `lwip` explicitly.
- AC4 — N3 does not change the ABI: `git diff -- kernel/duneos_kernel/include/duneos/abi.h kernel/duneos_kernel/src/symbols.c kernel/duneos_kernel/include/duneos/wifi.h` is empty on this branch; no new exported symbol; `duneos_netif_wait_ip`'s prototype unchanged.
- AC5 — VFS slot budget unchanged: `VFS_MAX_COUNT` still 12; no new `esp_vfs_register`/mount added (`grep -nE 'esp_vfs|register_fd_range' drv_wifi.c` empty).
- AC6 — `-ENOMEM` watermark preserved and first: `WIFI_INIT_MIN_FREE_INTERNAL` precedes any `tcpip_init`/`netif_add`/radio bring-up in source order.
- AC7 — builds clean (no new warning) on BOTH `m5stack-cardputer` (no-PSRAM) and `lilygo-t-embed-cc1101` (PSRAM); `python -m pytest tools/dbt/tests -q` green; qemu-smoke green.
- AC8 (host/QEMU, no radio) — loopback works: a socket test opens a TCP socket to `127.0.0.1` with `lo` up (`CONFIG_LWIP_NETIF_LOOPBACK=y`).
- AC9 (hardware, manual — LEG-37 gate, BOTH CardPuter and T-Embed) — `duneos_wifi_scan` lists APs; `duneos_wifi_sta_connect` to a known AP returns 0 and the DHCP IP shows via `duneos_netif_wait_ip`==0 + `duneos_wifi_get_info`; `apps/user/tcp_client` completes a TCP exchange over the new netif; `duneos_netif_wait_ip` after IP-up returns immediately; a failed/timed-out connect returns -1 and leaves the radio disconnected; klog shows no stack-canary trip and no WDT reboot across connect/disconnect cycles.

## Out of scope (deferred)

- Vendoring `third_party/lwip` + the `esp_idf.py` explicit-link change — later stage.
- Native `duneos_vfs` / esp_vfs removal, `poll()`, `vfs.h` migration — **N4**. N3 leaves `symbols.c`'s socket table and the `select()`-on-`/dev` esp_vfs bridge untouched.
- Network-config API (`netif.h`, `ifconfig` consuming it) — new symbols ⇒ ABI bump; separate stage.
- Ethernet / kincony-A16 (`arch/xtensa_esp32/hal/hal_eth.c`, `drv_eth.c`) — different board/arch; N3 does not touch it and does not remove `esp_netif` there.
- `drv_raw80211.c`, `apps/*`, `abi.h`, `symbols.c`, bspgen-generated files.

## Risks

- **LEG-37** — rewrites a live IP path neither gate exercises (QEMU bounded to loader/VFS/boot; host corpus has no radio). RX path, `pbuf` alloc, DHCP-up detection are hardware-only → AC9 gates on both boards before merge. Add no new boot-path struct locals (the LEG-37 stack-overflow mechanism).
- **esp_netif removal may break lwIP init** — `esp_netif_init()` does `tcpip_init` under the hood and headers resolve transitively through it; bring the TCP/IP thread up directly and add `lwip` to REQUIRES (AC2/AC3/AC8 catch failure).
- **ESP_ERROR_CHECK abort on OOM** — `netif_add`/`tcpip_init`/DHCP behind the `-ENOMEM` watermark (AC6).
- **Level-triggered IP fast path regression** — re-expressing IP-up over `netif` flags must keep the fast path + N2's abort-race fix (AC9).
- **VFS slot budget** — removing esp_netif must not change lwIP's lazy socket fd-range registration (AC5).
