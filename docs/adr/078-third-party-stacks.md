# ADR 078 — Third-party stacks: pinned upstream, SDK-supplied forks, vendor blobs under our own adapter, the RTOS behind the OSAL

**Status:** Accepted by the owner 2026-12-20 (the ADR 050 amendment included); its gates land with WIFI-BLOB-01. It amends [ADR 050](050-osal-boundary.md) (OSAL-04 addendum) and [ADR 013](013-network-architecture.md) (lwIP addendum, the mbedTLS line). It extends [ADR 063](063-app-libc-vendored-picolibc.md) and [ADR 065](065-sdk-boundary.md). The numbers 067, 069, 073 and 077 are held by unmerged changes, so the next free number is 078.

## Context

The owner's question (2026-12-20):
- WiFi must depend on ESP-IDF as little as possible, ideally on the blob alone. This is the hardest milestone before a non-Espressif MCU.
- How are lwIP, mbedTLS and the like managed?
- How are vendor forks handled: Espressif's dual-core FreeRTOS against the standard kernels STM32 and nRF52 would use?

What exists on `main`:
- **Pinned upstream submodules, unpatched, compiled in place:** `third_party/cjson` (c859b25), `third_party/littlefs` (6cb4e86) and `third_party/picolibc` 1.8.10 (51a8b32). The last is the app libc (ADR 063).
- **One adopted, altered copy:** `third_party/nanosvg`. Its README names upstream commit 239e102 and says "ALTERED SOURCE". Copies sit in `apps/system/iconcache` and `apps/system/execbench`.
- **ESP component-manager pins:** `platform/esp_idf/duneos_hosted/idf_component.yml` (esp_hosted ==2.11.7, esp_wifi_remote ==1.6.5 and three transitive pins).
- **SDK-supplied forks inside ESP-IDF v6.0.1:**
  - lwIP: espressif/esp-lwip, 2.2.0 line.
  - mbedTLS: espressif/mbedtls 4.0.0, with TF-PSA-Crypto.
  - FreeRTOS: ESP-IDF's dual-core fork. `CONFIG_FREERTOS_SMP` is not set.
- **What the WiFi path still takes from ESP-IDF.** N3 already removed `esp_netif` from it: no `libesp_netif.a` in the CardPuter map. OSAL-04 confined the rest to `arch/xtensa_esp32s3/hal/`:
  - `hal_wifi.c`: `nvs_flash_init`, `esp_event_loop_create_default` with `WIFI_EVENT` handlers, `esp_wifi_init(WIFI_INIT_CONFIG_DEFAULT())`.
  - `lwip_start_idf.c`: `tcpip_init` plus IDF's TCP ISN hook.
  - `hal_lwip_dhcps.c`: IDF's `dhcpserver`.
  - `esp_wifi_init` and `esp_wifi_connect` are **not** in the blob: they are `esp_wifi/src/wifi_init.c`. That file does `coex_init`, then `esp_wifi_init_internal` with the OS adapter table from `esp_wifi/esp32s3/esp_adapter.c`, then PHY modem init and `esp_supplicant_init`.
  - `esp_phy/src/phy_init.c` stores RF calibration in the NVS namespace `phy`, because `CONFIG_ESP_PHY_CALIBRATION_AND_DATA_STORAGE=y` by default.
  - The supplicant (`wpa_supplicant/esp_supplicant/src/esp_common.c`) itself calls `esp_event_post` for neighbour reports.
- **mbedTLS.** No DuneOS file calls mbedTLS or PSA. It is linked only for the supplicant (`CONFIG_ESP_WIFI_MBEDTLS_CRYPTO=y`, WPA3 SAE on) with hardware SHA, AES and MPI (`CONFIG_MBEDTLS_HARDWARE_*`).
- **Other ports do the same.** Zephyr's `hal_espressif`, NuttX and the Rust `esp-radio` crate each implement this adapter on their own RTOS. This is known from those projects, not checked here.

## Decision

Every dependency belongs to one class, and the class decides how it is pinned, patched, configured and replaced.

| Class | What | Policy |
| --- | --- | --- |
| **A — portable pure-C stack** | cJSON, LittleFS, FatFs, app PicoLibc; later upstream lwIP, mbedTLS/TF-PSA-Crypto, NimBLE host, LoRaMac-node | Pinned upstream submodule under `third_party/<name>`, **unpatched**. DuneOS's port layer lives outside the submodule. FatFs has no repository: a tracked copy, its digests in its README and checked by `dbt deps --check`. |
| **A' — adopted copy** | nanosvg | Allowed only where the change *is* the point (freestanding, no malloc). README with upstream commit and `ALTERED`. Never for a network or crypto stack: security fixes must flow from upstream. |
| **B — vendor binary** | ESP WiFi/PHY/coex blobs (and their SDK-source companion wpa_supplicant), BT controller, CYW43 firmware, STM32WB copro, nRF SoftDevice | Linked unmodified at the version the SoC SDK pins. **DuneOS implements the blob's OS adapter itself, on the OSAL and the arch HAL, under `arch/`.** |
| **C — RTOS kernel** | ESP-IDF FreeRTOS, upstream FreeRTOS-Kernel, others | Chosen per port, behind the OSAL ([ADR 050](050-osal-boundary.md)). |
| **D — SoC SDK and HAL** | ESP-IDF hal/ll/soc/esp_rom ld scripts/esp_hw_support/esp_phy/esp_coex sources, STM32Cube LL, nrfx, pico-sdk | Consumed only from `arch/` and `platform/`, at the SDK's version. Never vendored into `kernel/`. |
| **E — SDK-managed component** | esp_hosted, esp_wifi_remote | Exact pins in `idf_component.yml` plus `dependencies.lock` (LEG-07). Consumed from `arch/` and `platform/` only. |

### Class A: port layers and when each library moves to the vendored copy

- **Port layers.**
  - lwIP: `sys_arch` written on the OSAL. `lwipopts.h` is generated per board and profile from ADR 013's options record and `boards/<b>/ram_budget.yaml`. `test_lwip_options.py` keeps both realisations, `sdkconfig.defaults` and the generated header, equal to the record.
  - mbedTLS: a DuneOS config header, plus PSA drivers or ALT hooks for hardware crypto under `arch/<arch>/crypto/`.
  - Entropy for both comes from a HAL call that does not exist yet (`hal_*.h` has none today; `lwip_start_idf.c` calls `esp_fill_random`).
- **When each switches:**
  - **cJSON, LittleFS:** vendored everywhere already.
  - **PicoLibc:** the apps' copy is already vendored. The kernel keeps the SDK's libc on ESP-IDF targets and takes the submodule at the first non-ESP-IDF target (Phase 29, "Bundled PicoLibc").
  - **lwIP:** brought forward by the owner (2026-12-20): upstream lwIP 2.2.x is vendored **on the ESP-IDF targets**, not at the first non-ESP-IDF port. Doing it on the known architecture changes one variable at a time and is testable on today's bench; at the next port it would be mixed with a new chip, a new SDK and a new RTOS. It amends ADR 013's addendum. It runs after NET-CORE-01 (same seam files) and needs the `sys_arch` on the OSAL, the TCP ISN hook, and a DuneOS DHCP server (table below). The blob imports no lwIP symbol, so it is independent of WIFI-BLOB-03..05. `lwipopts.h` is generated from the RAM budget (NET-RAM-01), which is where the owner expects RAM below ESP-IDF's figure.
  - **mbedTLS / TF-PSA-Crypto:** also brought forward, with Phase 34's TLS work: upstream 4.x vendored on the ESP-IDF targets behind `duneos/tls.h`, hardware crypto as PSA drivers under `arch/`. To avoid two copies, the supplicant is switched in the same change either to that copy or to its internal crypto (`CONFIG_ESP_WIFI_MBEDTLS_CRYPTO=n`); the choice is decided by measured flash/RAM and WPA3 support. On the Pico W only TLS needs it, because the CYW43 firmware does WPA.
  - **NimBLE:** ESP-IDF's esp-nimble while the BT controller is ESP-IDF's blob. Upstream apache/mynewt-nimble at the first non-Espressif BLE target (nRF52840), where its open controller avoids the SoftDevice. Final say belongs to the BLE ADR (Phase 34).
  - **LoRaWAN:** upstream submodule from the start, since no SDK supplies one. Its own ADR picks the stack.
- **What DuneOS relies on from esp-lwip today, and what each becomes upstream-side:**

| ESP-IDF piece | Used by | Upstream-side |
| --- | --- | --- |
| `port/freertos/sys_arch.c` (mbox, sem, thread, per-thread netconn sem) | the whole stack | **Done:** `drivers/net/lwip_sys_arch.c` over `osal.h`, on the ESP-IDF targets too; the per-task semaphore is `osal_task_sem()` |
| TCP ISN hook (`CONFIG_LWIP_HOOK_TCP_ISN_DEFAULT`) | `lwip_start_idf.c` | `LWIP_HOOK_TCP_ISN` with lwIP contrib's RFC 6528 addon, secret from HAL entropy |
| `apps/dhcpserver` (Espressif's; upstream has none) | `hal_lwip_dhcps.c` (AP) | A DuneOS-owned server behind the same `hal_lwip_dhcps_*` seam that NET-CORE-01 reshapes |
| `esp_vfs` socket registration | gone with ESP-IDF's `sys_arch.c` | dropped |
| `LWIP_SOCKET_OFFSET` from `CONFIG_LWIP_MAX_SOCKETS` | socket bridge | plain `lwipopts.h` option |
| errno and libc type agreement | `socket_abi_freeze.c` | the same freeze, compiled against the vendored lwIP |
| `sockets_ext`, NAPT (off), lwIP SNTP (userspace since ADR 053) | nothing | dropped |

- **mbedTLS.** Espressif's fork adds hardware drivers, dynamic buffers and a certificate bundle. DuneOS uses none of them directly. Hardware crypto comes back as PSA drivers under `arch/` only when DuneOS ships TLS.
- **The WiFi supplicant's cryptography (2026-12-27).** The supplicant was mbedTLS's only user in the kernel, for SHA, AES and one curve. It now has its own back end (`platform/esp_idf/wpa_supplicant`), chosen on the CardPuter's map file: mbedTLS and its accelerator port took 106 KB of flash and 0.7 KB of static RAM.
  - SHA-1 and SHA-256, and AES, go block by block through `duneos/hal_crypto.h` to the chip's engines, without DMA, interrupt or mutex: the messages are at most a frame. The plain ESP32's SHA engine cannot load a state, so its SHA is software.
  - P-256 is `third_party/p256-m`, class A, compiled at -O2 whatever the board asks: below that the compiler branches on carries that hold secrets, and the build refuses it (`check_constant_time.py`). The plain ESP32 has no carry instruction, so p256-m uses 16-bit products there and a point multiplication takes 45 M instructions instead of 13 M. Twelve instructions of assembly in p256-m's multiply-and-add would bring it to about 18 M; measured, not applied: p256-m stays unmodified, and it has no way to take that function from outside. The big number engine is not used. ESP-IDF's supplicant did use it, through mbedTLS, which also makes about 70 additions in a multiplication where p256-m makes 256. The first board run shows the price (CardPuter as a WPA3 station, one round after against five before): 886 ms of computation in a join instead of 540. What a product costs on the engine is not measured yet; the choice waits for it.
  - ESP-IDF's component `mbedtls` is reduced to its headers and its component `efuse` to reads (`hal_efuse.c`), so a live call to mbedTLS or an eFuse write does not link.
  - WPA-Enterprise needs hostap's `eap_peer` files and a TLS library behind hostap's `tls.h`; it comes back with the TLS work above. An access point with a P-384 or P-521 SAE-PK key is refused.

### Class B: blobs run on DuneOS's own adapter

- **What leaves the image.** For an on-chip Espressif radio, DuneOS links `libcore`/`libnet80211`/`libpp`/`libphy`/`libcoexist` and the ROM ld scripts. Its own adapter replaces `esp_adapter.c` and `wifi_init.c`. The image then carries none of `esp_wifi`'s wrapper objects, `esp_event`, `nvs_flash` or `esp_netif`.
- **What the adapter does:**
  - Fills all members of `wifi_osi_funcs_t` for the pinned adapter version, with a `_Static_assert` on the version and the size.
  - Delivers blob events to the `hal_wifi` event callback from one small task (the callback waits for the TCP/IP thread, which may wait for the radio task), and defines `WIFI_EVENT` itself.
  - Backs the blob's `_nvs_*` members with RAM, consistent with `WIFI_STORAGE_RAM` and credentials in `/data/wifi/known.yaml`.
  - Stores PHY calibration through `hal_flash`, not NVS.
  - Reaches coexistence and interrupt allocation through `arch` code.
  - Runs the frame hooks (`esp_wifi_internal_tx`, `reg_rxcb`, `esp_wifi_80211_tx`) as today.
- **The adapter is per SoC.** esp32 and esp32s3 differ, for example in DPORT stalls and the interrupt matrix. It includes no `freertos/` header.
- **What stays from the SDK for now** (class D, its NVS use cut):
  - `esp_phy` and `esp_coex` sources (clock, modem power, calibration entry points).
  - wpa_supplicant: SDK source tied to the blob's internal API, consumed unmodified, pinned with the blob.
- **Licensing.**
  - The Espressif blobs are Apache-2.0 in object form, redistributable with the licence text. They sit with DuneOS's LGPL-3.0, since Apache-2.0 is GPLv3-compatible.
  - CYW43 host-driver, STM32WB copro (SLA0048) and SoftDevice terms are restrictive or vendor-specific. Each is checked when its port starts. Where an open controller exists (NimBLE on nRF52), it is preferred over the binary.
  - Companion firmware stays under [ADR 076](076-companion-firmware.md).
- **ABI risk.** A blob's ABI is that of one ESP-IDF version: the adapter version and magic, `wifi_init_config_t`, the ROM symbols. The blob's version is therefore the IDF tree's submodule commit, recorded in the manifest. `dbt deps --check` refuses a build whose IDF tree, blob commits or `ESP_WIFI_OS_ADAPTER_VERSION` differ from the record. An ESP-IDF bump is not done until the adapter is updated and the record changed in the same change.

### Class C: the RTOS behind the OSAL

- **The choice per port:**
  - Espressif chips: ESP-IDF's FreeRTOS while ESP-IDF is the SDK. Brought forward as a **trial** (owner, 2026-12-20): ESP-IDF v6.0.1 can build with the upstream Amazon SMP kernel instead of its fork (`CONFIG_FREERTOS_SMP`, marked "feature under development", not on the P4). A build-and-board trial on the S3 boards and the plain ESP32 proves that the OSAL and DuneOS run on the standard kernel before any non-Espressif port; it is adopted as the default only if the board runs and the RAM figures are no worse. A full replacement of the RTOS stays tied to leaving ESP-IDF, because ESP-IDF's own drivers depend on its kernel.
  - Non-Espressif targets: upstream FreeRTOS-Kernel as a pinned class A submodule, with upstream SMP (`configNUMBER_OF_CORES`, `configUSE_CORE_AFFINITY`) where dual-core is needed, for example RP2040.
  - Another kernel (Zephyr, …) only as a further OSAL backend decided at that port.
- **Where the Espressif fork shows today.** On `main` it appears only in:
  - `osal_freertos.c`: `xTaskCreatePinnedToCore` and `xTaskCreateStaticPinnedToCore`.
  - the `ESP_PLATFORM` part of `osal.h`: `xPortGetCoreID`, and `portMUX_TYPE` with `portENTER_CRITICAL(&mux)`.
  - `loader.c`: `xTaskGetStackStart`.
  - seven files with a direct `portMUX`: `drv_gpio.c`, `hal_logic.c`, `hal_eth.c`, `drv_input.c`, `drv_ir.c`, `drv_subghz_rx.c`, `drv_usb_cdc.c` (the allowlist of `test_rtos_fork_confinement.py`).
- **The split.** Done by OSAL-05B (addendum "OSAL-05B" of ADR 050): the file is split into `osal_freertos.c` (standard API only) and `osal_freertos_esp.c`, the ESP-IDF flavour of the backend header moved under `include/duneos/backend/esp_idf/`, and the standard part runs the conformance suite on upstream FreeRTOS-Kernel's GCC/Posix port on the host (`third_party/freertos-kernel`). What the first non-Espressif FreeRTOS target adds is its own port headers and the global `taskENTER_CRITICAL()`. As first written, the split was: at the first non-Espressif FreeRTOS target, the file splits into `osal_freertos.c` (standard API only, global `taskENTER_CRITICAL()`, affinity through `vTaskCoreAffinitySet`) and `osal_freertos_esp.c` (pinned create, `xPortGetCoreID`, per-lock spinlocks, `xTaskGetStackStart` behind a new OSAL call). Until then a ratchet test pins those identifiers to today's files. `osal_spinlock_t` stays the type. On a global-lock backend its granularity collapses, as it already does on the host.
- **The blob adapter's needs go through the OSAL too:**
  - tasks pinned to a core
  - binary and counting semaphores
  - recursive mutexes
  - queues, including send-to-front and from-ISR
  - event groups
  - a per-task semaphore
  - tick conversion and max priority
  - a µs one-shot timer
  - heap by capability class
  - The missing pieces are added to the OSAL, host-tested on `osal_pthread.c`.

### Class D/E: SDK HALs and components

- **Where they may be used.** Included only from `arch/<arch>/` and `platform/<sdk>/`. Ones that are not part of an installed SDK (nrfx, STM32Cube LL) may be pinned submodules under `third_party/`, compiled only by an `arch.cmake`.
- **Tie to the port inventory.** Each one's consumers are rows of `project/port-inventory.md`.

### Tracking

- **`third_party/DEPENDENCIES.yaml`.** One entry per dependency of every class, not only `third_party/`, with these fields:
  - `name`, `class`, `upstream`
  - `version`, `commit`: the gitlink, or the SDK's submodule commit
  - `license` (SPDX), `notice` (path to the licence text)
  - `patches: none|owned`
  - `consumers` (globs), `port_layer` (paths)
  - `switch`: the trigger that moves it to the vendored copy
- **Gates.**
  - `tools/dbt/tests/test_dependencies_manifest.py` reads the git index (LEG-38) and checks: gitlinks against the `commit` fields, component-manager pins against the entries, no tracked file under a class A path, `owned` entries carrying their README, every SPDX id present under `LICENSES/`.
  - `dbt deps --check` adds the machine-local checks: clean submodule worktrees, and the IDF tree's blob commits and adapter version.
- **Releases.** `dbt release` is to ship every `notice` beside `NOTICE`. Today it ships `NOTICE` alone; the rest is an open item of WIFI-BLOB-01 in `ROADMAP.md`.

## Consequences

- **Amendment to ADR 050.** OSAL-04's "DuneOS does not reimplement the blob's OS adapter" is reversed on Espressif chips with an on-chip radio. The hosted path (Guition P4, ESP32-C6 companion) keeps `esp_wifi_remote` and its `esp_event` until a later item. There the blob runs in the companion firmware, not in the DuneOS image.
- **Cost of an ESP-IDF bump.** Every bump now re-checks the adapter. That is the price of shedding `esp_event`, `nvs_flash` and the wrapper, and the gate makes it visible.
- **lwIP and mbedTLS are vendored on ESP-IDF first** (owner, 2026-12-20). An ESP32 board never carries two copies: each switch removes the SDK copy from the image in the same change, and `dbt deps report` shows it.
- **Docs.** `project/port-inventory.md` gains the manifest link. The WiFi-path rows move from `port` to "DuneOS adapter".

## Alternatives

- **Keep ESP-IDF's `esp_wifi` wrapper** (OSAL-04's option a). Rejected now: it keeps `esp_event`, `nvs_flash` and an event task on every WiFi board, and a non-ESP-IDF SDK on Espressif silicon would be impossible.
- **Vendor esp-lwip or espressif/mbedtls as submodules.** Rejected: that only changes who owns the fork (ADR 013, option B').
- **Patch upstream submodules with patch files.** Rejected: every bump re-merges the patches, and security fixes stop being a pin change.
- **Copy Zephyr's `hal_espressif` adapter.** Kept as a reference only. It is written against Zephyr's kernel API, not the OSAL.
- **Each SDK's own lwIP, mbedTLS and FreeRTOS on every port.** Rejected: that contradicts "same stack, same behaviour" (ADR 013, option D).

## Addendum — ESP-IDF 6.1.1 (2026-12)

The SDK-supplied forks are those of ESP-IDF v6.1.1 (commit 051e4c4e): lwIP (Espressif fork 2.2.0), mbedTLS 4.1.1, the WiFi, PHY and coexistence libraries, wpa_supplicant, and the OS adapter version 0x9 (0x8 in 6.0.1; on the S3 and ESP32 two members were renamed and none added); `third_party/DEPENDENCIES.yaml` records each commit and `dbt deps --check` refuses a tree that differs. `CONFIG_FREERTOS_SMP` is offered on the plain ESP32 only in 6.1, so the trial of the SMP kernel on the S3 boards is no longer possible there; the FreeRTOS core files DuneOS reads are byte-identical to 6.0.1.
