# Roadmap — platform phases (26 to 34)

Phases 26, 27, 28, 28.5, 29 to 34 and M5CORE-01 of the former single-file `ROADMAP.md`, moved verbatim by ROADMAP-SPLIT-01. The front page [`ROADMAP.md`](../../ROADMAP.md) links here.

### Phase 26 — OSAL and scheduler portability

**Swapped with the former Phase 26 (native VFS).** Reason: the OSAL is a smaller API surface, unblocks `dbt sim` sooner, validates the abstraction on 2 Espressif arches (Phase 28) before the riskier VFS rewrite, and provides the primitives (mutex, sem) the native VFS will use in Phase 27.

**Status: IN PROGRESS — the OSAL seam and the staged ABI migration (S1–S4) are all merged and board-validated ([ADR 050](../../docs/adr/050-osal-boundary.md); OSAL-01). The core purge of `freertos/*.h` and `esp_heap_caps.h` (OSAL-02) is landed in code and waits on its two-board hardware run; the app libc (OSAL-03) is delivered on the host gates and waits on its board run; WiFi-blob confinement (OSAL-04) passed its two-board run (2026-12-17) — see "Associated migrations".** Delivered as 4 independently-mergeable stages, risk rising last:
- **S1 — Introduce the seam (merged).** `duneos/osal.h` + `osal_freertos.c` as thin pass-throughs, wired into the kernel build; nothing calls them yet (dead-but-compiled). No ABI bump. Proves AC1 (header parses standalone), AC2 (cardputer `idf.py build` clean), AC8 (`pytest` green).
- **S2 — Route the core through OSAL (merged).** task.c, supervisor.c, init.c, klog.c, vfs_dev.c, vfs_tmp.c and loader.c's mutex call OSAL; direct primitives removed from those files (AC3 grep empty). Signatures still `esp_err_t`. No ABI bump (still 3). osal.h gained ISR critical-section wrappers (`osal_critical_enter_isr`/`_exit_isr`) for vfs_dev's select-notify ISR. CI builds all 4 boards + qemu-smoke were the S2 gate; host-side AC3 grep and AC8 pytest passed.
- **S3 — Migrate the 6 public signatures + ABI bump (merged; both boards validated).** `task.h` (1: `duneos_task_create`) and `supervisor.h` (5: `duneos_load_fn_t`, `duneos_run_fn_t`, `duneos_supervisor_init`, `_launch`, `_launch_policy`) → `int`/-errno, `esp_err.h` dropped from both headers, loader's `duneos_loader_load`/`duneos_loader_run` and every core caller (supervisor.c, init.c, api.c, symbols.c) converted, api.c dispatch-table casts removed, `DUNEOS_ABI_VERSION` 3→4 (`0.4.0`). _(detail: the spec's "Roadmap record")_
- **S4 — Host backend + host tests (merged).** `osal_pthread.c` (the POSIX-pthread backend, `#ifndef ESP_PLATFORM`, excluded from the ESP-IDF kernel build) + `tests/host/test_osal_{sem,queue,mutex}.c` wired into the host Makefile `TESTS` and picked up by `dbt test` (which runs `make -C tests/host test`). No ABI bump. Proves AC7 (`make -C tests/host` passes on gcc) and AC8 (`pytest` green).

Abstract FreeRTOS behind a clean interface, so the scheduler can be swapped. FreeRTOS stays the scheduler until DuneOS's own micro-scheduler measures better: see Phase 35, the owner's horizon (2026-12-20). The OSAL lets targets without native FreeRTOS (the Linux simulator, future architectures) use an alternative implementation. **API frozen by ADR 002, 003, 004 — do not deviate without a new ADR.**

- [x] **`duneos_osal.h`** (shipped as `kernel/duneos_kernel/include/duneos/osal.h`, S1/S2, OSAL-02): task (plus `osal_task_current`/`_name`/`_stack_high_water`, `osal_core_id`, `osal_yield_from_isr`), mutex, sem, queue, time, critical-section (incl. _(detail: the spec's "Roadmap record")_
- [x] **`freertos_osal.c`** (shipped as `osal_freertos.c`, S1): the FreeRTOS backend, built into the ESP-IDF kernel. Re-used across Xtensa + Espressif RISC-V; RP2040 SMP is Phase 29.
- [x] **`pthread_osal.c`** (shipped as `osal_pthread.c`, S4): POSIX-pthread backend (`#ifndef ESP_PLATFORM`), host-tested (`test_osal_{sem,queue,mutex}.c`). Wiring it into a real `dbt sim` target is Phase 29, with the first non-ESP-IDF target.
- [x] **WiFi blob confinement (OSAL-04, code landed; board run open)**: the WiFi driver (`drv_wifi.c`, `wifi_netif.c`, `drv_raw80211.c`) reaches the Espressif blob only through `hal_wifi.h`, `hal_lwip.h` and `osal.h`; every ESP-IDF WiFi, NVS, event, random and lwIP-hook call is under `arch/xtensa_esp32s3/hal/`. The blob's own OS adapter stays ESP-IDF's. Host suites `test_drv_wifi`, `test_raw80211`; board run on both boards (LEG-37) pending.
- [ ] **OSAL-05 — the OSAL as a backend contract a scheduler swap can rely on** ([spec](../../specs/SPEC-osal-05-scheduler-swap-readiness.md), [ADR 050](../../docs/adr/050-osal-boundary.md) addendum "OSAL-05: the backend contract"). Five stages, each merged on its own:
  - [x] **A — the contract and the conformance suite (host only, no target change).** Clauses C1-C18 in ADR 050, cited in `osal.h`; `tests/host/osal_conformance_suite.c` (backend-neutral, `portable` and `scheduler` tags) run by `test_osal_conformance` on `osal_pthread.c`, whose delete, suspend and mutex owner rules now follow the contract; `test_osal_contract_coverage.py` and `test_osal_suite_includes.py` keep clauses, tests and includes in step.
  - [~] **B — `osal.h` hermetic, the backend split, the suite on upstream FreeRTOS (GCC/Posix port).** `osal.h` takes its backend types and inlines from `duneos/osal_backend.h` (the ESP-IDF one is shadowed in by the kernel component's include path; the inlines stay inline, `nm` lists none out of line); `osal_freertos.c` is the standard-API part and `osal_freertos_esp.c` the Espressif part; `third_party/freertos-kernel` (V11.3.3, class C) is built by `test_osal_conformance_freertos`, 40 tests, 0 skipped, `scheduler` tests included, on the GCC/Posix port. Host and build gates delivered on every board; the boot run (LEG-37) is open.
  - [ ] **C — the supervisor and the loader on the contract only; task-local storage in the OSAL; an opt-in on-target conformance build.**
  - [ ] **D — the driver and arch purge (17 files) with the confinement ratchet.**
  - [ ] **E — the app-facing pthread surface on the OSAL (amends the POSIX-03 addendum).**

**Associated migrations — purging `freertos/*.h` and `esp_heap_caps.h` from the kernel core**:

> **Status (OSAL-02, code landed; board gate AC7 still open).** `freertos/*.h` is gone from
> `supervisor.c`, `task.c`, `symbols.c`, `vfs_dev.c`, and `heap_caps_*`/`esp_heap_caps.h` from
> `supervisor.c`, `symbols.c`, `vfs.c`, `loader.c`, `drv_fb_st7789.c`. Remaining, each its own slice:
> PicoLibc not yet vendored (OSAL-03; the WiFi driver's `esp_heap_caps.h` went with OSAL-04), `loader.c` still includes `freertos/*.h` for `xTaskGetStackStart`/`portSTACK_GROWTH`.
> Phase 26 is "code-core complete" once the LEG-37 two-board run of OSAL-02 passes.

- [x] **`task.h`, `supervisor.h`**: public `esp_err_t` signatures migrated → `int` (-errno) in S3; `esp_err.h` dropped from both headers.
- [x] **`supervisor.c`, `task.c`, `symbols.c`, `klog.c`, `api.c`** — done in OSAL-02. `vApplicationStackOverflowHook` now lives in `osal_freertos.c` and calls the supervisor's handler through `osal_set_stack_overflow_handler` [detail](../roadmap-archive.md#r-025)
- [x] **`esp_rom_printf` → `osal_panic_print()`**: done — `supervisor.c` and `loader.c` no longer call `esp_rom_printf` [detail](../roadmap-archive.md#r-026)
- [x] **`vfs_dev.c`, `vfs_tmp.c`** — done in OSAL-02. Note: `esp_vfs.h` stays, Phase 27 removes it.
- [x] **`drv_fb_st7789.c`**: PSRAM framebuffer through `osal_mem_alloc(size, OSAL_MEM_EXTERNAL)`, its lock an `osal_mutex_t`. [detail](../roadmap-archive.md#r-027)
- [x] **`duneos_loader/src/loader.c`** — heap part done: app data pool → `OSAL_MEM_EXTERNAL` then `OSAL_MEM_INTERNAL`, ESP32 staging scratch → internal, exec pool → `osal_mem_aligned_alloc(…, OSAL_MEM_EXEC)`.
- [ ] **`loader.c` — `soc/soc.h`**: memory map constants (used by the internal range checks). Decision: (a) expose the ranges through a new `duneos_memmap_t` struct provided by arch.cmake (preferred), or (b) an arch-specific mini-header `hal_memmap.h`. To be settled at the start of the phase. Concerns only `loader.c` today.
- [x] **Reword the `task.h:8-10` comment** "FreeRTOS abstraction" → "OSAL abstraction".
- [x] **OSAL-02 board gate (LEG-37)** — board run 1, 2026-12-14 (main `fc8c2e7`): CardPuter and T-Embed, no leak, no canary/WDT.

**Libc prerequisite — PicoLibc in `third_party/`** ([ADR 063](../../docs/adr/063-app-libc-vendored-picolibc.md), OSAL-03):

The kernel's libc stays `esp_libc`'s PicoLibc on ESP-IDF targets. Bundling PicoLibc for the kernel is the trigger point for the first target with no SDK libc (the Linux simulator, Phase 29); the apps' libc does not wait for it.

- [x] **`third_party/picolibc`**: git submodule at the tag `1.8.10`, unpatched upstream (the same strategy as cJSON/LittleFS). [detail](../roadmap-archive.md#r-028)
- [x] **`tools/dbt/toolchain/esp_idf.py`**: the app include path is the vendored tree, not the toolchain's.
- [x] **Layout and TLS gates**: `dbt libc-layout` keeps every libc type and value that crosses `duneos_api_t` equal between the app and kernel headers; `dbt build` refuses an app that carries TLS.
- [ ] **Kernel libc from `third_party/picolibc`** on targets whose SDK ships none (Phase 28.5/29).
- [ ] **Multi-SDK coherence**: the pico-sdk provides newlib (not PicoLibc) — slightly different `stdio`/`errno` behaviours. Use the bundled PicoLibc for **every app on every target**, and for the kernel wherever the SDK provides no libc (decision recorded by this phase, validated by Phase 29).

---

### Phase 27 — VFS rework and network stabilisation

**Status: IN PROGRESS.** Merged 2026-12-16/17, board runs passed on both boards: **N4** (#204, `poll()` on `/dev`, `vfs.h` → `int`/-errno, ABI 8) and the native VFS stages S0 (#208), S1 (#210), S2 (#211) and S4 (#214). Delivered on host and build gates, board run pending (§6): VFS stage S3 (sockets are native fds) with the lwIP seam of the decision below. S5 (purge of `esp_vfs`) is delivered on host and build gates too. **N3** (#202, the kernel owns the WiFi `struct netif`) is done, board run passed 2026-12-17. The lwIP decision was taken 2026-12-17 (spec, option A, [ADR 013](../../docs/adr/013-network-architecture.md) addendum): `third_party/lwip` is vendored at the first non-ESP-IDF target, not in this phase.

**Swapped with the former Phase 27 (OSAL).** Reason: see Phase 26. The native VFS needs the OSAL primitives (a mutex for the VFS global structures, a sem for the `poll`/`select` wait queues), so it cannot be written before.

Prepare the network stack before facing the WiFi decoupling. **API frozen by ADR 001 and 005 — -errno codes, documented path conventions.**

**Remaining hardware DHI migrations** (the only ones still on `driver/spi_master.h` after Phase 24a):

- [ ] **`vfs.c` SD init**: replace `driver/spi_master.h` + `driver/gpio.h` (the SD card's SPI bus init) with `hal_spi.h` + `hal_gpio.h` — the implementations already exist, migration only.
- [ ] **`display/st7789_hw.c/.h`**: replace `driver/spi_master.h` with `hal_spi.h` — `spi_device_handle_t` types encapsulated in the implementation, the public header purged of `esp_err.h`.

**Network architecture** — frozen by [ADR 013](../../docs/adr/013-network-architecture.md): POSIX sockets + lwIP (ESP-IDF's on ESP-IDF targets, vendored at the first non-ESP-IDF target, addendum 2026-12-17) + a per-medium HAL (`hal_wifi.h` ≠ `hal_eth.h`) + lwIP's `struct netif` directly as the registry. No `duneos_netif_t` wrapper. No `esp_netif`.

**lwIP** — decided 2026-12-17 (owner, option A of `specs/SPEC-net-lwip-01-stack-decision.md`, ADR 013 addendum): ESP-IDF's lwIP on ESP-IDF targets behind a narrow seam; upstream lwIP vendored when the first non-ESP-IDF target arrives.

- [x] **The decision and the seam it needs under every option** (P1-P5), delivered on host and build gates with S3: the ADR 013 addendum (options, the retained one, the trigger, the options record) [detail](../roadmap-archive.md#r-029)
- [ ] NET-ETH-01 (P6): plain-ESP32 Ethernet off `esp_netif` onto a kernel-owned `struct netif`. A separate slice, with its own board run on the kincony-A16.
- [ ] **Moved to the first non-ESP-IDF phase (Phase 29 or the host simulator)**: the `third_party/lwip` git submodule (the 2.2.x line matching ESP-IDF's base, a DuneOS `sys_arch` on the OSAL, the options record as its configuration), and `tools/dbt/toolchain/esp_idf.py` linking it explicitly instead of the `lwip` component.

**Network HAL (split per medium, ADR 013)**:

- [x] **`kernel/duneos_kernel/include/duneos/hal_wifi.h`**: pure C interface — `hal_wifi_init/scan/connect_sta/disconnect/start_ap/get_rssi/set_event_cb` + `hal_wifi_tx_packet` + an RX callback. _(detail: the spec's "Roadmap record")_
- [x] **`kernel/duneos_kernel/include/duneos/hal_eth.h`**: MAC control — `hal_eth_init/tx/set_rx_cb/get_stats`. **Exists**, implemented in `arch/xtensa_esp32/hal/hal_eth.c` by the kincony-A16 board work — see the RMII bullet below, which already said so. Its backend is still `esp_netif` + esp_eth; **what remains in this phase is the rewrite onto vendored lwIP + `struct netif`, not the header.**
- [x] **`kernel/duneos_kernel/include/duneos/hal_phy.h`**: MDIO abstraction — `hal_phy_read/write/get_link`. [detail](../roadmap-archive.md#r-030)
- [x] **`arch/xtensa_esp32s3/hal/hal_wifi.c`**: wraps esp_wifi + esp_event as the ESP-IDF backend. **N1 (2026-12): landed with the header above, dead-but-compiled.**

**Link-layer drivers**:

- [~] **`kernel/duneos_kernel/src/drivers/net/wifi_esp.c`**: rewrite the current `drv_wifi.c` — uses `hal_wifi.h` (no more direct `esp_wifi`), registers an lwIP `struct netif` with a `linkoutput` callback, bridges packet rx_cb → `netif->input()`. **N3 (2026-12): code delivered, board run open.** `wifi_netif.c` owns the STA `struct netif` (`netif_add`/`tcpip_input`, `linkoutput` → `hal_wifi_tx_packet`, RX through `hal_wifi_set_rx_cb`, DHCP via lwIP); `drv_wifi.c` starts `tcpip_init` and keeps the radio control plane; `esp_netif` is off the WiFi path (it stays for the plain-ESP32 Ethernet HAL). ESP-IDF's bundled lwIP stays (vendoring above is deferred), no ABI change. Filename kept (`drv_wifi.c`). Host suite `tests/host/test_wifi_netif.c`; `specs/SPEC-net-n3-kernel-owns-wifi-netif.md`.
- [ ] **`drv_raw80211.c`**: stays functionally identical (802.11 injection bypassing the IP stack). Migrated to `hal_wifi.h` only for the shared initialisation config bits.
- [ ] **Loopback `lo`**: created at kernel init through native lwIP. Useful for tests without hardware ([[ADR-012]]).
**Network configuration API** (replacing the Linux ioctl/netlink mess):

- [ ] **`duneos_netif_set_ip/set_dns/get_status/list`**: header `kernel/duneos_kernel/include/duneos/netif.h`. Consumed by apps + `apps/system/bin/ifconfig`.
- [~] **`duneos_netif_wait_ip()`**: reimplemented on top of `struct netif` flags + `osal_sem`. Same public symbol. **N3 (2026-12): done for WiFi** (IP-up read from lwIP's extended netif callback, level-triggered fast path kept); board run open.

**Native VFS**:

- [x] **`vfs.h`**: the 7 public `esp_err_t` signatures are `int` (-errno) since N4 (ABI 8); `esp_vfs` stays underneath until the native VFS. Board run passed 2026-12-17.
- [~] **Native `duneos_vfs`** (S0-S5 delivered; S3 and S5 board runs pending, §6): `esp_vfs` replaced by native backends; `poll()`/`select()` and sockets wait on queues built on `osal_sem`.
  - [x] **S0, S1** (ADR 062): the pure core, then one dispatch point over an `esp_vfs` passthrough. S1 board run 2026-12-17 (main after #210, both boards): R1 boot (`VFS ready` with `/data /sd /tmp /dev`; boot stack peak CardPuter 4436/5632 B, T-Embed 4440/5632 B; internal free CardPuter 134748 B, T-Embed 233891 B), R2 files (`ls`, `/tmp` and `/sd` write/read/rm, 3-stage pipeline, `df`), R3 `poll_smoke` killed while blocked stops cleanly, R4 10 kill/relaunch cycles of launcher/settings/wifiscan, R6 `sd` eject/remount and an MTP 300 KB round trip with an identical md5: all passed, 0 alerts in klog.
  - [x] **S2** (`/dev` and `/tmp` native; `select`/`poll` on the native wait queues): merged (#211), board run passed 2026-12-17 (§6). [detail](../roadmap-archive.md#r-031)
  - [x] **S4** (LittleFS and FatFS native; `joltwallet/littlefs` removed): merged (#214), board runs passed 2026-12-17 (§6). [detail](../roadmap-archive.md#r-032)
  - [x] **S5** (purge; [ADR 062](../../docs/adr/062-native-vfs.md) S5): nothing under `kernel/`, `arch/` or `main/` registers with or includes `esp_vfs` (`test_esp_vfs_allowlist.py`), `CONFIG_VFS_MAX_COUNT` 12 to 4 (measured: 3 on every bench board), `struct dirent`/`stat`/`fd_set` pinned (`vfs_abi_freeze.c`); ABI unchanged. The console passthrough stays (Phase 28.5). Board run passed on both boards 2026-12-18 (§6).
  - [~] **S3** (sockets as native fds, [ADR 062](../../docs/adr/062-native-vfs.md) S3): `socket()`/`accept()` return native fds, socket I/O reaches lwIP from one file (`vfs/vfs_socket.c`), and one `select()`/`poll()` waits on devices and sockets together (read and write readiness) on the native wait queues, woken by lwIP's netconn callback, never by a poll loop. lwIP's `esp_vfs` registration is wrapped to nothing in `arch/`. Host and build gates (`test_vfs_socket`, `test_lwip_confinement.py`, `test_socket_abi_freeze.py`, `test_lwip_options.py`); no ABI change. Board runs R1, R3, R4, R5 and AC19 passed on both boards 2026-12-18; AC17 (a client killed mid-connection) still open (§6).
- [~] **VFS sockets**: delivered as VFS-NATIVE-01 S3 (sockets are native fds, one `select()`/`poll()` over devices and sockets, board run pending, §6); `hal_net.h` and the other network items below are separate.
- [x] **Userspace GPIO IRQ**: `GPIOCHIP_SET_IRQ` **delivered 2026-06-06** (2026 sprint) [detail](../roadmap-archive.md#r-033)

**RMII Ethernet** (optional, depends on the availability of a target board):

- [x] **ESP32 MAC (not the S3)**: the **kincony-A16** reference board delivered (`feature/kincony-a16`). [detail](../roadmap-archive.md#r-034)
- [ ] **Gap: `duneos_netif_wait_ip()` does not cover Ethernet.** The current implementation (`drv_wifi.c`) only listens to the WiFi event group; an `IP_EVENT_ETH_GOT_IP` does not wake the waiters. An app blocking on "network up" through that API therefore does not see the eth (workaround: query `/dev/eth0` / `duneos_eth_get_info`). The clean fix is the `wait_ip` reimplementation on top of the `struct netif` flags above; in the interim, have `hal_eth.c`'s `IP_EVENT` handler signal the same event group.

---

### M5CORE-01 — the M5Stack Core as a board

- [~] **The M5Stack Core** (spec): a plain ESP32 (16 MB flash, no PSRAM, 320x240 ILI9342C on SPI3, buttons A/B/C, IP5306 battery, MPU9250), image `m5stack-core-default`, shell on the CP2104 port. Four board keys came with it: `display.invert`, `hold_low_pins`, `buttons[].pull_up` and `imu` (the capability `imu` emits the chip's bus and address; the IMU library and the M5Bala balancing app are BALA-01). Delivered on the host and build gates; board runs open (§6 "Pending board runs"). No ABI bump.
- [~] **BALA-01 — a self-balancing app for the Core on the M5Bala base** (spec): `apps/user/bala` balances, drives, turns and does tricks (a 180 degree right turn among them), with its gains derived by an LQR from a documented plant model and its balance tilt trimmable; the tilt estimator is the complementary filter, not the Kalman filter the spec (Q1) preferred, because the closed-loop simulation (AC3) measured the Kalman filter's tilt error above the complementary filter's in the trim-error scenario (0.32 against 0.06 degrees RMS), so the spec's fallback applies and the Kalman filter stays selectable; `apps/system/bala_safe` zeroes the base at every boot. Built on reusable SDK pieces: `sdk/control` (PID, Kalman, complementary filter, ramps, dead-zone compensation, state feedback, LQR), the IMU in `sdk/sensor` (`imu.axes` in `board.yaml`), `sdk/motor` (the base) and the `sdk/ui` gauge widgets. Delivered on the host and build gates, closed-loop plant simulation included; the headless run and the owner sessions are open (§6 "Pending board runs"), and the row stays `[~]` until AC32-AC37 pass. The remote over WiFi is BALA-02. No ABI bump.

### Phase 28 — Espressif RISC-V ports: ESP32-C6 + ESP32-P4

**Depends on the Finished Xtensa product milestone** (above), which since 2026-12-17 includes the POSIX section, the end of Phases 26 and 27 and Phase 28.5: it opens when that milestone's port inventory is complete, and that inventory ([`project/port-inventory.md`](../port-inventory.md)) is its plan.

**Goal: validate that `arch/*/arch.cmake` really works on a second ISA.** The ESP32-C6 and ESP32-P4 are RISC-V but stay under ESP-IDF — same build system, new arch. If something breaks, it is a gap in the abstraction, not in the tooling.

**Unifying the `arch.cmake` guards** — foundations laid in Phase 24, what remains is the non-ESP-IDF use:

- [x] **`DUNEOS_ARCH` variable introduced**: the triple guard (`CONFIG_IDF_TARGET_ARCH_XTENSA` + `IDF_TARGET_ARCH` + `DUNEOS_ARCH`) is already in place in `arch/xtensa_esp32s3/arch.cmake`. [detail](../roadmap-archive.md#r-037)
- [ ] **Check the guard outside ESP-IDF**: test that a non-ESP-IDF toolchain plugin (Phase 29) can indeed activate an arch by setting only `DUNEOS_ARCH=<value>` before the configure step.

**Prerequisite: modularise the loader AND the exception handler (debt inherited from Phase 24)** — blocking before adding a second arch, otherwise all the ISA-specific code gets duplicated:

- [ ] **`duneos_arch_ops_t` interface**: define in `kernel/duneos_loader/include/duneos/arch_ops.h` a struct `{ int (*apply_reloc)(void *base, const Elf32_Rela *r, ...); const char *arch_name; }` that the arch registers through `duneos_loader_register_arch_ops(&ops)`. loader.c becomes arch-agnostic.
- [ ] **Extract the Xtensa logic from `loader.c`** into `arch/xtensa_esp32s3/reloc/loader_reloc_xtensa.c` (the stub has existed since Phase 24 but was never filled in — around 150 lines to move: R_XTENSA_32, R_XTENSA_SLOT0_OP, R_XTENSA_ASM_EXPAND, R_XTENSA_DIFF8/16/32 + the `apply_slot0_op` helper).
- [ ] **`duneos_arch_exception_t` interface**: define in `kernel/duneos_kernel/include/duneos/arch_exception.h` a struct `{ void (*install_handler)(int core_id, void (*on_crash)(int slot_id, uint32_t cause, uint32_t pc, uint32_t sp)); }`. The supervisor registers its `on_crash` callback once; the arch takes care of installing the real ISA-specific handler that unpicks the XtExcFrame / `mcause` / Cortex-M Fault status.
- [ ] **Extract the Xtensa exception handler from `supervisor.c`** into `arch/xtensa_esp32s3/exception/exc_xtensa.c`: `xt_set_exception_handler`, `xt_exc_handler`, `XtExcFrame`, `EXCCAUSE_*`, `XCHAL_EXCCAUSE_NUM`, the `app_exception_handler` helper and its dispatch through PS.INTLEVEL. supervisor.c keeps only the generic `on_crash` callback, which talks about slots (not CPU frames).
- [ ] **Update `arch/xtensa_esp32s3/arch.cmake`**: add `loader_reloc_xtensa.c` + `exception/exc_xtensa.c` to `DUNEOS_KERNEL_SRCS`. Likewise for `arch/riscv32/arch.cmake` when it is filled in (`reloc/loader_reloc_riscv.c` + `exception/exc_riscv.c`).
- [ ] **Validation**: `dbt flash kernel --build-only` on the CardPuter passes with the reloc + exception code in the arch files, not in loader.c / supervisor.c. Crash test (Phase 20 `test_hardening`): the crashing app is still intercepted and the slot killed cleanly.

**ESP32-C6 (RISC-V, RV32IMC)** — the RISC-V arch is then trivial to add because loader.c has been neutralised:

- [x] **`arch/riscv32/arch.cmake`** (PORT-P4-01, [ADR 074](../../docs/adr/072-riscv32-arch-layer.md)): the three-signal guard; it compiles the portable HAL files of `arch/xtensa_esp32s3/hal/` (a later rename) and `reloc/loader_reloc_riscv.c`.
- [x] **`arch/riscv32/reloc/loader_reloc_riscv.c`**: the RISC-V relocation arithmetic, extracted from `loader.c` and host-tested (`test_reloc_riscv`) [detail](../roadmap-archive.md#r-038)
- [ ] **`arch/riscv32/hal/hal_*.c`**: none needed by the P4 (the ESP-IDF peripheral APIs are shared); the C6 ADC may need one.
- [x] **`tools/dbt/toolchain/esp_idf.py`** finds `riscv32-esp-elf-gcc` and `buildall` builds RISC-V apps; LEG-24 closed.
- [ ] **`boards/esp32c6-devkitc/board.yaml`** + `bspgen`: the RISC-V reference board.

**ESP32-P4 (RISC-V RV32IMA, dual-core HP + LP)** — added without a new architecture:

- [~] **PORT-P4-01, the Guition JC4880P443C headless slice** (spec; the vendor spells it P443C, early press P433C). Delivered: `boards/guition-jc4880p443c`, bspgen `psram_type: hex` and `chip_rev_min`, the P4 kernel and `buildall`, two devkits in CI. Board run 2026-12-18 (§6): R1-R3, R5-R7 passed, R4 not met (no SD). It fixed `.sdata`/`.sbss` in RISC-V apps (`-msmall-data-limit=0`) and set `main_task_stack: 5120`. Opened before the Xtensa milestone closed (owner).
- [~] **PORT-P4-02, SD card on the Guition over SDMMC slot 0, 4-bit** (spec): `sd_card: {interface: sdmmc, ...}` in bspgen (P4, LDO 4 at 3.3 V), the legacy SDMMC host in `vfs.c` behind the board's `DUNEOS_SD_SDMMC`, every command under the SD lock and `sd/xfer`, slot rebuilt per card, dead mount replaced on remount. SPI path and Xtensa unchanged. Hot-pull run open (§6).
- [ ] **hal_sd.h**: the SD host (SPI and SDMMC) sits in `vfs.c` as direct ESP-IDF use; a port outside ESP-IDF (Phase 29) needs it behind a HAL interface.
- [~] **PORT-P4-05** (spec): Guition WiFi, board run passed.
- [~] **PORT-P4-09** (spec): Guition audio, headless board run passed 2026-12-19; owner listening checks H1-H3 pending (§6).
- [~] **PORT-P4-10, companion firmware, Guition C6 first** (spec, [ADR 076](../../docs/adr/076-companion-firmware.md)): `companions:`, `firmware/catalogue.yaml`, `/dev/companion<N>`, `companion`, `dbt companion`. Runs open (§6).
- [~] **PORT-P4-11, the Guition's SD card over USB (MTP) and its shell on the one connector in use** ([spec](../../specs/SPEC-port-p4-11-usb-mtp.md), [ADR 052](../../docs/adr/052-usb-file-transfer-is-mtp-not-msc.md) and [ADR 072](../../docs/adr/072-riscv32-arch-layer.md) addenda): `usb.otg_port` in `board.yaml`, TinyUSB CDC + MTP on the full-speed controller through PHY 0, every restart gives PHY 0 back first (`drv_usb_restart`), `usbmode jtag` and the crash guard reach a USB-Serial/JTAG shell, the commissioning overlay `kconfig/sdkconfig.usb-fallback`, `dbt reboot --download` accepting the 303a:1001 return. Built 2026-12-24: the three commissioning variants and the Guition, CardPuter, T-Embed and esp32p4-devkitm kernels without a compiler warning; Guition image 1062048 B (1004096 B before), its sysbin 369 of 768 blocks; CardPuter and T-Embed kernels identical to the base on every loadable section but `.flash.appdesc`, and of their 140 and 147 `.dap` files only `usb_shell.dap` differs (its source changed). Board runs open (§6).
- [~] **PORT-P4-03, Guition MIPI-DSI display** (spec, [ADR 075](../../docs/adr/075-mipi-dsi-framebuffer-and-wide-screens.md)): portrait 480x800 `/dev/fb0`, rotation 0, vsync-flipped DPI buffers; scale by short side; libgfx/ui past 320 px. Gates done, board run open (§6). Open: panel sleep, `shot`, a runtime orientation switch (apps re-read `FB_GET_INFO`).
- [x] **PORT-P4-08, P4 apps are hard-float** (spec, [ADR 072](../../docs/adr/072-riscv32-arch-layer.md) decision 4): `-mabi=ilp32f` from the cpu's ISA string, float ABI checked at build and load, the four branch relocations applied, `math.h` linkable (float-only `*f` code on the P4), FPU save area in the stack size, app `test_float`. Gates done, Xtensa bytes unchanged, board run passed (§6). No ABI bump.
- [ ] **Next slices, from the driver gap**: GT911 touch; battery on GPIO53; USB HS OTG; app crash containment on RISC-V; the C6 reference board.
- [ ] **Smoke test**: a RISC-V `hello_world.dap` on the C6 and the P4. The loader must reject an Xtensa `.dap` with a clear message.

> **What this phase proves**: an Espressif RISC-V chip = only a new `board.yaml`. `arch/riscv32/` covers the C3, C6, H2 and P4 — no duplication.

---

### Phase 28.5 — ESP-IDF decoupling of the entry point, the build root, and dbt

**Why this phase:** Phase 21 moved `build_kernel`/`flash_kernel`/`monitor` into the toolchain plugin, but five residual ESP-IDF fronts remain on the kernel and dbt side. Since the owner decision of 2026-12-17 this phase is part of the Finished Xtensa product milestone and so gates Phase 28 as well as Phase 29 (the first port outside ESP-IDF): it fixes the core/SDK boundary every port must respect, and a port written before it would be redone. Audit done 2026-05-19.

**Front 1 — Entry point split (`main/` → `kernel/duneos_boot/` + `platform/<sdk>/`):**

- [x] **The SDK-agnostic boot** is `kernel/duneos_boot/duneos_boot.c`, `void duneos_boot_run(void)`: the 16 steps of the old `main.c`, no SDK header, the SDK reached through `duneos/platform.h` (four hooks). [detail](../roadmap-archive.md#r-039)
- [x] **`platform/esp_idf/duneos_entry/`**: `app_main()` calls `duneos_boot_run()`; `platform.c` holds the USB-Serial-JTAG console, the reset cause and the boot-stack size; `vfs_esp.c` is the console passthrough moved out of `kernel/` (ADR 065).
- [x] **Entry for future ports**: the same shape under `platform/<sdk>/` (`int main(void) { duneos_boot_run(); }` on the pico-sdk); written with the first target (Phase 29).
- [x] **`main/` removed.** Open: the board run (§6).

**Front 2 — SDK-agnostic build root:**

- [x] **Root `CMakeLists.txt`** reads `board.yaml`'s `sdk:` (default `esp-idf`) and includes `platform/<sdk>/setup.cmake` before `project()` [detail](../roadmap-archive.md#r-040)
- [x] **Root `sdkconfig.defaults`** is labelled at the top as the ESP-IDF Kconfig fragment, consumed only for `sdk: esp-idf`; its two overlays are applied by `platform/esp_idf/setup.cmake`.

**Front 3 — dbt audit findings:**

- [x] **`tools/dbt/setup.py`** (61 ESP-IDF references): it is an IDF install wizard (clone esp-idf, install.sh, export.sh, find_idf_root, build_idf_env, etc.). [detail](../roadmap-archive.md#r-041)
- [x] **`tools/dbt/tui.py`** (51 references): hardcoded labels `"ESP-IDF v6.0.x"`, `"IDF v6"`, `"echo ~/esp/esp-idf > .duneos_idf"`. [detail](../roadmap-archive.md#r-042)
- [x] **`tools/dbt/flashimg.py`** (12 references): `_find_esptool()` + a direct esptool call to flash the sysbin partition. [detail](../roadmap-archive.md#r-043)
- [x] **`tools/dbt/kernel.py`** (4 references): clean usage through `plugin.find_toolchain_root()` but writes `.duneos_idf` hardcoded (`_IDF_FILE.write_text(...)`). [detail](../roadmap-archive.md#r-044)
- [x] **`tools/dbt/cli.py`** (2 references): just help texts mentioning `idf.py` and `idf_target.txt`. Minor; to be reworded in SDK-agnostic terms.

**Front 4 — Extended plugin interface**:

What the toolchain plugin must expose after this phase (on top of what already exists since Phase 21):

```python
# New methods required by fronts 1-3
SDK_SLUG: str                                  # "esp_idf", "pico_sdk" — for the .duneos_<slug> files
def version() -> str: ...                      # "v6.0.1" — for the TUI display
def setup_wizard(console) -> int: ...          # partial in Phase 21; generalise
def build_env() -> dict[str, str]: ...         # env vars for calling the build/flash subprocess
def write_toolchain_path_marker(root): ...     # writes .duneos_<slug>
def flash_partition(image, offset, name, port) -> int: ...  # what flashimg.py delegates
def setup_cmake() -> Path: ...                 # the file the root CMakeLists.txt include()s
```

**Front 5 — Smoke test**:

- [x] **`dbt flash kernel --build-only` stays green** after fronts 1-3 on the boards that built before (CardPuter, T-Embed, DevKitC, kincony-A16) [detail](../roadmap-archive.md#r-045)
- [x] **The Phase 29 RP2040 rebuild can start** without touching the kernel core code or dbt — only adding `tools/dbt/toolchain/pico_sdk.py` + `arch/arm_cortex_m/`.

> **Estimated cost**: one week of focused work. Much mechanical refactoring (sed + grep), little design. The real complexity is in the root CMakeLists.txt dispatch (front 2), which mixes two incompatible build systems.

---

### Phase 34 — Network stack and wireless links — HIGH PRIORITY (owner, 2026-12-20; [ADR 078](../../docs/adr/078-third-party-stacks.md))

The network stack was left behind for too long. The model is Linux's: the kernel exposes link-agnostic
interfaces and mechanisms, userspace daemons and declarative config files hold the policy, apps are plain
socket programs that never know which link a client came through. WIFI-AP-01's app-owned access point is an
interim API; its AP-specific board runs are replaced by NET-SVC-01's.

**RAM cost rule.** A network spec states its predicted internal-RAM cost (static and per mode/unit) in its Context, fills or updates its `ram_budget.yaml` `network:` rows from a board measurement before merge, and keeps `dbt ram-ledger static --check` and `dbt system size` green; an unknown cost fails `dbt system size`.

Specified, in order:

- [~] **NET-CORE-01** — delivered on the host and build gates (**ABI 13**, [ADR 079](../../docs/adr/079-network-interfaces-netdev-layer.md)); board runs open (§6 "Pending board runs"): LEG-37 on both boards and the Guition, the AP kill loop (`tests/board/net-core-01-kill-loop.yaml`) and the RAM record. Generic network interfaces (`wlan0`, `ap0`, `eth0`, `lo`), Linux `SIOC*` ioctls, per-interface addressing and default route, `NET_ADMIN` permission, the dead-stack fix of a caller killed in a TCP/IP request (spec).
- [~] **NET-FIX-01** — gates done (**ABI 14**, spec): `ap0` receive race, DHCP switch and gateway, `ifconfig` on every board, ping hardening; board runs passed 2026-12-20 on the T-Embed and the CardPuter, M5 Core STA points pending (no saved network).
- [ ] **Ping: no reply from routed hosts** — not a DuneOS defect: board-to-board ping on the WiFi subnet passes (10/10), and the bench router drops ICMP from that subnet. Open: the owner confirms the router rule; board ping checks target a host on the board's own subnet.
- [~] **NET-RAM-01** — network RAM ledger and budgets (spec); `dbt test`, the host C suite, the kernel builds of the five boards and `buildall` pass; the board runs are open (§6).
- [~] **NET-RAM-02** — WiFi teardown and the ledger's measurement gaps (spec); `dbt test`, the host C suite, the kernel builds of the five boards and `buildall` pass; the board runs are open (§6).
- [~] **NET-RAM-03: the netmem ledger on a shipped build** — folded into the NET-RAM-03 spec (spec) as the lever `netmem_ledger_shipped` of `boards/m5stack-core/ram_budget.yaml`: decided, not compiled out (340 B of DRAM and a 336 B `/tmp/state/netmem` file stay, because the AC16/AC17 board scripts read the record on the shipped kernel); the reclaim itself is the klog ring moved to RTC SLOW on the plain ESP32 and the lower pre-flight. The board runs are open (§6).
- [ ] **TCP stall under load** — the probe's TCP receive into the CardPuter stalls at 4 kBps with 136192 B moved (NET-RAM-01 AC18); it looks like TCP, not RAM; investigate with `/tmp/state/lwipstats` from a probe build (NET-RAM-02 AC19).
- [~] **NET-SEND-01** — small-block TCP senders at link speed: `TCP_SNDLOWAT=0` on ESP-IDF's lwIP, a sender mode in `test_netmem source` (spec); gates done, board runs open. The T-Embed to CardPuter figures of its AC8 are evidence for the stall row above.
- [ ] **Hosted radio teardown** — `hal_wifi_deinit` answers `EOPNOTSUPP` on a companion radio, which stays up; releasing it needs the hosted transport to stop.
- [~] **NET-SVC-01** — the access point, interface addressing and DHCP as Linux services over the netdev layer: `hostapd` (`/etc/hostapd/hostapd.conf`), `ifup`/`ifdown`/`networking` (`/etc/network/interfaces`), `dnsmasq`, `hostapd_cli`, `wget`, the AP security request (ABI 21), `httpd_listen_on`, the Settings AP row; STA, AP, STA+AP are configuration. Host and build gates delivered, board runs open (§6) (spec).
- [ ] **Per-path / group permission model for `/data` secrets** — `/data/hostapd/hostapd.conf` and `/data/wifi/known.yaml` are readable by every app with `FS_READ` (ADR 046/047, `fs_perm.c` decides per bit, not per path); a per-path or group rule would close it. Follow-up of NET-SVC-01.
- [~] **NET-CORE-02a** — one TCP/IP start for every link, `CONFIG_DUNEOS_NET` (the network layer and sockets on any link), the `eth0` link unit on the host, `SIOCETHTOOL`, `ifconfig` on the Linux faces, `/dev/eth0` deprecated (**ABI 17**, [ADR 079](../../docs/adr/079-network-interfaces-netdev-layer.md) addendum of 2026-12-22, spec); board runs open (§6 "Pending board runs").
- [ ] **NET-CORE-02b** — `hal_eth` on the registry through 02a's seam, `eth_netif.c` linked into the kincony image, the `ifconfig` fallback removed; needs the kincony-A16 on the bench ([spec](../../specs/SPEC-net-core-02-ethernet-on-netdev.md)).
- [ ] **ETH-DEV-REMOVAL** — `/dev/eth0`, `ETH_GET_*` and `duneos_eth_get_info` go in the first release after NET-CORE-02b, with an ABI bump.

To specify, roughly in this order:

- [ ] **TLS** — mbedTLS behind an SDK/kernel seam, a certificate store, HTTPS and MQTT over TLS clients, time sync (SNTP) as its prerequisite.
- [ ] **Name services** — DNS resolver API, mDNS (`<board>.local`) and service discovery.
- [ ] **Application protocols in the SDK** — HTTP client, MQTT client, WebSocket, an optional web portal service that gathers app backends under one address.
- [ ] **IPv6**, then **NAT / forwarding and a packet filter** between interfaces (uplink + AP for clients).
- [ ] **Network update** — fetch and install a signed image or app over the network (ties to Phase 32 signatures).
- [ ] **Bluetooth** — BLE (GATT server/client, advertising, HID) and Classic on the ESP32, then nRF52 boards (owner has some); a link-agnostic `/dev` or socket shape decided by its own ADR.
- [ ] **LoRa** — SX127x/SX126x drivers (`/dev` radio node, the CC1101 precedent), then LoRaWAN; owner has boards.
- [ ] **Other links** — cellular modem over PPP, USB networking (CDC-NCM/ECM), each a link driver on NET-CORE-01's layer.

#### WiFi on the blob alone (WIFI-BLOB-01..05)

Spec: `specs/SPEC-wifi-blob-01-blob-only-wifi.md`. The WiFi driver reaches the radio through the Espressif blob and DuneOS's own OS adapter, with no `esp_event`, `nvs_flash`, `esp_wifi` wrapper or (on the WiFi path) `esp_netif`. Stages 03 to 05 wait for NET-CORE-01.

- [ ] **WIFI-BLOB-01**: `third_party/DEPENDENCIES.yaml` and its gates, `dbt deps --check` / `dbt deps report`, a tracing build option, `project/wifi-blob-inventory.md` and the RAM baseline. Code delivered; the baseline board runs are open, and `dbt release` does not ship the manifest's `notice` texts yet (only `NOTICE`).
- [ ] **WIFI-BLOB-02**: the OSAL grows what the adapter needs (event groups, recursive mutexes, queue send-to-front, in-ISR query, per-task semaphore, tick conversion, max priority, a microsecond one-shot timer) and a ratchet on the Espressif-only FreeRTOS identifiers. Code delivered; the LEG-37 boot run on the four bench boards is open.
- [ ] **WIFI-BLOB-03**: DuneOS's adapter on ESP32-S3; events reach `hal_wifi` without `esp_event`. CardPuter run passed; the T-Embed's and the M5Stack Core's are open (`tests/board/wifi-blob.yaml`).
- [ ] **WIFI-BLOB-04**: the blob's NVS is served from RAM; the PHY calibration record lives in the `phy_init` partition; `nvs_flash` leaves the S3 images.
- [ ] **WIFI-BLOB-05**: the plain-ESP32 adapter; the M5Stack Core image carries no `esp_event`, `nvs_flash`, `esp_wifi` wrapper or `esp_netif` object.

---

### Phase 29 — First non-ESP-IDF port: Flipper Zero (STM32WB55)

**Owner horizon, 2026-12-20.** The first port off ESP-IDF is the Flipper Zero (STM32WB55, single-core Cortex-M4); the RP2040 / Pico W plan below moves after it. The agreed order:

1. The Finished Xtensa product milestone and Phase 34 stay on ESP-IDF's FreeRTOS.
2. The `CONFIG_FREERTOS_SMP` trial ([ADR 078](../../docs/adr/078-third-party-stacks.md)).
3. OSAL-05 (Phase 26): the contract, the hermetic header, the purge and the pthread layer on the OSAL.
4. The Flipper port on upstream FreeRTOS-Kernel first.
5. A minimal scheduler as a second OSAL backend on the Flipper, adopted only if it measures better.
6. Back-port to Xtensa and RISC-V only after those targets leave ESP-IDF.

Candidate schedulers and their licences (DuneOS is LGPL-3.0-or-later; none is verified against upstream yet): FreeRTOS-Kernel MIT, LK MIT, Eclipse ThreadX MIT, Zephyr Apache-2.0, a home-made one under DuneOS's own licence, and RIOT's core, LGPL-2.1 apparently `-only`, which needs legal review before adoption (a separately identifiable, relinkable library, or a GPL-3.0 conversion that would cost the kernel image its LGPL reasoning).

#### Former plan: ARM Cortex-M (RP2040, Pico W)

**Goal: validate that the kernel builds without ESP-IDF.** This is the real portability test of the build system. Requires Phase 26 (OSAL + PicoLibc in `third_party/`) and Phase 27 (native VFS if the target app uses sockets; otherwise the ESP-IDF socket layer is absent and that is fine for a first hello_world).

**ARM Cortex-M architecture decision** — to be taken before coding:

The M0+ (RP2040), M4F (SAMD51, nRF52) and M7 (STM32H750) share the **same Thumb-2 ELF relocations**. The difference is the SoC HAL. Chosen structure:

```
arch/arm_cortex_m/
    arch.cmake                   # guard: DUNEOS_ARCH matches "arm_cortex_m*"
    reloc/loader_reloc_arm.c     # single file for all ARM Thumb-2
    hal/
        rp2040/                  # HAL through the pico-sdk
        stm32h7/                 # HAL through STM32CubeHAL (Phase 30+)
        nrf52/                   # HAL through the nRF5 SDK (Phase 30+)
        samd51/                  # HAL through CMSIS/ASF4 (Phase 30+)
```

`arch.cmake` includes `hal/${DUNEOS_BOARD_SOC}/hal_sources.cmake` to select the right HAL subdirectory.

- [ ] **`duneos_kernel/CMakeLists.txt` — standalone mode**: guard `if(DEFINED IDF_TARGET)` → `idf_component_register()` (existing). Otherwise: `add_library(duneos_kernel STATIC ...)` + `target_sources()` + `target_include_directories()`. The already-computed `DUNEOS_KERNEL_SRCS` stay valid in both modes.
- [ ] **`tools/dbt/toolchain/pico_sdk.py`**: plugin — `SDK = "pico-sdk"`, `ARCH = "arm_cortex_m"`, `SOC = "rp2040"`. `build_kernel()` through standalone CMake, `flash_kernel()` through `picotool`, `DUNEOS_ARCH = arm_cortex_m`, `DUNEOS_BOARD_SOC = rp2040`.
- [ ] **`arch/arm_cortex_m/arch.cmake`**: guard `DUNEOS_ARCH STREQUAL "arm_cortex_m"`. Includes `loader_reloc_arm.c`. Includes `hal/${DUNEOS_BOARD_SOC}/hal_sources.cmake`.
- [ ] **`arch/arm_cortex_m/reloc/loader_reloc_arm.c`**: ARM Thumb-2 ELF relocations (`R_ARM_THM_CALL`, `R_ARM_ABS32`, `R_ARM_THM_MOVW_ABS_NC`, `R_ARM_THM_MOVT_ABS`). Shared by M0+/M4/M7.
- [ ] **`arch/arm_cortex_m/hal/rp2040/hal_*.c`**: 6 RP2040 HAL files through the pico-sdk.
- [ ] **Reroute the display driver off ESP-IDF peripherals (portability debt, found 2026-12-12)**: `kernel/duneos_kernel/src/drivers/display/st7789_hw.c` includes `driver/spi_master.h` + `driver/gpio.h` **directly** instead of going through `hal_spi.h`/`hal_gpio.h`, so it will not compile in standalone (non-ESP) mode even once the RP2040 HAL exists. It is the **only** kernel driver still binding an ESP-IDF *peripheral* API directly — every other driver reaches only `freertos/` (which the OSAL lifts out of the core in Phase 26) or the clean `hal_*.h` seam. Before the first non-ESP build: route its SPI transactions and CS/DC/reset GPIO through the HAL, or give it a per-SOC backend under `arch/*/hal/`. Tracks to [ADR 009](../../docs/adr/009-driver-boundary.md)'s kernel/arch driver boundary.
- [ ] **`boards/rp2040-pico/board.yaml`**: `arch: arm_cortex_m`, `sdk: pico-sdk`, `soc: rp2040`.
- [ ] **`boards/rp2040-pico-w/board.yaml`**: identical + a WiFi section (CYW43439 through pico_cyw43_arch in userspace). WiFi = the app opens `/dev/spi-1` and drives the CYW43 in userspace, not in the kernel.
- [ ] **Bundled PicoLibc**: check that the PicoLibc from `third_party/` compiles for ARM Cortex-M0+ and provides coherent syscall stubs.
- [ ] **`dbt sim`**: compile the kernel for Linux x86_64 through `pthread_osal.c` + x86 PicoLibc. Smoke test: an x86 `hello_world.dap` in the simulator.

> **What this phase proves**: DuneOS is a portable OS. The following phases (STM32H750, nRF52-DK, Feather M4) only add `hal/<soc>/` + `board.yaml` — the pattern is established.

**Future ARM targets (post Phase 29, same pattern)**:
- *STM32H750*: `stm32_hal.py` plugin, `arch/arm_cortex_m/hal/stm32h7/`, STM32CubeH7 HAL, `arm-none-eabi-gcc -mcpu=cortex-m7`.
- *nRF52-DK (nRF52840)*: `nrf5_sdk.py` plugin, `arch/arm_cortex_m/hal/nrf52/`. ⚠️ The nRF52832 has 64 KB of SRAM — too tight for the dynamic ELF loader; the nRF52840 (256 KB) is the target.
- *Feather M4 (SAMD51)*: no dominant SDK with a clean CMake — ASF4 or bare CMSIS. The hardest one: it needs a `samd51_cmsis.py` plugin with manual startup/linker scripts.

---

### Phase 30 — Audio and multimedia

- [ ] **`/sd/board.info`** extended with the audio capabilities (I2S presence, codec).
- [ ] **PCM playback device**: OSS `/dev/dsp` by AUDIO-01 ([ADR 049](../../docs/adr/049-audio-pcm-device-interface.md)), not an ALSA-lite `/dev/pcm`; code complete, board runs open (AC17-AC20 of the spec); capture is AUDIO-04 (capture).
- [ ] **Mixing daemon**: a system service to play several sounds simultaneously.
- [ ] **SDK**: `libwav.a`, `libsynth.a`.

---

### Phase 31 — Power and optimisation

Screen-off on inactivity, automatic light sleep, deep sleep from a menu or button, and wake locks
moved to the Finished Xtensa product milestone (PWR-01..03, 2026-12-13). What stays here:

- [ ] **Input ISR**: rewrite the keyboard and encoder scanning to use hardware interrupts instead of polling.

---

### Phase 32 — Security and ecosystem

- [ ] **`/dev/crypto`**: expose the AES/SHA/TRNG accelerators through syscalls.
- [ ] **Ed25519 signatures**: asymmetric verification of `.dap` files by the loader before execution.
- [ ] **App store CLI**: `dbt system install author/repo` — download community apps and fold them into a `system.yaml`.

---

### Phase 35 — Off FreeRTOS and off ESP-IDF: DuneOS's own micro-scheduler on the vendors' LL layers (owner horizon, 2026-12-20)

**Goal.** DuneOS runs on its own small scheduler, in the spirit of Travis Geiselbrecht's LK (littlekernel). It drives the hardware through the vendors' low-level register layers (ESP-IDF's `hal/*_ll.h` and `soc/`, STM32 LL, and so on) instead of the vendors' RTOS-bound drivers. FreeRTOS and the ESP-IDF driver layer then become optional backends, not foundations.

**Why it is possible.** On Espressif chips, `soc/` and the `hal/*_ll.h` inline register layers have no OS dependency. Only the driver layer (`driver/*`, `esp_driver_*`) needs FreeRTOS. The WiFi/BT blob reaches the OS through one adapter table (`wifi_osi_funcs_t`), which WIFI-BLOB-02/03 already move onto the OSAL.

**Steps, in order. Each step builds on the one before.**
1. **The OSAL is a real contract.** OSAL-05 A-E (Phase 26): the conformance suite, a hermetic `osal.h`, the supervisor and drivers on the contract only, and pthreads on the OSAL. Stage A is done.
2. **The blob depends only on the OSAL.** WIFI-BLOB-01..05 (Phase 34): DuneOS's own `wifi_osi_funcs_t` adapter, no `esp_event`, no NVS.
3. **HAL implementations on `*_ll.h`.** The `arch/<chip>/hal/hal_*.c` files are rewritten on the LL layers instead of `driver/*`: GPIO, UART, I2C, SPI, LEDC/PWM, RMT, ADC, timers, then USB and SD. Each one is measured for RAM and board-run like any driver change. A new HAL (`hal_pwm` for the spider robot's servos) starts on LL directly.
   HAL-LL-01 ([spec](../../specs/SPEC-hal-ll-01.md), [ADR 085](../../docs/adr/085-hardware-layer-on-ll-headers.md)) carries this step, one peripheral per stage. **Delivered in code:** LL-0 (the ledger [`project/hal-ll-ledger.md`](../hal-ll-ledger.md) with the cost of each ESP-IDF driver per board, `dbt deps report`, the surface list and the confinement gates) and LL-1 (the PWM on `ledc_ll`, one thin layer `arch/xtensa_esp32s3/hal/ll_idf.h` that pins ESP-IDF 6.1.1); its board run is pending ([board-runs-pending.md](board-runs-pending.md)). LL-7 (the GPIO, required by the owner on 2026-12-25 because ESP-IDF's GPIO driver takes FreeRTOS spinlocks) is delivered in code: `hal_gpio.c` on `gpio_ll` and `rtc_io_ll`, DuneOS the one owner of the GPIO interrupt, no DuneOS file including `driver/gpio.h`; its board run is pending too, the T-Embed last. The stages that need no FreeRTOS call and touch no file OSAL-05 stage D rewrites (LL-2 ADC, delivered in code, board run pending; LL-3 PCNT encoder) may start before OSAL-05 is finished, which is a change from the order above; LL-4 RMT, LL-5 I2C and LL-6 UART wait for stage D, LL-7 GPIO and LL-8 I2S come after. LL-3, LL-4 and LL-8 are delivered in code with the general DMA channels they need (`hal_encoder.c`, `ll_rmt.c`, `ll_gdma.c`, `hal_i2s.c`): one owner of the DMA channels, and no call to an ESP-IDF driver or to FreeRTOS in the four; what the boards showed is in the ledger, what is open in [board-runs-pending.md](board-runs-pending.md).
4. **A minimal scheduler as a second OSAL backend.** SCHED-01 delivers the core on the PC (`lib/sched`, [ADR 086](../../docs/adr/086-own-scheduler-core.md), no image links it; the explorer, mutations and figures are its proof). What follows: An LK-style design: fixed-priority preemptive threads, wait queues, timers, a tickless idle, no heap inside the kernel. First on the Flipper Zero (Phase 29), next to upstream FreeRTOS-Kernel, run through the same conformance suite. It is adopted only if it measures better on RAM, latency and code size. LK is MIT, compatible with DuneOS's LGPL-3.0-or-later; the candidate list is in Phase 29.
5. **Back-port to Espressif.** Once 1-4 are true, Xtensa and RISC-V boot DuneOS's scheduler with the ESP-IDF entry point reduced to the bootloader and the LL/`soc` headers. FreeRTOS stays available as a backend.

**Decided by the owner since (2026-12-24 and 2026-12-25).**
- DuneOS writes its own scheduler core (SCHED-01, ADR 086), for N cores that need not be identical, with a truly hard class for the radio and the critical tasks and an ordinary one, chosen per task. The goal of the SMP work is as many usable ticks as possible on both cores, and no FreeRTOS version to maintain. No product runs on one core of a two-core chip.
- Its first chip is the RP2350 (Waveshare RP2350-Touch-LCD-2.8), as a bare image before any DuneOS port; then the ESP32-S3. The Flipper Zero comes after. Step 4 above said the Flipper first.
- GPIO on the LL layer is mandatory (LL-7): ESP-IDF's GPIO driver needs FreeRTOS.
- The radio blobs stay closed. They, lwIP, TinyUSB and the ESP-IDF drivers not replaced yet run on DuneOS's scheduler through an adapter that answers FreeRTOS's calls ("shim"). So FreeRTOS can leave before the last ESP-IDF driver does. This adapter, for the WiFi above all, is the riskiest piece of the phase.

- Use the silicon of each chip. The contracts (scheduler port, HAL, loader) leave a place for an optional hardware capability, declared per chip, with a software fallback: the stack limit and the memory-protection regions of the Cortex-M33 and M4 (MPU) and of the RISC-V chips (PMP), page tables if a chip with an MMU comes, FPU state, SHA and AES engines, DMA, 2D, PIO. The place is made now; each capability is built when a feature needs it. Unused, it costs nothing.
- Vendor-neutral tools: only the Xtensa compiler comes from Espressif. The Arm and RISC-V compilers are neutral ones (xPack GCC), pinned and fetched by `dbt`. Building the ESP32-P4's and C6's apps with the neutral RISC-V compiler is a later ticket.

**What is left before FreeRTOS can leave an ESP32** (state of 2026-12-25): the proof and the third review of the scheduler core; its port to a real chip (context switch, interrupts, timers, two cores); OSAL-05 stage E, the threads of the apps; the adapter; and its measures against FreeRTOS on RAM, latency and code size. In the kernel's own code FreeRTOS is named only by the OSAL backend and one measuring tool.

**What DuneOS would install without ESP-IDF** (direction agreed 2026-12-25, nothing started; the form of the install is a structural choice, to be put to the owner again before it is fixed).
- `dbt` fetches, at a pinned and verified revision, only what the chosen chip needs: the compiler, the register and LL headers, the radio blobs. A board that is not Espressif's downloads nothing of Espressif. Writing an app needs only the compiler and the DuneOS SDK.
- Headers and start-up code: Espressif's `esp-hal-3rdparty` (Apache-2.0), made for other systems such as NuttX and Zephyr. Its synchronised branch follows ESP-IDF's development branch, not a release: pin a revision, test it, change it on purpose only.
- Blobs: `esp32-wifi-lib` and `esp-phy-lib` (Apache-2.0). The first one's history weighs about 2.7 GB for some 35 MB of libraries, all chips together: fetched by `dbt`, not a submodule.
- TinyUSB straight from its project (MIT), without the `esp_tinyusb` wrapper; small libraries stay submodules, unpatched, as cJSON, LittleFS and PicoLibc are. lwIP, mbedTLS and `wpa_supplicant` need a licence and version check of their own.
- The compiler stays the largest download (about 2 GB unpacked per architecture).

**The RP2350, wishes of the owner (2026-12-25, not started).**
- Board profiles that run its two Arm cores, its two RISC-V cores, or one of each, chosen through `ARCHSEL`. The scheduler and the arch layer must build for both from one board directory. One of each means two images that exchange messages, since a task's code cannot move from one to the other. How `board.yaml` or the profiles say it is a structural choice for the owner.
- Its PIO blocks are to be used: a logic analyser with capture files that sigrok reads, a function generator, bit-banged protocols. They are a peripheral behind a driver, not a companion core.

**Not decided yet:** how `board.yaml` places the drivers and the services on the cores, how the RP2350 profiles are written, the form of the install, and which default clock the two-core Espressif boards take (240 MHz needs the power draw first).

**Drivers to write our own way, each when an app needs it (owner, 2026-12-26).**

| Hardware | What for | Chips |
| --- | --- | --- |
| Internal temperature | `/sys/class/thermal` | S3, P4 |
| CAN (TWAI) | cars, robots, machines, as Linux's `can0`; needs a transceiver | ESP32, S3, P4 |
| MCPWM | servos and motors | ESP32, S3, P4 |
| Touch pads | buttons without a button | ESP32, S3, P4 |
| Hardware JPEG, camera | photos and video | P4 |
| Parlio | fast bus, better logic analyser | P4 |
| DAC | a real analogue output | ESP32 |
| Sigma-delta | a variable voltage on any pin, with a filter | ESP32, S3, P4 |
| ULP coprocessor | watches a sensor or a pin while the board sleeps, and wakes it: goes with PWR-03 | ESP32, S3, P4 |
| USB host | keyboards, sticks | S3, P4 |
| PWM, several outputs | servos, motors, buzzers, LEDs | ESP32, S3, P4, RP2350 |
| UART, `select()` and reads that return at once | GPS, radars, modems without a thread each | all |
| UART, RS-485 and RTS/CTS pins | Modbus devices, modems | all |
| UART, lost bytes counted, buffer size chosen | a link that loses data says so | all |
| UART, break | DMX512 lights, LIN | all |
| GPIO, open drain and debounce | 1-Wire and DHT sensors, buttons | all |
| ADC, input range and mean | small and noisy signals | ESP32, S3, P4 |
| I2C, whole message lists, `I2C_TIMEOUT` | chips that need one transaction, slow sensors | ESP32, S3, P4 |

The last eight are the "soon" gaps of [the ledger](../hal-ll-ledger.md#what-ours-lacks-and-does-better), which has the rest and the questions they raise.

### Phase 33 — Future research

- [ ] **Shared libraries (`.dsl`)**: feasibility study of shared libraries (PIC/GOT) if the need for pooled RAM becomes critical against the simplicity of static linking.
- [ ] **Multi-core support (SMP)**: exploiting the second core on the ESP32-S3 and P4.
- [ ] **Streaming shell pipelines** (threaded model, [ADR 034](../../docs/adr/034-shell-pipelines-redirection.md)): no scratch file, so a pipe is no longer capped by free RAM on no-PSRAM boards. Until then (TMPFS-02) an oversized pipe fails safely and is reported.
