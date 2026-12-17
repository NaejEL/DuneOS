Status: APPROVED (owner, 2026-12-17: defaults Q1-Q5)
Blocking questions: none
Files scope: kernel/duneos_kernel/src/drivers/net/**, kernel/duneos_kernel/include/duneos/hal_wifi.h, arch/xtensa_esp32s3/hal/**, arch/xtensa_esp32s3/arch.cmake, kernel/duneos_kernel/CMakeLists.txt, tests/host/**, tools/dbt/tests/**, project/port-inventory.md, docs/adr/013-network-architecture.md, docs/adr/050-osal-boundary.md, docs/dev/**, ROADMAP.md, CLAUDE.md
Depends on: SPEC-net-n3-kernel-owns-wifi-netif (PR #202, branch factory/net-n3-02)
Delivered when: the WiFi board run (AC11) passes on the CardPuter and the T-Embed (LEG-37: the WiFi bring-up path changes).

# SPEC — OSAL-04: the Espressif WiFi blob reachable only through the WiFi HAL

## Context

- **The ROADMAP item.** `ROADMAP.md:1781` reads: "isolate the Espressif WiFi blob dependency behind the FreeRTOS OSAL `.c` (the FreeRTOS callbacks and structs the blob expects stay there)".
  - The OS callbacks the blob expects (its OS adapter table) are implemented by ESP-IDF's `esp_wifi` component, not by DuneOS. They exist on every ESP-IDF target and are irrelevant elsewhere, because the blob only runs on Espressif silicon under ESP-IDF.
  - What DuneOS does own is the ESP-IDF coupling in its own WiFi driver. CLAUDE.md and the ADR 050 addendum name it: "`drv_wifi.c` keeps `esp_heap_caps.h` (OSAL-04)".
- **State after N3 (`factory/net-n3-02`).** `kernel/duneos_kernel/src/drivers/net/drv_wifi.c` still calls:
  - includes `esp_wifi.h`, `esp_event.h`, `esp_heap_caps.h`, `nvs_flash.h`, `esp_log.h`, `esp_random.h` and IDF's `lwip_default_hooks.h` (`:31-40`);
  - `esp_fill_random`, `esp_log_timestamp` and `lwip_init_tcp_isn` under `CONFIG_LWIP_HOOK_TCP_ISN_DEFAULT`, in `lwip_start()` (`:57-71`);
  - `heap_caps_get_free_size` and `heap_caps_get_largest_free_block` for the RAM pre-flight (`:93-94`, thresholds 55 KiB / 16 KiB at `:83-84`);
  - `nvs_flash_init`/`erase`, `esp_event_loop_create_default`, `esp_wifi_init`, `esp_wifi_set_mode` (`:104-128`). This **duplicates** `hal_wifi_init()` in `arch/xtensa_esp32s3/hal/hal_wifi.c:75-95`, which `drv_wifi.c` never calls;
  - `esp_wifi_get_mac` (`:131`);
  - `esp_wifi_sta_get_ap_info` for the SSID after connect (`:190`);
  - the whole survey: `esp_wifi_start`, `esp_wifi_scan_start` with a passive/active type, `esp_wifi_scan_get_ap_num`/`get_ap_records`/`clear_ap_list`, and `map_auth` over `wifi_auth_mode_t` (`:259-340`);
  - `esp_wifi_stop` (`:356`);
  - `esp_err_to_name` throughout.
- **What N3 already confined.** `wifi_netif.c` has no `esp_*` call (comments only). `hal_wifi.c` is the only user of `esp_wifi_internal_*`.
- **The other DuneOS blob user.** `drv_raw80211.c` includes `esp_wifi.h`, calls `esp_wifi_get_mode` and `esp_wifi_80211_tx` (`:60, :73`), and overrides the blob's weak `ieee80211_raw_frame_sanity_check` (`:36`), which relies on `-Wl,-zmuldefs` (`kernel/duneos_kernel/CMakeLists.txt:337`).
- `diag/ble_probe.c` also includes `esp_wifi` (diagnostic, off by default).
- **The port.** The P4 has no radio. The Guition JC4880P433C pairs it with an ESP32-C6 (`ROADMAP.md:2150`), and `project/port-inventory.md` marks `hal_wifi.c` "port: esp_hosted/companion backend or a stub returning `-ENODEV`". Today a new backend would have to touch `drv_wifi.c` as well. After this spec it only replaces `hal_wifi.c`.

## Scope

- `drv_wifi.c` reaches the radio only through `duneos/hal_wifi.h`, memory only through `duneos/osal.h`, and lwIP only through portable lwIP headers.
- Every ESP-IDF WiFi, NVS, event, heap, random, log and IDF-lwIP-hook call moves into `arch/xtensa_esp32s3/` (the HAL backend or an ESP-IDF stack-start file there).
- `hal_wifi.h` grows by what `drv_wifi.c` needs and nothing more.
- If Q2 holds, the same treatment applies to `drv_raw80211.c`.
- A host test proves `drv_wifi.c` compiles and runs with no ESP-IDF present.

## Design (what is decided)

- **Target boundary.** Portable part, which compiles on host: `drv_wifi.c` and `wifi_netif.c` = OSAL + `hal_wifi.h` + lwIP core API.
- **ESP-IDF part** (`arch/xtensa_esp32s3/hal/`):
  - the radio: NVS, event loop, `esp_wifi_*`, `esp_wifi_internal_*`, the raw 802.11 transmit and its sanity-check override;
  - the IDF-specific lwIP start: the TCP ISN seed from `esp_fill_random` and `lwip_default_hooks.h`. This piece is the "lwIP port" seam also used by the lwIP decision spec.
- **HAL growth, limited to the calls listed in Context.** Scan with a scan type (passive/active; `hal_wifi_ap_info_t` already has `bssid`), radio stop, station MAC, connected-AP SSID/RSSI, and the raw-frame transmit if Q2 holds. The header stays free of any `esp_*` type (N1 AC1).
- **One bring-up.** `drv_wifi.c` calls `hal_wifi_init()`. The duplicate in `drv_wifi.c` disappears.
- **RAM pre-flight.** It stays in `drv_wifi.c`, ahead of the radio and lwIP bring-up, through `osal_mem_info(OSAL_MEM_INTERNAL, …)`. That maps to `MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT` (`osal_freertos.c:346-347`), exactly today's caps. Thresholds are unchanged. The CLAUDE.md lesson "pre-flight what IDF would check" is preserved (Q3).
- **Interfaces.** The public API (`duneos/wifi.h`: `duneos_wifi_*`, `duneos_netif_wait_ip`) and its return conventions are unchanged. No ABI bump.

## Acceptance criteria

- [ ] AC1 — `drv_wifi.c` and `wifi_netif.c` contain no `#include` of `esp_*`, `nvs_*`, `freertos/*`, `lwip_default_hooks.h` or `sdkconfig.h`. Outside comments they contain no identifier matching `esp_`, `heap_caps_`, `nvs_`, `MALLOC_CAP_`, `WIFI_` (ESP-IDF constants), `wifi_ap_record_t`, `wifi_auth_mode_t`, `CONFIG_LWIP_`. Checked by a pytest over the git index (`tools/dbt/tests/test_wifi_driver_portable.py`).
- [ ] AC2 — `tests/host/test_drv_wifi.c` compiles the **shipped** `drv_wifi.c` and `wifi_netif.c` with host `gcc` against `osal_pthread.c`, a fake `hal_wifi` and the existing fake lwIP (`tests/host/stubs/lwip`). It covers:
  - (a) `duneos_wifi_init` returns -1 with `errno == ENOMEM`, without calling `hal_wifi_init`, when the faked `osal_mem_info` reports under 55 KiB free or under 16 KiB largest;
  - (b) a second init is a no-op;
  - (c) `duneos_wifi_sta_connect` success, refusal and timeout each call `hal_wifi_disconnect` on failure;
  - (d) scan deduplication and the dropping of hidden SSIDs;
  - (e) `duneos_wifi_survey(…, passive=1)` forwards the passive type to the HAL;
  - (f) `duneos_wifi_sta_disconnect` calls the HAL stop.
  It is wired into `tests/host/Makefile` `TESTS`. `make -C tests/host test` passes.
- [ ] AC3 — `git grep -nE 'esp_wifi_[a-z0-9_]+\(' -- kernel/` matches nothing outside comments, except `kernel/duneos_kernel/src/diag/ble_probe.c`. If Q2 holds, `drv_raw80211.c` is not exempt either.
- [ ] AC4 — `nvs_flash_init`, `esp_event_loop_create_default` and `esp_wifi_init` each appear in exactly one function in the tree, inside `arch/xtensa_esp32s3/hal/`. `drv_wifi.c` calls `hal_wifi_init`.
- [ ] AC5 — `kernel/duneos_kernel/include/duneos/hal_wifi.h` still passes N1's checks: `grep -L 'esp_wifi\|esp_netif\|cyw43'` lists it, and `gcc -fsyntax-only -I kernel/duneos_kernel/include` on it exits 0. Each added prototype returns `int` 0 / -errno (ADR 001).
- [ ] AC6 — If Q2 holds: `drv_raw80211.c` includes no ESP-IDF header. The `ieee80211_raw_frame_sanity_check` override and the 802.11 transmit live under `arch/xtensa_esp32s3/hal/`. `-Wl,-zmuldefs` still applies to the kernel link. A host test of the shipped `drv_raw80211.c` with a fake HAL shows `open` → -1/`ENODEV` when the radio is not started, and `write` maps "not started" → `ENODEV`, "bad interface" → `ENXIO`, other → `EIO`, as today (`drv_raw80211.c:60-78`).
- [ ] AC7 — `abi.h`, `symbols.c` and `kernel/duneos_kernel/include/duneos/wifi.h` are unchanged (`git diff` empty).
- [ ] AC8 — `python3 tools/dbt.py flash kernel --build-only` passes with no new warning on `m5stack-cardputer`, `lilygo-t-embed-cc1101` and `kincony-A16`. The plain-ESP32 Ethernet path still builds.
- [ ] AC9 — `python3 tools/dbt.py port-inventory --check` passes. The `drv_wifi.c` row in `project/port-inventory.md` no longer lists `api`/`inc` kinds, and its Interface reads `HAL`/`OSAL`. Any new arch file gets its row.
- [ ] AC10 — Docs: the ADR 050 addendum and the CLAUDE.md Phase 26 row no longer say `drv_wifi.c` keeps `esp_heap_caps.h`. `ROADMAP.md:1781` is reworded to the boundary above and ticked. ADR 013 gains one paragraph on the HAL growth.
- [ ] AC11 — Board run on the CardPuter and the T-Embed (LEG-37):
  - `wifi_daemon` connects to a known AP and `ifconfig` shows an IP;
  - the `wifiscan` survey returns BSSes in both active and passive mode;
  - `tcp_client` completes a round trip;
  - three disconnect/reconnect cycles succeed, and the internal free RAM shown by `free` after cycle 3 is within 1 KiB of the value after cycle 1 (Q5);
  - a boot with WiFi started under RAM pressure logs `wifi init deferred` instead of aborting.

## Out of scope

- The blob's own OS adapter (ESP-IDF's `esp_wifi` component).
- `diag/ble_probe.c`.
- The plain-ESP32 Ethernet HAL's `esp_netif` (lwIP spec, prerequisite P6).
- An `esp_hosted` / P4 backend (Phase 28).
- Vendoring lwIP.
- The `duneos_wifi_*` signatures and any ABI change.
- A unified `hal_net.h` (ADR 013 rejects it).

## Risks

- **Bring-up order.** Merging the two bring-ups changes the order of NVS, event loop, `esp_wifi_init`, set_mode, the TCP/IP thread and the netif attach. The init path aborts on IDF `ESP_ERROR_CHECK`s, so the pre-flight must stay first. AC2(a) covers the order.
- **Survey dwell time.** The survey moves behind the HAL. The off-channel dwell must keep ESP-IDF's per-channel defaults (zeroed `scan_time`), or an associated link drops (`drv_wifi.c` comment above `:300`).
- **Extra stack frames.** One more frame on connect/scan paths running in daemon tasks. Measure the `wifi_daemon` stack in the board run (LEG-37).
- **raw80211 has no in-tree user.** No app under `apps/` opens `/dev/raw80211`, so AC6 is host-only.
- **The P4.** Whether `esp_wifi_remote`/`esp_hosted` offers the `esp_wifi_internal_tx`/`reg_rxcb` equivalents the HAL data path uses is unverified. This spec makes that question local to `hal_wifi.c`; it does not answer it.

## Open questions

- Q1 — Meaning of "the blob behind the OSAL": (a) DuneOS's WiFi driver free of ESP-IDF, with the blob reached only through `hal_wifi.c`; (b) DuneOS reimplementing the blob's OS adapter on the OSAL.
  Default: (a). The adapter is ESP-IDF's and only ever runs under ESP-IDF, so (b) buys nothing. Reword `ROADMAP.md:1781`.
- Q2 — Include `drv_raw80211.c`?
  Default: yes. It is the other kernel blob user, and it carries a blob-internal symbol override that must not stay in portable code.
- Q3 — Where the RAM pre-flight lives: (a) `drv_wifi.c` through `osal_mem_info`, thresholds unchanged; (b) inside `hal_wifi_init`, as a backend-specific watermark.
  Default: (a). The 55 KiB also covers the lwIP bring-up, which is kernel-side. A backend with different needs can refuse with `-ENOMEM` on its own.
- Q4 — Where the lwIP start (TCP/IP thread plus IDF ISN hook) lives: (a) an ESP-IDF stack-start file under `arch/xtensa_esp32s3/`; (b) a kernel file behind `#ifdef ESP_PLATFORM`.
  Default: (a). It keeps `CONFIG_LWIP_*` and `lwip_default_hooks.h` out of `kernel/`, and the lwIP decision spec relies on it.
- Q5 — Leak tolerance for the reconnect cycles.
  Default: 1 KiB.
