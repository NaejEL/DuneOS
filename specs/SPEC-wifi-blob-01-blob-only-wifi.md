Status: APPROVED (owner, 2026-12-20: ADR 078 accepted with the ADR 050 amendment)
Blocking questions: none
Priority: 3
Files scope: specs/SPEC-wifi-blob-01-blob-only-wifi.md, third_party/DEPENDENCIES.yaml, NOTICE, tools/dbt/deps.py, tools/dbt/cli.py, tools/dbt/release.py, tools/dbt/tests/test_dependencies_manifest.py, tools/dbt/tests/test_deps_*.py, tools/dbt/tests/test_rtos_fork_confinement.py, tools/dbt/tests/test_wifi_blob_confinement.py, tools/dbt/tests/test_release*.py, kernel/duneos_kernel/include/duneos/osal.h, kernel/duneos_kernel/src/osal_freertos.c, kernel/duneos_kernel/src/osal_pthread.c, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/CMakeLists.txt, arch/xtensa_esp32s3/arch.cmake, arch/xtensa_esp32s3/hal/hal_wifi.c, arch/xtensa_esp32s3/hal/hal_raw80211.c, arch/xtensa_esp32s3/hal/wifi_blob*.c, arch/xtensa_esp32s3/hal/wifi_blob*.h, arch/xtensa_esp32/arch.cmake, arch/xtensa_esp32/hal/wifi_blob*.c, arch/xtensa_esp32/hal/wifi_blob*.h, arch/riscv32/arch.cmake, sdkconfig.defaults, tests/host/Makefile, tests/host/.gitignore, tests/host/test_osal*.c, tests/host/test_wifi_blob*.c, tests/host/stubs/**, tests/board/wifi-blob.yaml, project/wifi-blob-inventory.md, project/port-inventory.md, docs/adr/078-third-party-stacks.md, docs/adr/README.md, docs/adr/050-osal-boundary.md, docs/adr/013-network-architecture.md, docs/adr/002-osal-api.md, docs/dev/**, ROADMAP.md, CHANGELOG.md, CLAUDE.md, .github/workflows/ci.yml, LICENSES/**, .knowledge/**
Depends on: none for stages 01 and 02. Stages 03 to 05 depend on NET-CORE-01 merged, because it rewrites drv_wifi.c, wifi_netif.c, lwip_start_idf.c, hal_lwip_dhcps.c and the same arch.cmake, and records the RAM baseline this work compares against. NET-RAM-01's measurement procedure is used once it is merged. Until then the procedure of stage 01's AC5 applies.
Delivered when: THIS CYCLE delivers stages WIFI-BLOB-01 and WIFI-BLOB-02 only (AC1-AC10); AC11-AC26 are later cycles of this spec and stay unchecked. each stage is delivered on its own, when the verifier approves its host and build criteria and its listed board runs pass headless before merge. Stage 01: no board run beyond the RAM baseline. Stage 02: LEG-37 boot run on CardPuter USB 3-2, T-Embed USB 3-4, M5Stack Core /dev/ttyUSB0 and Guition USB 3-1. Stages 03 and 04: the wifi-blob scenario on CardPuter and T-Embed, plus the M5Stack Core regression run. Stage 05: the scenario on the M5Stack Core. The milestone is delivered when stage 05 is.
Verified: factory-run-20261220-024245

Not in scope: every bspgen-generated file, boards/**, profiles/**, dependencies.lock, third_party/cjson/**, third_party/littlefs/**, third_party/picolibc/**, third_party/nanosvg/**, kernel/duneos_kernel/src/drivers/net/**, kernel/duneos_kernel/src/vfs/**, arch/xtensa_esp32s3/hal/hal_wifi_hosted.c, arch/xtensa_esp32s3/hal/hal_companion_hosted.c, arch/xtensa_esp32s3/hal/lwip_start_idf.c, arch/xtensa_esp32s3/hal/hal_lwip_dhcps.c, arch/xtensa_esp32/hal/hal_eth.c, platform/esp_idf/duneos_hosted/**, firmware/**, apps/**, libdune/**, sdk/**.

# SPEC — WIFI-BLOB: the WiFi driver runs on the Espressif blob alone (stages WIFI-BLOB-01 to WIFI-BLOB-05)

## Context

- **What the owner wants (2026-12-20):** the WiFi driver uses only the Espressif blob. [ADR 078](docs/adr/078-third-party-stacks.md), class B, is the policy.
- **What is already done.**
  - `drv_wifi.c`, `wifi_netif.c` and `drv_raw80211.c` reach the radio only through `hal_wifi.h` (OSAL-04).
  - The WiFi `struct netif` and DHCP client are the kernel's (N3), so dropping `esp_netif` from the WiFi path does **not** need our own lwIP glue first: it already exists. The 2026-12-19 CardPuter map has no `libesp_netif.a`.
- **What remains**, all in `arch/xtensa_esp32s3/hal/hal_wifi.c`:
  - `nvs_flash_init` (line 89)
  - `esp_event_loop_create_default` and a `WIFI_EVENT` handler (lines 96 and 368-396)
  - `esp_wifi_init(WIFI_INIT_CONFIG_DEFAULT())` (lines 99-100), which is ESP-IDF's wrapper `esp_wifi/src/wifi_init.c`, not the blob. It runs `coex_init`, then `esp_wifi_init_internal` with `esp_adapter.c`'s 122-member `wifi_osi_funcs_t` (version 0x8), PHY modem init and `esp_supplicant_init`.
  - Two more NVS users: `esp_phy`'s calibration store (`CONFIG_ESP_PHY_CALIBRATION_AND_DATA_STORAGE=y`) and the blob's own `_nvs_*` table members (`CONFIG_ESP_WIFI_NVS_ENABLED=y`). `esp_wifi_set_storage(WIFI_STORAGE_RAM)` is already called.
  - The supplicant calls `esp_event_post` in `esp_common.c:403,416`.
- **What links on the CardPuter today** (rough parse of the 2026-12-19 map; flash / DRAM / IRAM bytes):
  - nvs_flash 15788 / 24
  - esp_event 2801 / 4
  - esp_wifi wrapper 2522 / 486 / 297
  - esp_phy 3025 / 52 / 284
  - Runtime RAM is not measured. ESP-IDF's default event task has a 2304 B stack and a 32-entry queue.
- **Plain ESP32 (M5Stack Core).** It compiles the same `hal_wifi.c`, because the Xtensa `arch.cmake` guard covers it, but needs its own adapter (`esp_wifi/esp32/esp_adapter.c` differs). `arch/xtensa_esp32s3/arch.cmake:115` adds `esp_netif` for every `IDF_TARGET esp32` board, for the kincony-A16's Ethernet.
- **Guition JC4880P443C.** Its P4 has no radio. `hal_wifi_hosted.c` drives an ESP32-C6 through esp_hosted and esp_wifi_remote, includes `esp_event.h`, and the blob runs inside the companion firmware ([ADR 076](docs/adr/076-companion-firmware.md)).
- **Order relative to the network work:**
  - **NET-CORE-01** first: same files, plus its RAM record.
  - **NET-SVC-01** is userspace, excludes `kernel/**` and `arch/**`, and can proceed in parallel.
  - **lwIP vendoring** is unrelated: the blob imports no lwIP symbol. ADR 078 brings ADR 013's lwIP trigger forward to the ESP-IDF targets, after NET-CORE-01, independently of these stages.
- **Measurement tools that exist:** `free` (INTERNAL free and largest block), `iw scan|status|disconnect|reconnect`, `ifconfig`, `ping <host> [count]`, `klog`, and `dbt shell script <yaml> --usb <port>`. `iw join` takes credentials and must not be used.

## Scope

1. **WIFI-BLOB-01 — manifest, pins, inventory, RAM baseline.** No change to the image.
   - `third_party/DEPENDENCIES.yaml` and its gates (ADR 078, Tracking).
   - `dbt deps --check` and `dbt deps report --board <b>`: the blob imports by kind, and per-component static sizes from that board's map.
   - A tracing build option of no shipped profile that logs every NVS and event call the blob makes.
   - `project/wifi-blob-inventory.md` and the RAM baseline.
   - ADR 078 and its pointers.
2. **WIFI-BLOB-02 — the OSAL grows what the adapter needs.**
   - The missing OSAL calls from ADR 078 class C (event groups, recursive mutexes, queue send-to-front, an "in ISR" query, a per-task semaphore, tick conversion, max priority, a µs one-shot timer), host-tested.
   - A ratchet test for Espressif-only FreeRTOS identifiers.
   - No call site changes.
3. **WIFI-BLOB-03 — DuneOS's adapter on ESP32-S3.**
   - `arch/xtensa_esp32s3/hal/wifi_blob*.c` implements the whole adapter table on the OSAL and arch code, plus the bring-up `wifi_init.c` did.
   - Events reach `hal_wifi`'s callback without `esp_event`.
   - `esp_event` and the wrapper objects leave the CardPuter and T-Embed images.
   - Plain ESP32 keeps the ESP-IDF path, selected per SoC.
4. **WIFI-BLOB-04 — NVS leaves.**
   - The blob's NVS members are backed in RAM.
   - The PHY calibration record is kept in the existing `phy_init` partition through `hal_flash`, with validation and a fallback to full calibration.
   - `nvs_flash` leaves the S3 images. The `nvs` partition stays in the table.
5. **WIFI-BLOB-05 — plain ESP32.**
   - The esp32 adapter under `arch/xtensa_esp32/hal/`.
   - The M5Stack Core image carries no `esp_event`, `nvs_flash`, `esp_wifi` wrapper or `esp_netif` object (the kincony-A16 keeps `esp_netif` until NET-CORE-02).
   - A final confinement test.

## Acceptance criteria

### WIFI-BLOB-01
- [ ] **AC1 — Manifest content.** `third_party/DEPENDENCIES.yaml` exists, with one entry for each of: cjson, littlefs, picolibc, nanosvg, esp-idf, esp-lwip, espressif-mbedtls, esp-idf-freertos, esp32-wifi-lib, esp-phy-lib, esp-coex-lib, wpa_supplicant, tinyusb, esp_tinyusb, esp_hosted, esp_wifi_remote, wifi_remote_over_eppp, eppp_link, esp_serial_slave_link. Each entry has the ADR 078 fields. Verified by reading the file and by AC2.
- [ ] **AC2 — Manifest gate.** `python -m pytest tools/dbt/tests/test_dependencies_manifest.py` passes. Each rule has a negative case built in `tmp_path` that makes it fail:
  - each `.gitmodules` path's index gitlink equals its entry's `commit`;
  - each pin in every tracked `idf_component.yml` equals its entry's version;
  - no tracked file under a `patches: none` class A path;
  - an `owned` entry has a README naming its upstream commit and the word `ALTERED`;
  - each SPDX id has a file under `LICENSES/`.
- [ ] **AC3 — Machine-local check.** `python3 tools/dbt.py deps --check` exits 0 on a clean tree with the ESP-IDF tree named by `.duneos_idf`. It exits non-zero, naming the item, when a recorded blob commit or `ESP_WIFI_OS_ADAPTER_VERSION` differs. A pytest against a fake IDF tree in `tmp_path` covers both outcomes, entering through `dbt.cli.main()`.
- [ ] **AC4 — Report command.** `python3 tools/dbt.py deps report --board m5stack-cardputer` prints:
  - the blob's external imports, grouped as libc/libgcc, ROM-resolved, adapter-table and SDK-source;
  - the flash, DRAM and IRAM bytes of `libesp_wifi.a`, `libesp_event.a`, `libnvs_flash.a`, `libesp_netif.a`, `libesp_phy.a`, `libesp_coex.a`, `libwpa_supplicant.a`, `libtfpsacrypto.a`, `liblwip.a` and each blob archive.
  - The grouping and the map parse are pure functions, tested on constructed inputs (`tools/dbt/tests/test_deps_report.py`).
- [ ] **AC5 — Inventory and RAM baseline.** `project/wifi-blob-inventory.md` records:
  - the AC4 output for the CardPuter, T-Embed and M5Stack Core;
  - the NVS keys and event ids seen with the tracing option on the CardPuter;
  - from `tests/board/wifi-blob.yaml`, run by `dbt shell script ... --usb 3-2` / `--usb 3-4` / the M5Stack Core's `/dev/ttyUSB0`: the `free` INTERNAL free and largest block at idle, after WiFi init, after `iw reconnect` and an address in `ifconfig`, and after `ping <gateway> 5`.
- [ ] **AC6 — ADR and doc pointers.** `docs/adr/078-third-party-stacks.md` is already written and accepted (do not rewrite its decisions; fix only links and the README row).
  - `docs/adr/078-third-party-stacks.md` exists with a row in `docs/adr/README.md`.
  - ADR 050's OSAL-04 addendum and ADR 013's lwIP addendum each carry a pointer sentence to it.
  - `ROADMAP.md` Phase 34 lists WIFI-BLOB-01..05.
  - `project/port-inventory.md` links the manifest.
- [ ] **AC7 — Build and gates.** `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for every board in `boards/`. `python3 tools/dbt.py test` passes.

### WIFI-BLOB-02
- [ ] **AC8 — New OSAL calls.** `osal.h` declares the calls listed in Scope 2, each returning `int` 0 / -errno where it can fail (ADR 001). `osal_freertos.c` and `osal_pthread.c` implement them. `make -C tests/host test` runs a new `test_osal_*` suite covering each one, including an event-group wait with timeout and a µs timer firing once.
- [ ] **AC9 — Fork ratchet.** `tools/dbt/tests/test_rtos_fork_confinement.py` passes. `xTaskCreatePinnedToCore`, `xTaskCreateStaticPinnedToCore`, `xPortGetCoreID`, `xTaskGetStackStart`, `portMUX_TYPE` and `portENTER_CRITICAL(` outside comments appear only in today's files: `osal_freertos.c`, `osal.h`, `loader.c`, `drv_gpio.c`, `arch/**`, plus `drv_input.c`, `drv_ir.c`, `drv_subghz_rx.c` and `drv_usb_cdc.c`, which already hold `portMUX_TYPE`. A constructed file outside that list makes it fail.
- [ ] **AC10 — RAM and boot.**
  - The PR records the `dbt deps report` kernel size delta, plus `free` at idle on all four bench boards before and after.
  - Idle INTERNAL free drops by at most 256 B.
  - The LEG-37 run passes: 3 cold boots per board, boot-stack margin ≥ 844 B as reported by `free`.

### WIFI-BLOB-03
- [x] **AC11 — Adapter table.** `arch/xtensa_esp32s3/hal/wifi_blob*.c` defines a `wifi_osi_funcs_t` with every member set, and `_Static_assert`s on `ESP_WIFI_OS_ADAPTER_VERSION == 0x00000009` (ESP-IDF 6.1.1) and on `sizeof(wifi_osi_funcs_t)`. It includes no `freertos/` header and names no `xTask`/`xQueue`/`xSemaphore` identifier (checked by `test_wifi_blob_confinement.py`).
- [x] **AC12 — No event loop or NVS calls in the HAL.** `hal_wifi.c` includes neither `esp_event.h` nor `nvs_flash.h`. On ESP32-S3 no file under `arch/` or `kernel/` calls `esp_event_*` or `esp_wifi_init(`, except `hal_wifi_hosted.c`, `hal_companion_hosted.c` and the plain-ESP32 selection that stage 05 removes (`test_wifi_blob_confinement.py`).
- [x] **AC13 — Event translation.** The blob-event to `HAL_WIFI_EVENT_*` translation is a pure function. `tests/host/test_wifi_blob_events.c` covers STA connected and disconnected, AP station connected and disconnected, scan done, and an unknown id (dropped, no crash).
- [x] **AC14 — Adapter on the host.** The adapter's OSAL-mapped members (semaphores, mutexes, queues, event groups, timers, malloc by class) compile with host gcc against `osal_pthread.c`. `tests/host/test_wifi_blob_osi.c` exercises each.
- [x] **AC15 — Image content.** After `flash kernel --build-only` for `m5stack-cardputer` and `lilygo-t-embed-cc1101`, `dbt deps report` shows 0 bytes from `libesp_event.a` and from `libesp_wifi.a`'s `wifi_init`, `esp_adapter`, `wifi_default` and `wifi_netif` objects. The output is pasted in the PR.
- [ ] **AC16 — Scenario on S3.** `tests/board/wifi-blob.yaml` passes headless on USB 3-2 and USB 3-4:
  - `iw dev wlan0 scan` lists at least one AP;
  - `wpa_cli reconnect`, then `wpa_cli status` shows an IPv4 address;
  - `ping -c 5 1.1.1.1` gets at least 4 replies (a router may not answer one itself);
  - 10 `wpa_cli disconnect`/`wpa_cli reconnect` cycles each regain an address;
  - `ap_smoke` starts and stops the AP 5 times;
  - `klog` shows no `E ` line from the WiFi HAL;
  - 3 cold boots per board.
- [x] **AC17 — RAM on S3.** `project/wifi-blob-inventory.md` has the readings of the CardPuter beside those of the ESP-IDF wrapper on the same board and script: 552 B better at rest and 1768 B better associated. The network stack's first traffic takes 2628 B once with either; the 10 cycles after it stay within 512 B (20 B measured). The T-Embed's readings are open.
- [ ] **AC18 — Plain-ESP32 regression.** The M5Stack Core still builds through the ESP-IDF path, and the same scenario without `ap_smoke` passes on `/dev/ttyUSB0`.

### WIFI-BLOB-04
- [ ] **AC19 — Blob NVS in RAM.** The blob's `_nvs_*` members are served from RAM. `tests/host/test_wifi_blob_nvs.c` covers open, set, get of each width, blob, commit and erase, plus a get before set returning not-found.
- [ ] **AC20 — Calibration record validation.** The calibration record carries a version, the MAC and a CRC. `tests/host/test_wifi_blob_phycal.c` accepts a valid record and rejects truncated, wrong-CRC, wrong-MAC and wrong-version records. A rejected record leads to full calibration and a rewrite.
- [ ] **AC21 — NVS out of the S3 images.** `sdkconfig.defaults` sets `CONFIG_ESP_PHY_CALIBRATION_AND_DATA_STORAGE=n` and `CONFIG_ESP_WIFI_NVS_ENABLED=n`. `dbt deps report` shows 0 bytes from `libnvs_flash.a` for the CardPuter and T-Embed. No file under `kernel/` or `arch/` calls `nvs_*`, except the hosted files.
- [ ] **AC22 — Calibration on the board.**
  - Two cold boots per S3 board: the second logs one `klog` line saying the stored calibration was used, and the AC16 scenario passes.
  - The time from `hal_wifi_init` to a completed `iw scan` is recorded for both boots.
  - The AC17 RAM table is repeated, and INTERNAL free is not lower than stage 03's.
  - `/data/wifi/known.yaml` is neither opened for writing nor printed (the `klog` and script transcript show no write to it).

### WIFI-BLOB-05
- [ ] **AC23 — esp32 adapter.** `arch/xtensa_esp32/hal/wifi_blob*.c` implements the esp32 adapter under the AC11 rules. The plain-ESP32 ESP-IDF selection is gone.
- [ ] **AC24 — M5Stack Core image content.** `dbt deps report --board m5stack-core` shows 0 bytes from `libesp_event.a`, `libnvs_flash.a`, `libesp_netif.a` and the AC15 wrapper objects. `kincony-A16` builds, and keeps `esp_netif` for Ethernet.
- [ ] **AC25 — Scenario on the M5Stack Core.** AC16's scenario with `ap_smoke`, plus 3 cold boots, passes on `/dev/ttyUSB0`. Its RAM table is recorded, and INTERNAL free is not lower than its stage-01 baseline.
- [ ] **AC26 — Final confinement and docs.**
  - `test_wifi_blob_confinement.py`'s allowlist is just the hosted files and `arch/xtensa_esp32/hal/hal_eth.c`.
  - `project/port-inventory.md` marks the WiFi rows as "DuneOS adapter".
  - `docs/dev/**` describes the WiFi stack without ticket IDs (`test_wiki_is_product_docs.py` passes).
  - `DUNEOS_ABI_VERSION` is unchanged at every stage.

## Out of scope

- The hosted path (Guition, `esp_wifi_remote`, `esp_event` there), and the C6 companion firmware.
- Replacing the `esp_phy`/`esp_coex` sources or wpa_supplicant.
- Vendoring lwIP or mbedTLS. Freeing the 24 KiB `nvs` partition, a bspgen change. BT, and the esp32c3 and P4 boards beyond their build gate.
- Splitting `osal_freertos.c` into standard and Espressif parts (Phase 29).
- Any change to credentials (`/data/wifi/known.yaml`).
- Anything that plays sound or drives a motor on a board.

## Risks

- **Hidden blob expectations.** The blob may expect `esp_timer` semantics, priorities or core pinning beyond the table, for example the WiFi task core. Stage 01's tracing build and stage 03's scenario catch these. A wrong `_wifi_int_disable` or spinlock shows up as rare deadlocks, hence the 10-cycle loop and the cold boots.
- **RAM-02.** The heap code is in flash, so the adapter's ISR-reachable members (`_set_isr`, `_ints_on`, `_queue_send_from_isr`, `_semphr_give` from ISR) must not allocate. `test_ram02_static_ram.py` must still pass.
- **LEG-37.** Stage 02 adds OSAL code to every board's kernel (the kernel is WHOLE_ARCHIVE). Stage 03 changes the boot path to WiFi bring-up. Both need board runs before merge. A stack-overflow watchpoint is armed.
- **Errors instead of aborts.** ESP-IDF's wrapper `ESP_ERROR_CHECK`s are replaced by our code. Every failure returns -errno to `drv_wifi.c`'s existing pre-flight and must never abort (CLAUDE.md lesson).
- **ESP-IDF upgrades.** The `idf-611-trial` branch would change the adapter version or the blob commits. AC3 refuses the build until the adapter and the manifest move together.
- **Calibration.** A bad record can degrade the RF, hence the validation and full-calibration fallback. Full calibration on every boot costs boot time, which AC22 records.
- **Plain ESP32 RAM.** The M5Stack Core has no PSRAM, and its RAM picture after NET-CORE-01 is not yet recorded. AC25 compares against its own baseline.

## Open questions (defaults taken)

- Q1 — The ADR number.
  Default: 078. The numbers 067, 069, 073 and 077 are held by unmerged changes. I found 070 nowhere; it is not chosen, to avoid colliding with a reservation I could not see.
- Q2 — Does "only the blob" also replace the `esp_phy`/`esp_coex` sources and wpa_supplicant?
  Default: no. They are SoC bring-up and blob-coupled source. Their NVS use is cut, and replacing them is a later item.
- Q3 — Where does PHY calibration live: (a) the existing `phy_init` partition through `hal_flash`, (b) a file under `/data`, (c) full calibration every boot?
  Default: (a). The partition already exists and is unused (`CONFIG_ESP_PHY_INIT_DATA_IN_PARTITION` is not set), it is readable before any file system is mounted, and it needs no bspgen change.
- Q4 — The blob's NVS members: RAM-only, or persisted?
  Default: RAM-only. DuneOS already sets `WIFI_STORAGE_RAM` and keeps credentials in `known.yaml`. Stage 01's trace confirms that nothing persisted is needed.
- Q5 — The supplicant's `esp_event_post` (`esp_common.c`).
  Default: the adapter provides `WIFI_EVENT` and an `esp_event_post` that forwards to the same event path, unless stage 01 shows the call is not compiled with DuneOS's sdkconfig.
- Q6 — The Guition hosted path.
  Default: out of this milestone, recorded in the inventory as "keeps `esp_event`". Its build gate runs every stage, and its boot run in stage 02.
- Q7 — The RAM ceilings (256 B for stage 02, no regression for stages 03-05, 512 B drift over cycles).
  Default: as written. They are measurable with `free`, and the owner ranks RAM first. NET-RAM-01 may replace them with its own method once merged.
- Q8 — Split `osal_freertos_esp.c` now?
  Default: no. Only the ratchet now. The split is a constant-behaviour refactor on the LEG-37 path that only a non-Espressif FreeRTOS target needs.
- Q9 — Stage granularity: five specs or one.
  Default: one spec file, five independently merged stages, each with its own board runs.
