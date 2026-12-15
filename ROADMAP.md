# DuneOS Roadmap

Single roadmap. Merged 2026-09-06 from `ROADMAP_v2.md` (the phase plan) and `ROADMAP-legacy.md`
(the 2026-09 legacy audit). Both files are deleted; this one replaces them.

**Two vocabularies, deliberately kept apart.** A **phase** is a design decision about what DuneOS
becomes next. A **LEG finding** is an audit observation about what the repository already is and
should not be. They are not interchangeable and are never merged into one another: phases are the
backbone (§4 delivered, §6 next), the audit debt has its own section with its own milestones (§5),
sitting between them.

## 1. The Manifesto

NuttX and Zephyr offer incredible POSIX conformance, but at the price of a brutal learning curve (Kconfig hell, complex Device Trees). DuneOS aims for the Sweet Spot: the power of a POSIX RTOS with the smooth developer experience (DX) of a console like the Playdate or the Flipper Zero.

The user must never have to touch CMake or the kernel internals. A single YAML file and some C code must be enough to compile, link and dynamically deploy an application on any supported hardware.

---

## 2. POC legacy (Phases 1 to 24 validated, residual debt addressed by 26-27)

DuneOS is no longer just an idea — the foundations are proven on ESP32-S3 (M5Stack CardPuter, LilyGo T-Embed CC1101, ESP32-S3-DevKitC):

- **Execution and ABI**: working Xtensa ELF loader (ET_REL) (load/run/unload cycle, complete Xtensa relocations). ABI v3: typed `duneos_api_t` dispatch table injected into `__duneos_api_ptr` by the loader — O(1) resolution.
- **VFS and devices**: `/` (LittleFS on the `sysbin` partition — the flash filesystem **is** the
  root, `vfs.c:33` `FLASH_MOUNT_POINT ""`; there is no `/flash` prefix), `/sd` (optional FatFS),
  `/tmp` (tmpfs), `/dev/uart0`, `/dev/klog`, `/dev/gpiochip0`, `/dev/i2c-0`, `/dev/spi-1`, `/dev/disp0`, `/dev/fb0` (PSRAM boards), `/dev/input/event0`, `/dev/raw80211`, `/dev/ttyUSB0`, `/dev/battery0`.
- **Display**: `/dev/disp0` streaming driver (all boards) + `/dev/fb0` PSRAM back-buffer (T-Embed). `libgfx` (`sdk/display/gfx.c`) selects the backend dynamically at runtime (`/dev/fb0` if available, `/dev/disp0` fallback).
- **USB**: composite TinyUSB MSC + CDC on OTG boards; `/dev/ttyUSB0` exposed through `drv_usb_cdc.c`; klog redirected to CDC at runtime.
- **Userspace**: `libdune.a` (6 sources: ptr, fs, mem, thread, time, sys) — PicoLibc + ABI v3 dispatch. Lets apps write standard POSIX C.
- **Ecosystem**: modular shell (`apps/system/usb_shell/` + `apps/system/shell_core/`, builtins + 30 commands in `apps/system/bin/`), tooling (`dbt` package + Textual TUI + toolchain plugins), init system (`boards/<board>/init.yaml` flashed into sysbin + optional `/sd/init.yaml`), restart policies.
- **Networking**: WiFi daemon, `duneos_netif_wait_ip()`, raw 802.11 frame injection (`/dev/raw80211`), complete BSD socket exports, `apps/system/bin/ifconfig` + `ping`.
- **Hardening (Phase 20 partial)**: per-app heap pool (ESP-IDF `multi_heap`, TLSF underneath), per-slot Task WDT, per-app Xtensa exception handler (clean kill without a kernel reboot), syscall pointer validation (`check_user_ptr` + `check_app_writable_ptr`), FreeRTOS stack canary
  (`sdkconfig.defaults:30` `CONFIG_FREERTOS_CHECK_STACKOVERFLOW_CANARY=y` +
  `osal_freertos.c` `vApplicationStackOverflowHook`, which calls the supervisor's handler). Both remaining items are delivered on the host/build gates, board runs open: the app pool's ownership
  (TLSF-01) and the pool for captured runs (TLSF-02).
- **DHI (Phase 24)**: 6 pure HAL headers (`hal_uart.h`, `hal_gpio.h`, `hal_i2c.h`, `hal_spi.h`, `hal_adc.h`, `hal_time.h`), Xtensa implementations in `arch/xtensa_esp32s3/hal/`, HW drivers delegating to the HAL, `arch.cmake` self-selection. Strict HAL scope; purging `esp_err_t` from the 4 core headers (`init.h`/`task.h`/`vfs.h`/`supervisor.h`) is spread over Phases 26-27 (as each underlying .c changes its API).

**V2 goal**: turn this POC, tightly coupled to ESP-IDF/FreeRTOS, into a genuine independent OS, secure without an MMU, with world-class tooling.

---

## 3. Target architecture

```text
DuneOS/
├── apps/
│   ├── system/           (Apps shipping with DuneOS: usb_shell, shell_core, wifi_daemon, bin/*)
│   └── user/             (Third-party apps / developer templates)
├── tools/                (modular dbt/, bspgen.py)
└── kernel/               (Pure kernel source)
    ├── arch/             (CPU-specific: context switch, MPU/PMP, exceptions)
    ├── boards/           (YAML configuration and generated headers)
    ├── osal/             (OS abstraction: threads, mutexes, FreeRTOS stubs)
    ├── vfs/              (native duneos_vfs, devfs)
    ├── drivers/          (DHI implementation: UART, I2C, SPI, TinyUSB)
    ├── loader/           (ELF loader, core dump generator)
    └── libdune/          (PicoLibc + static syscall stubs)
```

---

## 4. Phases — delivered and in progress

Phases 17 to 25.6. Everything below this heading is either shipped or actively being built.
The audit debt that sits across it has its own section (§5); the phases still to come are §6.

### Phase 17 — Tooling DX (DX First) ✅

Stop writing throwaway tools. Prepare the ground for multiple architectures without touching CMake.

- [x] **Splitting up `dbt.py`**: turned into submodules (`tools/dbt/cli.py`, `builder.py`, `deploy.py`, `toolchain.py`).
- [x] **Application `duneos.yaml`**: replaces `manifest.json`. Fields: `stack`, `heap`, `permissions`, `sources`. `manifest.json` backward compatibility kept for one phase.
- [x] **`init.yaml`**: `/sd/init.json` migrated to `/sd/init.yaml`. YAML parser instead of cJSON in `init.c`.
- [x] **Universal `bspgen.py`**: ESP-IDF dependencies removed; generates pure C `board_config.h` with no `esp_err_t`.
- [x] **dbt TUI**: full-screen btop/ranger-style interface (Textual) — ACTIONS + OUTPUT panels. Flash Kernel, Flash Sysbin, Build All, Build App, Flash SD, BSP Gen, Init Config (`boards/<board>/init.yaml`), board picker, port picker, SD path persistence (`.duneos_sd`).

> **Native simulator** (`dbt.py run --sim`) — deferred past Phase 19, needs a phase of its own.

---

### Phase 18 — libgfx (display portability) ✅

An app that draws must compile and run identically on the CardPuter (ST7789, no PSRAM) and the T-Embed (ST7789, PSRAM, `/dev/fb0`) with no `#ifdef` in the source.

- [x] **`/board.info`** (+ `/sd/board.info`): YAML file written by the kernel at boot from `board_config.h` (fields: `board`, `display`, `width`, `height`, `fb`; REQ-01 adds `psram` and the boot-measured `heap`, and writes it on display-less boards too).
- [x] **`<duneos/gfx.h>`**: public API — `gfx_open/close/fill/pixel/text/flush/get_info`. RGB565 pixel format, host byte order.
- [x] **`sdk/display/gfx.c`**: a single implementation, **runtime** backend selection in `gfx_open()` — Tier B (`/dev/fb0`, kernel PSRAM framebuffer) if available, otherwise Tier A (`/dev/disp0`, SPI streaming). Drawing goes to a userspace back-buffer; `gfx_flush()` pushes it in one shot.
- [x] **Demo app** `gfx_demo.dap` — draws shapes + text, runs on every board with a display without recompiling the source.

> **Note vs the original design**: the roadmap initially mentioned two separate backend files (`gfx_st7789.c` + `gfx_fb.c`) selected at build time through `.duneos_board`. The implementation chosen is simpler: a single library that sniffs `/dev/fb0` at runtime. Same result (source-level portability), less dbt code.

---

### Phase 19 — Flash storage (boot without SD) ✅

DuneOS must boot and be usable even with no SD card inserted.

- [x] **LittleFS `sysbin` partition** in `partitions.csv` (~1 MB); mounted as the **root** in `vfs.c` (`FLASH_MOUNT_POINT ""`, `vfs.c:33`) — not under a `/flash` prefix.
- [x] **Embedding the vital apps** (`shell.dap`, `apps/system/bin/` commands) as firmware blobs through `COMPONENT_EMBED_FILES`.
- [x] **First-boot provisioning**: the kernel copies the missing blobs to `/bin/` on first start.
- [x] **Loader cascade**: search `/bin` → `/sd/bin` → `/sd/apps` (`loader.c:1760-1765`, `s_scan_dirs`).
- [x] **BSP YAML**: `has_sd: false` field; `vfs.c` skips the SD mount and reads `/init.yaml` from the flash root.
- [x] **`dbt.py flashimg`**: produces a LittleFS image directly flashable through `esptool` (port from `.duneos_port` / `--port` / `DUNEOS_PORT`).
- [x] **`bspgen.py`**: generates a per-board `partitions.csv` from `flash_size_mb`; `sdkconfig.board` replaces the handwritten `sdkconfig.defaults`.
- [x] **Init dedup by app name**: `init.c` deduplicates services by name (basename without `.dap`) — avoids double-launching when the same service appears in both `/init.yaml` and `/sd/init.yaml`. The flash entry wins (loaded first).
- [x] **`boards/<board>/init.yaml`**: a per-board file versioned in the repo, controlled by the user. `dbt flashimg` copies it as-is (no more hardcoded `_BOOT_SERVICES` list). Editable through the TUI (`i` → Init Config): app selection + restart policy (`always`/`on-failure`/`no`).

---

### Phase 20 — Memory hardening + technical debt 🟡 OPEN (TLSF-01 board runs)

Guarantee that an application cannot crash the system. Purge the accumulated technical debt.

- [x] **Per-app exception handler**: intercept the crash → log to `/dev/klog` → clean unload without a kernel reboot. (`supervisor.c` → `app_exception_handler`).
- [x] **Task WDT**: the supervisor feeds the WDT for the app; kicks the app on timeout.
- [x] **Per-app heap**: a spawned app that declares `heap_size` gets a pool carved from the boot-reserved app arena and run by ESP-IDF's `multi_heap`, which is TLSF (`multi_heap.c` calls `tlsf_create_with_pool`). Data pool, stack and heap pool are three separate arena allocations, not one block; the pool is freed whole at unload.
- [x] **Syscall validation**: `duneos_supervisor_check_user_ptr` (permissive, source buffers) + `duneos_supervisor_check_app_writable_ptr` (strict, target buffers). Used by `api.c` (read/write) and `symbols.c`. Rejects the peripheral space and IRAM.
- [x] **Stack canary** per application task — `sdkconfig.defaults:30`
  `CONFIG_FREERTOS_CHECK_STACKOVERFLOW_CANARY=y` (bottom of every task stack filled with
  `0xa5a5a5a5`, checked at each context switch) and `osal_freertos.c`
  `vApplicationStackOverflowHook()`, which gives the supervisor its chance to kill the app instead
  of rebooting the kernel. LEG-37 later added the hardware watchpoint
  (`CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK`) alongside it, because the canary is only *checked* at
  a context switch and an overflow that reaches the adjacent heap between two switches is already
  gone.
- [~] **TLSF-01 — pool ownership** ([spec](specs/SPEC-tlsf-01-pool-ownership.md) — **Status: DELIVERED**, i.e. the code is merged; `[~]` until the two **hardware runs AC11/AC12** on T-Embed + CardPuter, after which it is `[x]`): every task of a pooled app, its pthreads and theirs included, allocates from the app's pool; `realloc(NULL, n)` too; a free classifies its pointer (`app_heap.c`, host-tested) and never hands pool or arena memory to `heap_caps_free`; a thread that outlives its app gets `NULL`/`ENOMEM` and no-op frees, by generation. The allocator stays in the kernel ([ADR 008](docs/adr/008-memory-fragmentation.md) Pillar 3): there is no userspace allocator to write.
- [x] **TLSF-02 — a pool for captured runs**: **DONE — board run 2026-12-14 (main `fc8c2e7`)**: the pool reclaims a leaking captured bin on the CardPuter (8 KiB) and the T-Embed, `run test_crash` returns to the prompt ([spec](specs/SPEC-tlsf-02-captured-pool.md)). A captured run is lent a fixed pool (`CONFIG_DUNEOS_CAPTURED_POOL_KB`, 8 KiB, carved from the app arena at boot) that is reset when the run ends, by return or by the `duneos_exit` longjmp. An allocator inside `libdune.a` is opened only if the in-kernel decision is revisited.
- [x] **TLSF-03 — the captured pool on PSRAM boards**: **DONE — board run 2026-12-14 (main `fc8c2e7`)**: T-Embed 32 KiB pool in PSRAM, CardPuter 8 KiB unchanged, leaks reclaimed on both ([spec](specs/SPEC-tlsf-03-captured-pool-psram.md)). PSRAM boards carve the TLSF-02 pool too: 32 KiB from PSRAM (`CONFIG_DUNEOS_CAPTURED_POOL_KB`, `default 32 if SPIRAM`), where a leaking captured run used to lose about 36 KB of PSRAM each time. `duneos_cappool_source()` picks arena / external / none; a captured pointer kept past the run classifies ORPHAN even with no arena. The CardPuter path is unchanged (8 KiB, arena). A captured app that needs more than 32 KiB on a PSRAM board declares `heap_size`.

---

### Phase 21 — dbt: multi-arch toolchain plugin ✅

`board.yaml` gains the `arch:` and `sdk:` fields. `tools/dbt/toolchain/` becomes a plugin directory.

- [x] **`board.yaml`**: `arch:` and `sdk:` fields added to the 4 existing boards.
- [x] **`tools/dbt/toolchain/__init__.py`**: `load_plugin(sdk)` + `get_board_plugin()` — dispatches to the right plugin module.
- [x] **`tools/dbt/toolchain/esp_idf.py`**: first plugin — `SDK`, `ARCH`, `find_compiler()`, `cflags()`, `ldflags()`, `linker_script()`, `build_kernel()`, `flash_kernel()`, `monitor()`, `find_toolchain_root()`.
- [x] **`builder.py`**, **`cli.py`**, **`flashimg.py`**, **`kernel.py`**: dispatch through `get_board_plugin()` — no more direct import of `toolchain.py`.
- [x] Old `toolchain.py` removed — replaced by the `toolchain/` package.

---

### Phase 22 — Syscalls and PicoLibc migration ✅

Speed and lightness: make the ABI reliable.

- [x] **`duneos_api_t` — typed API table (ABI v3)**: `kernel/duneos_kernel/include/duneos/api.h` defines a struct of function pointers covering `fs`, `mem`, `thread`, `time`, `sys`. The loader injects the address of the kernel singleton into the app's `__duneos_api_ptr` symbol before calling `app_main`. O(1) resolution, no need for a string lookup.
- [x] **`DUNEOS_ABI_VERSION` → 3**: `abi.h` bumped; forward compatibility guaranteed (v1/v2 apps without `__duneos_api_ptr` still use the `duneos_symbol_table_get()` symbol table).
- [x] **`kernel/duneos_kernel/src/api.c`**: static `s_api` instance + `duneos_api_get()`. Thin wrappers for `read` (check_app_writable_ptr), `write` (check_user_ptr), `dup`/`dup2`, `dprintf`, `opendir`/`readdir`/`closedir`, loader and IPC through `void *` (avoids the kernel↔loader circular dependency).
- [x] **Statically allocated stack (`xTaskCreateStaticPinnedToCore`)**: exact bounds `[stack_mem, stack_mem+stack_size)` known → `check_app_writable_ptr` can validate kernel→app write pointers.
- [x] **Two-level pointer validation**: `check_user_ptr` (permissive, for source buffers) + `check_app_writable_ptr` (strict, for target buffers). Rejects the peripheral space and IRAM.
- [x] **cJSON manifest parser**: replaces the old `strstr`/`sscanf` with `cJSON` in `loader.c`. Non-fatal on invalid JSON (boots with defaults).
- [x] **`duneos_exit` relocated into `supervisor.c`**: semantically correct home (a lifecycle operation). Removed from `symbols.c`.
- [x] **PicoLibc migration**: `-isystem picolibc/include` already injected by `esp_idf.py`. `-D_POSIX_C_SOURCE=200809L` exposes `clock_gettime` etc. `-D__PICOLIBC_ERRNO_FUNCTION=__errno` routes `errno` through the kernel's FreeRTOS TLS.
- [x] **`libdune.a` — userspace POSIX library**: `libdune/src/`: `libdune_ptr.c` (`__duneos_api_ptr` anchor), `libdune_fs.c` (file + directory I/O), `libdune_mem.c` (malloc/free/realloc/calloc), `libdune_thread.c` (pthreads + semaphores), `libdune_time.c` (clock, gettimeofday, usleep, sleep, nanosleep), `libdune_sys.c` (DuneOS lifecycle, IPC, supervisor, loader, PicoLibc `__errno`).
- [x] **`<duneos/libdune.h>`**: complete app-facing header — declares `duneos_restart_policy_t`, `duneos_slot_info_t`, every non-POSIX DuneOS function, `duneos_sys_restart()`, `duneos_sys_free_heap()`.
- [x] **`dbt build` integrates libdune**: `builder.py` calls `build_libdune()` before the link — per-arch cache in `libdune/build/{arch}/libdune.a`, invalidated by the mtime of the sources and headers. `find_compiler()` in `esp_idf.py` now exposes `ar` in the `tc` dict.

---

### Phase 23 — The Flipper DX (USB device subsystem) ✅

The ultimate plug-and-play experience.

- [x] **TinyUSB**: composite MSC+CDC on `espressif/esp_tinyusb ^2.0.1~1`. `drv_usb.c` initialises the device stack.
- [x] **USB MSC (mass storage)**: `/sd` exposed for drag-and-drop. `duneos_vfs_get_sd_card()` passes the sdmmc handle to the MSC backend.
- [x] **USB CDC (console)**: `drv_usb_cdc.c` — mutex-serialised TX (a single non-blocking `write_flush`, no collision), RX through a ring buffer + semaphore → `/dev/ttyUSB0`. `apps/system/usb_shell/` + `apps/system/shell_core/` replace `system/shell/`.
- [x] **`console: none`**: `bspgen.py` emits `CONFIG_ESP_CONSOLE_NONE=y` for OTG boards — UART0 stays free for apps. klog is redirected to CDC at runtime through `esp_log_set_vprintf`.

---

### Phase 24 — DHI (DuneOS Hardware Interface) ✅

Isolate the kernel to begin the exit from the Espressif framework. **The scope of this phase is the hardware HAL only**: 6 pure HAL headers (UART/GPIO/I2C/SPI/ADC/time), Xtensa implementation, HW driver migration, multi-arch infrastructure. The complete purge of the other ESP-IDF types (`esp_err_t` in the core headers, FreeRTOS handles, `esp_*` networking) happens *incrementally* in the phases that actually touch those files (26, 27).
- [x] **Hardware DHI headers**: `hal_uart.h`, `hal_gpio.h`, `hal_i2c.h`, `hal_spi.h`, `hal_adc.h`, `hal_time.h` — pure types (`uint32_t`, `int`, standard C callbacks). Zero ESP-IDF dependency.
- [x] **ESP-IDF implementations**: `arch/xtensa_esp32s3/hal/hal_*.c` — ESP-IDF types **internally only**. Conditional compilation through the `arch.cmake` triple guard.
- [x] **HW backend migration**: `drv_uart.c`, `drv_gpio.c`, `drv_i2c.c`, `drv_spi.c`, `i2c_bus.c`, `drv_battery_adc_simple.c` delegate to the HAL. Input drivers (`btn_gpio.c`, `enc_quadrature.c`, `kb_iomatrix.c`) migrated. `dev_driver.h` and `i2c_bus.h` return `int`.
- [x] **Interrupt abstraction**: `duneos_hal_gpio_set_intr()` (kernel-internal use). **Userspace delivery implemented 2026-06-06** (2026 sprint, i2cscope app): `GPIOCHIP_SET_IRQ` arms a line for edge detection, `read()` on `/dev/gpiochip0` returns timestamped `gpio_event_t` — Linux's GPIO chardev line-events model ([ADR 019](docs/adr/019-linux-device-interface-semantics.md)). No signal/`poll` required any more for the edge-stream case.
- [x] **Arch in the manifest**: `arch[32]` field in `duneos_app_manifest_t`. The loader rejects cross-ISA `.dap` files. `dbt builder.py` injects `arch` from the toolchain plugin.
- [x] **Numeric IDs in the BSP**: `bspgen.py` emits the SPI host and ADC unit as integers.
- [x] **`arch.cmake` self-selection**: `file(GLOB arch/*/arch.cmake)` + triple guard. Adding an arch = creating a single file, zero changes to the kernel core.

**`esp_err_t` debt in the core headers — spread by target phase (not by a separate "Phase 24b")**:

| Public header | Planned migration | Rationale |
|---|---|---|
| `init.h` (1 fn) | **Pre-25, micro-task** | Calls no ESP-IDF API internally, just POSIX. Trivial isolated migration. |
| `task.h`, `supervisor.h` (4 fns + 2 typedefs) | **Phase 26 (OSAL)** | `xTaskCreate`/`xTaskNotify`/etc. disappear in favour of `osal_*` — the return type changes naturally. |
| `vfs.h` (6 fns) | **Phase 27 (native VFS)** | `esp_vfs_register`/`esp_vfs_fat_*`/`esp_vfs_littlefs_*` disappear in favour of native `duneos_vfs_*`. |

**Decided return convention (ADR — see Phase 24.5)**: `int` returning **0** on success, **-errno** on failure (`-ENOENT`, `-EIO`, `-ENOMEM`, `-EINVAL`, …). No dedicated `duneos_status_t` enum. A private `esp_to_errno()` helper during the transition, removed when its calling `.c` migrates.

**Documentation micro-fix to include in the init.h micro-task**:

- Stale comment at `input_ioctl.h:47` (mentions `xTaskGetTickCount() * portTICK_PERIOD_MS` whereas the field is now filled through `duneos_hal_monotonic_us() / 1000`).
- Comment at `task.h:8-10` "FreeRTOS abstraction" — to be reworded as "OSAL abstraction" at Phase 26.

**Driver placement debt** — stemming from [ADR 009](docs/adr/009-driver-boundary.md) (kernel/userspace boundary) and [ADR 010](docs/adr/010-arch-accelerators.md). Six items. This list reflects the **honest state** (revision 2026-05-20): an item is only marked `[x]` when it is *completely* closed (clean kernel + apps migrated + tests passing).

- [x] **#4 — `hal_encoder` capability HAL (ADR 010 Pattern A)**: `hal_encoder.h` + Xtensa PCNT backend (strong symbol) + GPIO polling fallback (weak symbol). `enc_quadrature.c` reduced to a thin shim. RP2040 backend (PIO) to be added in Phase 29.

- [x] **#6 — Expose SPI3 as /dev/spi-N + #2 ST7789 userspace** (combined) — **delivered 2026-05-20**:
  - `drv_spi.c` is multi-host (`s_slots[MAX_RAW_BUSES]`, one driver per bus with `container_of` to recover the bus from the callback)
  - `bspgen.py` emits `DUNEOS_SPI{1..N}_HOST/MOSI/CLK/MISO/MAX_FREQ_HZ/BUS_SHARED` for each `role: raw` plus `DUNEOS_NUM_RAW_SPI_BUSES`
  - `boards/m5stack-cardputer/board.yaml` declares SPI3 (id=3) as `role: raw`; display pins split out as device-specific (`cs_pin/dc_pin/rst_pin/bl_pin` in the `display` section) with `spi_id: 3`
  - `drv_disp_st7789.c` removed from the repo, `CONFIG_DUNEOS_DRV_DISP` removed from Kconfig, `vfs_dev.c` purged of the register call, `CMakeLists.txt` simplified
  - `libst7789.c` is pure userspace: opens `/dev/spi-<DUNEOS_DISPLAY_DEV_INDEX>` + `/dev/gpiochip0`, complete ST7789 init sequence, exports `duneos_disp_ops`
  - `libdisp.c` is a thin dispatcher to `duneos_disp_ops` (a real vtable)
  - `capabilities.py`: the `display` capability now pulls in `lib${board.display.driver}.c`
  - `boardgen.py` `_board.h` emits `DUNEOS_DISPLAY_DEV_INDEX` + device pins + MADCTL/rotation/offsets on non-PSRAM boards; emits `DUNEOS_DISPLAY_DEV "/dev/fb0"` on PSRAM
  - Build status: kernel ✓, buildall 25/25 ✓
  - **Device tests still to validate**: g_shell + gfx_demo on the CardPuter through /dev/spi-1; T-Embed unchanged through /dev/fb0

- [ ] **#1 — BQ27220 daemon** (code-complete on the CardPuter, T-Embed device validation pending):
  - **Status 2026-05-20**: implementation done (commit `022bec6`). Chosen IPC mechanism = a `/tmp/battery` file (binary `battery_info_t`) rewritten every 2 s by the daemon; the client does `read()` then `close()`. No named pipe, no kernel driver — maximum simplicity thanks to the existing `/tmp` tmpfs.
  - **Done**:
    - `apps/system/battery_daemon/battery_daemon.c` — `#ifdef DUNEOS_BATTERY_GAUGE_ADDR` guard (stub `exit(0)` on boards without a BQ27220) → the daemon builds everywhere without capability filtering
    - `apps/system/bin/battery/battery.c` — `/tmp/battery` → `/dev/battery0` fallback (covers the T-Embed BQ27220 *and* the CardPuter ADC)
    - `tools/dbt/boardgen.py` — a new `_battery_block()` emits `DUNEOS_BATTERY_I2C_DEV`/`_GAUGE_ADDR`/`_TMPFS_PATH` into `_board.h`
    - Kernel purged: `drv_battery_bq27220.c` removed, `CONFIG_DUNEOS_DRV_BATTERY_BQ27220` dropped (Kconfig + CMakeLists + vfs_dev.c), `DUNEOS_BATTERY_GAUGE_ADDR` dropped from `board_config.h`
    - `boards/lilygo-t-embed-cc1101/init.yaml` adds `/bin/battery_daemon.dap restart: always`
    - `sdk/sensor/libbq27220.c` — drop `<sys/ioctl.h>` (header does not exist in `xtensa-esp-elf`)
    - `dbt buildall` → 27/27 OK; CardPuter kernel build OK
  - **Left to close**: flash the T-Embed → check that `battery_daemon` shows up in klog at boot, that `/tmp/battery` is filled, and that the `battery` shell command returns `voltage/charge/status`. **Until that device test is done, the item stays `[ ]`.**

- [ ] **#3 — GPIO expander C drivers** (code-complete, hardware validation pending — no expander board owned today)
  - **Status 2026-05-20**: 3 drivers delivered, T-Embed kernel builds OK with all 3 enabled, 27/27 apps OK on the CardPuter.
  - **Done**:
    - `kernel/duneos_kernel/src/drivers/gpio/drv_gpiochip_sx1509.c` — 16-bit SX1509, RMW shadows for DIR/DATA/PULLUP, per-driver mutex, container_of pattern (multi-instance through `MAX_SX1509_INSTANCES=4`)
    - `kernel/duneos_kernel/src/drivers/gpio/drv_gpiochip_pcf8574.c` — 8-bit quasi-bidirectional PCF8574 (input = write 1, output = direct SET_VALUE, SET_PULL rejects NONE/DOWN because the internal pull-ups are always on)
    - `kernel/duneos_kernel/src/drivers/gpio/drv_gpiochip_mcp23017.c` — explicit STUB (klog warning at boot, inline doc pointing to the SX1509 as a template)
    - CMakeLists.txt: 3 `if(CONFIG_DUNEOS_DRV_GPIOCHIP_*)` blocks
    - vfs_dev.c: extern decls + register calls (order: *after* `drv_i2c_register()` so that `i2c_bus_init()` has run)
    - Test: T-Embed board.yaml with `gpio_expanders: [sx1509, pcf8574, mcp23017]` → kernel links OK, 3 `.obj` produced
  - **Note**: a Phase 24.9 (driver self-registration) will later remove the repetitive `#ifdef` blocks; each driver will use `DUNEOS_DRIVER_REGISTER()` instead. Not a blocker for this closure.

- [?] **#5 — uinput + userspace input drivers** — **DISPUTED, state unknown**
  - **Status 2026-05-20**: implementation done; CardPuter + T-Embed kernels build OK with the daemons enabled; 29/29 apps OK on both boards. **Keyboard tested on the CardPuter device — kb_iomatrix.dap injects the events, the shell and g_shell still receive keystrokes.**
  - **Done**:
    - Kernel: `kb_iomatrix.c` + `btn_gpio.c` removed. `drv_input.c` gains the `INPUT_INJECT_EVENT` ioctl (single handler for userspace injection; internal `drv_input_push_event()` remains for the encoder ISR path). Kconfig purged of `DUNEOS_DRV_INPUT_IOMATRIX/BTNGPIO` (the encoder stays).
    - Userspace: `apps/system/kb_iomatrix/` + `apps/system/btn_gpio/` (10 ms polling daemons, opening `/dev/gpiochip0` + `/dev/input/event0`, `#ifdef` guard to build as a stub on boards without the feature)
    - `boardgen.py`: a new `_input_block` emits `DUNEOS_KB_*` + `DUNEOS_BTN_GPIO_*` + `DUNEOS_INPUT_DEV` into `<duneos/board.h>` (per-app); `duneos-bspgen.py` no longer emits them into `board_config.h` (kernel) since the kernel no longer consumes them
    - CardPuter `init.yaml`: adds `/bin/kb_iomatrix.dap restart: always`. T-Embed: adds `/bin/btn_gpio.dap`.
  - **Left to close**: validate on device (CardPuter) that `g_shell` still receives its events after boot. Strict process — `[ ]` pending hardware observation.
  - **Why this item is marked `[?]` and not resolved either way.** The header claims "validated on device 2026-05-20" and the status line says the keyboard was tested on the CardPuter; the "Left to close" line above says the same validation is still pending. Both were written in the same revision. **Nothing in the tree can settle it** — a hardware observation leaves no artefact here, and no test covers it (the QEMU bench models no keyboard, ADR 039). Picking a side would be inventing a fact, and the rule directly below this list forbids exactly that. It stays disputed until somebody puts a CardPuter on the desk and says which line is true.
  - **Architecture note**: scan latency increases (each ioctl is a function call, but 8 row selects × 7 col reads = ~56 ioctls per scan). On the CardPuter without an MMU and with the API dispatch table, this is µs-level — it should stay << 1 ms per scan. To be measured if fast typing feels less fluid.

> `[?]` is not a third state in this process — it is the honest record of a claim the tree cannot arbitrate, and it resolves to `[ ]` or `[x]` on hardware, never by argument.

> `[~]` marks an item **delivered on the host and build gates whose board run is still open** (the 2026-12-13 policy: specs merge on green CI, hardware runs are batched; the batch is §6 "Pending board runs"). It becomes `[x]` only when that run is recorded.

> No item is marked `[x]` until **the kernel no longer holds the obsolete code** + **the migrated apps pass the tests**. No "MVP/PARTIAL" mid-implementation — every item is either `[ ]` or `[x]`, never in between. This discipline enacts the **100 % closure process** established 2026-05-20.

---

### Phase 24.5 — Design decisions / ADR ✅

**13** short ADRs closed this phase — the ones listed below, ADR 000 to ADR 012. (The heading used to say "11"; the list under it has always had 13 entries.) Michael Nygard format, 1 page maximum each, status `Accepted · 2026-05-19`. All the choices consumed by phase 24 (debt) and 25-29.

**`docs/adr/` holds 55 ADRs today** (`docs/adr/*.md` minus `README.md`), not 13: ADR 013 to ADR 054 were written after this phase, by the phases and sprints that needed them.

> **Recorded gap, deliberately not closed here.** ADRs 025-038 describe work that is delivered and that **no phase in this roadmap accounts for** (app concurrency under RAM pressure, file-type associations, ambient system state, offscreen canvas, stack auto-sizing, frugal WiFi, navigation handoff, captured-output streaming, coreutils conventions, shell pipelines and scripting, MicroPython, the regex engine, userspace logging). Redistributing them into the phase structure is a design decision the owner has not taken, so it is not taken here. The gap is the record.

- [x] **ADR 000** — ADR process
- [x] **ADR 001** — `int`/-errno error model (consumed by 26-27)
- [x] **ADR 002** — OSAL API, static-storage handles only (consumed by 26)
- [x] **ADR 003** — memory caps, silent fallback to DRAM (consumed by 26)
- [x] **ADR 004** — task priorities, 5 symbolic levels (consumed by 26)
- [x] **ADR 005** — path conventions, a mandatory flash filesystem (consumed by 25, kernel boot). The kernel mounts it at the root (`vfs.c:33`); the ADR body was corrected to match on 2026-12-13.
- [x] **ADR 006** — manifest extensibility, unknown fields ignored (consumed by 25, loader)
- [x] **ADR 007** — multi-arch smoke test (consumed by 26-28, prerequisite for 29)
- [x] **ADR 008** — memory fragmentation strategy (consumed by 20 TLSF, kernel review policy)
- [x] **ADR 009** — kernel/userspace boundary for drivers (consumed by the Phase 24 debt, every new driver PR)
- [x] **ADR 010** — architecture-specific accelerators (consumed by the Phase 24 debt hal_encoder, Phase 29 PIO)
- [x] **ADR 011** — threat model: permissions are advisory (consumed by Phase 32 signing, README warning, future security claims)
- [x] **ADR 012** — test strategy: host-side first (consumed by Phase 26+, prerequisite of the OSAL refactor)

---

### Phase 24.7 — Safe boot & recovery 🟡 CODE COMPLETE, hardware validation open

**Why here (before Phase 25):** an `init.yaml` that launches a `restart: always` service which crashes at startup puts the board into a restart loop. On the CardPuter, with no dedicated boot button and no accessible UART, the only way out is `dbt system flash` — which assumes USB MSC mounts BEFORE the crash. That is not guaranteed. Phase 25 (`dbt system deploy`) will automate deployments that can introduce exactly this bug → we must be able to recover before then.

**Minimal scope**:

- [x] **Circuit breaker in the supervisor**: by default a 4th counted exit within 30 s → `breaker_tripped`, restart skipped, klog "circuit breaker tripped, restart disabled". `breaker_max_crashes` and `breaker_window_ms` fields in the slot, defaults used when 0. An exit counts when its code is non-zero, or when it is 0 and the instance ran under 1 s; a user `exit` past that second, or `restart <name>`, does not count (SUP-03, below). A per-service configurable `init.yaml` field is deferred (the defaults are enough for development).
- [~] **Hold-key-at-boot fallback**: **implemented, never run on hardware.** `init.c:31-48` `recovery_pin_held()` sets the pin to input with the matching pull, settles it, reads the level; `init.c:181-201` swaps the normal `/init.yaml` + `/sd/init.yaml` chain for `/init.yaml.safe` when it is held. `boards/lilygo-t-embed-cc1101/board.yaml:250` declares `recovery_pin:`, `duneos-bspgen.py:592` translates it (both the shorthand `recovery_pin: 6` and the `{pin, active_low}` form), and `flashimg.py:482` stages the safe image. **`[~]`, not `[x]`**: the whole point of this item is that a button rescues a bricked board, and nothing but a board can prove that. Requires hardware testing — SAFE-01 criterion 13 below.
- [ ] **SAFE-01 — the recovery image reaches a usable console** (`specs/SPEC-safe-01-recovery-console.md`). Board run 2026-12-14: criterion 16 passes; 13 (side-key hold) needs a human. Found on the T-Embed 2026-12-07: the pin worked, then `cannot open '/bin/usb_shell.dap'` — the safe init was a constant naming `usb_shell`, a CDC shell on a board with no CDC. Code delivered: `flashimg.py:300` `safe_init_app()` derives the shell from `board.yaml` (`usb.cdc.enabled` → `usb_shell`, `console: usb_jtag` → the new `apps/system/jtag_shell` over `/dev/usbserjtag`, explicit `console: uart` → `uart_shell`), adds it to `/bin` when the profile omits it, refuses a `recovery_pin` board with no transport; `usb_shell`/`jtag_shell` declare `usb_cdc`/`usb_serial_jtag` capabilities, so `dbt system check` and staging refuse either on a board that cannot run it, regular `init_flash` entries included. `t-embed-default` and `t-embed-recovery` started `jtag_shell` until USB-04 moved the T-Embed to OTG, since when they start `usb_shell`. Open, board-only: criteria 13 (hold the side key on the T-Embed, `help` + two `ls` on `/dev/ttyACM0` — the first proof that `/dev/usbserjtag` opens through the DuneOS `/dev` mount), 14 (CardPuter regression) and 16 (t-embed-default reaches its shell). The hold-key bullet above becomes `[x]` only when 13 passes.
- [ ] **SHELL-01 — every shell survives the loader's fd-1 rebind across a restart** (`specs/SPEC-shell-01-stdio-fd-guard.md`). Closes SAFE-01's open follow-up (after a restart `open()` could hand a shell fd 1, which the next captured run closed as "stdout", taking the console with it). Code delivered (the loader half, `hold_stdout()` and its per-run `/dev/null` placeholder, was replaced by SHELL-02 and no longer exists): `apps/system/shell_core/shell_fd_guard.c` `shell_open_above_stdio()` is the one copy of the fd 0..2 park, called by `open_target()` and by `usb_shell`, `uart_shell` and `jtag_shell` (SAFE-01's `open_console()` moved there), host-tested by `tests/host/test_shell_fd_guard.c`. Open, board-only (LEG-37 — the loader change sits on the shell's stack): criteria 6 (CardPuter usb_shell `exit`/`ls` rounds), 7 (the same on t-embed-default over `/dev/ttyACM0`) and 8 (CardPuter `test_crash` then `ls`).
- [x] **SHELL-02 — captured stdout keeps working, run after run and restart after restart** (`specs/SPEC-shell-02-captured-stdout-fd.md`). Hardware found SHELL-01's per-run close/`/dev/null` reopen of fd 1 failing for good after a few runs (T: after 4 restarts, M: on the 10th run), which emptied every pipe and redirect and hung `usb_shell` after `exit`. Code delivered: fd 1 bound once to `/dev/shellpipe` on the first captured run and not closed by a healthy run (`kernel/duneos_loader/src/captured_stdout.c`; the buffered path collects through a locked sink; each run probes fd 1 with `DUNEOS_SHELLPIPE_IOC_PROBE` and rebinds if an app closed or replaced it, never closing an fd 1 another task holds), fds a captured run leaves open closed at `captured_leave` (`duneos_captured_fd_snapshot`/`_leaked`), `shell_open_above_stdio()` refuses fd 0-2, `exit` closes the console; host-tested by `tests/host/test_captured_stdout.c` (both hardware sequences), `test_shell_fd_guard.c`, `test_captured_state.c`. Cause of the original open failure not measured (no board in the build cycle; the fix does not depend on it). **Board run 2026-12-14 (main `fc8c2e7`): pipes, redirects and `exit` pass on both boards.** The >= 64 KiB pipe criterion passes on the T-Embed; on the CardPuter it is replaced by the owner's ruling (2026-12-14): on a no-PSRAM board a pipe is capped by free RAM (~17 KB on the CardPuter with the 32 KiB `/tmp` reserve) and the overflow is reported; streaming pipes are SCRIPT-04.
- [x] **LOADER-01 — an app with an unresolved symbol is refused** (`specs/SPEC-loader-01-unresolved-symbols.md`). Board run 3 logged `unresolved symbol: 'strpbrk'` on every boot: the loader relocated the call to address 0 and `wifi_daemon` would crash saving a network. Code delivered: `duneos_load_check_imports()` in `kernel/duneos_loader/src/load_imports.c` refuses the image (`-ENOENT` for a missing export, `-EACCES` for a permission-denied one) after logging every offending name; `dbt build` fails on the same condition (`tools/dbt/symcheck.py`, `tools/dbt/tests/test_symcheck.py`); `known_yaml.c` uses `strchr`. Board run 2026-12-14 (main `fc8c2e7`): no `unresolved symbol` line at boot on either board, and a crafted `.dap` is refused on the device. Not exercised (headless run): graphical SD apps loading; covered by the host and build gates.
- [x] **Guaranteed USB MSC ordering before init**: verified in the `main.c` flow — `duneos_vfs_init()` calls `drv_usb_preinit()` as its first action (TinyUSB + MSC + CDC drivers installed), then the VFS mounts, then `drv_usb_register()` (MSC phase 2), and only then `launch_from_init_yaml()`. USB CDC stays reachable even if every init.yaml service trips its breaker. Documented in the README.
- [x] **`dbt flash sysbin --safe`**: option implemented. Generates a minimal init.yaml (`usb_shell.dap` only, restart: always) and flashes the sysbin. Touches neither the factory partition (kernel) nor anything else.
- [x] **README.md doc**: a "Recovering from a bad init.yaml" section added, describing the circuit breaker + `--safe` flash + the USB guarantee. Hold-key will be documented when the item above is delivered.

> This is NOT an OTA system, nor A/B partitions, nor a custom bootloader. Just the safety nets needed not to brick a board during development. Full OTA is a separate future phase.

---

### Phase 24.8 — `<duneos/board.h>` auto-generated by dbt (ADR 015 Pattern 2) ✅

Eliminates hardcoded device paths (`/dev/disp0`, `/dev/spi-1`, etc.) in the SDK libs and the apps. `dbt build` generates a per-app `_board.h` header from `board.yaml` + capability resolution, containing every needed define. Apps include `<duneos/board.h>` (an alias resolved through `-I<build_dir>`).

- [x] **`tools/dbt/boardgen.py` generator**: reads the active `board.yaml`, emits `build/<app>/_board.h`. The MVP ships 4 sections: storage (DUNEOS_HAS_SD, DUNEOS_FLASH_MOUNT, DUNEOS_SD_MOUNT), display (DUNEOS_DISPLAY_DEV "/dev/disp0" or "/dev/fb0" depending on PSRAM, DRIVER, WIDTH, HEIGHT), input (DUNEOS_INPUT_DEV), i2c (DUNEOS_I2C0_DEV, …). Capability filtering deferred until the list grows.
- [x] **`builder.py`**: calls `boardgen.write_to(build_dir, ...)` before compiling, adds `-I<build_dir>` to the include paths.
- [x] **`kernel/duneos_kernel/include/duneos/board.h` alias header**: `#include "_board.h"` — resolved through the app include paths.
- [x] **`libdisp.c` migration**: uses `DUNEOS_DISPLAY_DEV` instead of a hardcoded `"/dev/disp0"`. The future switch to userspace SPI (Phase 24.6) is transparent for libdisp.
- [x] **`libst7789.c` migration**: delivered within the Phase 24 debt #6+#2 (commit `109d53c`). Reads `DUNEOS_DISPLAY_DEV_INDEX` + device pins from `<duneos/board.h>` — opens `/dev/spi-N` according to the board, no more `/board.info` parsing.
- [x] **Rebuild dependency on `board.yaml`**: implicit — `boardgen.write_text()` rewrites `_board.h` on every `dbt build`, so the mtime is fresh → gcc recompiles the `.c` files including it. No dedicated stamp file needed.
- [x] **Capability filtering** (Phase 24.8 commit): `boardgen.py`'s `CAPABILITY_TO_BLOCKS` maps `display→_display_block`, `input→_input_block`, `battery→_battery_block`. Apps declaring `capabilities: [...]` receive only the matching blocks. Apps with no `capabilities:` keep every block (backward compatibility). `capabilities.py` accepts marker-only capabilities (no board_key → no driver dispatch, no sources). The input daemons (kb_iomatrix, btn_gpio) declare `capabilities: [input]`. Validation: g_shell (`capabilities: [display]`) no longer receives the `DUNEOS_KB_*` defines but keeps `DUNEOS_INPUT_DEV` (always on for consumers).
- [x] **Practical validation**: `dbt buildall` → 29/29 OK with filtering. g_shell, gfx_demo, battery_daemon, kb_iomatrix, btn_gpio tested.

> **Apps that benefit immediately**: libdisp.c (already migrated). Future apps that do `open(DUNEOS_INPUT_DEV)`, `open(DUNEOS_I2C0_DEV)`, etc. instead of hardcoding the paths.

> **Why before 24.9?** Immediate user-visible impact: it lets an app be ported to a second board without touching the SDK libs. 24.9 is kernel-internal — useful but invisible from the app side.

---

### Phase 24.9.5 — Captured-app exit semantics (ADR 016) ✅

**Why this phase**: an observation made while flashing gfx_demo onto the CardPuter. `duneos_exit(1)` from a captured app (a bin launched by the shell) did a `vTaskDelete(NULL)` which kills **the shell's task** (because captured = the same task as the caller). Symptom observed: "every time gfx_demo fails, my shell restarts". A classic footgun for apps written assuming POSIX `exit()` semantics. A small phase, critical for stability, to be done before the graphical launcher (which will launch several captured apps).

- [x] **Shell auto-dispatch spawned/captured**: `try_run_bin` (`apps/system/shell_core/shell_cmds.c`) reads `manifest->heap_size` after `loader_load`; if > 0, unload + `supervisor_launch` (spawned mode, dedicated heap). Otherwise, the captured fast path. Lets gfx_demo run with its heap_size=81920 when the user types `gfx_demo` without `run` in front. First piece delivered 2026-05-20 — fixes the gfx_demo crash on the CardPuter.
- [x] **`setjmp`/`longjmp` mechanism**: `loader.c` installs `s_captured_jmp` (jmp_buf*) + `s_captured_code` + `s_captured_mux` (portMUX) + `s_captured_lock` (anti-nesting mutex). `duneos_loader_run_captured` does the `setjmp(env)` before `app->entry()`; `duneos_loader_captured_longjmp(code)` is called by `duneos_exit` through the `s_loader_ops.captured_longjmp` callback registered in `duneos_loader_ops_t`. Nested captured runs are refused through `xSemaphoreTake(s_captured_lock, 0) != pdTRUE`. *Superseded by EXIT-01: that state moved to the supervisor's per-task record (`captured_state.c`), and the loader callbacks are gone.*
- [x] **Linear stdout teardown after the setjmp join**: both paths (normal return + longjmp) converge at the same place after the `setjmp` block, so the single `close(STDOUT_FILENO)` that ends the capture runs once. No double close. stdout is not restored: since SHELL-02 fd 1 stays bound to `/dev/shellpipe` and a healthy run never closes it; the loader re-closes it only when a probe finds the binding replaced (SHELL-01's `/dev/null` placeholder is gone).
- [x] **Anti-`pthread_create` hook when captured**: `api.c` wraps `pthread_create` in `api_pthread_create`, which calls `duneos_supervisor_captured_active()` (a new helper exposed by `supervisor.h`, reading `s_loader_ops.captured_active`; *superseded by EXIT-01: it now reads the per-task record in `supervisor.c`*) and returns `EPERM` when captured. Blocks the app in kernel space; libdune needs no separate check.
- [x] **Doc in `<duneos/libdune.h>`**: a new "Captured app contract" section at the top of the header — lists the 3 constraints (no pthread, free what you malloc, close what you open) + explains the dispatch through the manifest's `heap_size`. The `duneos_exit` documentation points to that block.
- [x] **Regression test on device**: `run test_crash` returns to the prompt without restarting the shell — board run 2026-12-14 (main `fc8c2e7`), CardPuter and T-Embed.
- [x] **CLAUDE.md Hard-Won Lessons**: the "duneos_exit captured" entry updated to reflect that the fix has shipped (longjmp through captured_active+captured_longjmp) + the captured-mode contracts. *Superseded by EXIT-01: the entry now describes the per-task record.*

> **Real cost**: ~30 LoC added (3 files: supervisor.h, supervisor.c, api.c). The setjmp mechanism was already implemented on the loader side before this session; only the pthread_create hook and the documentation were missing. No ABI change.

---

### Phase 24.10 — libgfx streaming mode (frugal memory) ✅

**Why this phase**: an observation made while debugging Tier A — on the CardPuter without PSRAM, the userspace back-buffer costs 64 KiB per gfx app. With 320 KiB of DRAM in total and several potentially co-resident gfx apps (launcher + game + …), the memory budget becomes critical.

- [x] **New mode in `gfx_open()`**: `gfx_open_mode(GFX_MODE_STREAM)` does not malloc a back-buffer. `gfx_open()` stays backward-compatible (= `gfx_open_mode(GFX_MODE_BUFFERED)`).
- [x] **`gfx_pixel(x,y)` supported in STREAM but slow**: emits a 1×1 area through `disp_write_area` (1 SPI tx per pixel — apps optimise by moving to `gfx_rect`/`gfx_text` for batched row writes).
- [x] **Streaming-compatible primitives**: `gfx_fill`, `gfx_rect`, `gfx_text` — each composes a stack row buffer (≤640 bytes for 320px max) then calls `stream_write_area` per row. No heap allocation.
- [x] **`gfx_flush()` is a no-op in STREAM**: drawings already committed; FB_FLUSH if the backend is FB0.
- [x] **Runtime choice**: `gfx_open_mode(mode)`; the mode is stored in `gfx_ctx`. Every draw op branches on the mode.
- [x] **`gfx_demo` migration**: moves to `GFX_MODE_STREAM` + `heap_size: 4096` (instead of 81920). Test to be validated on device — it must coexist with g_shell without exit 16.
- [x] **gfx.h doc**: explains BUFFERED vs STREAM + use cases.

> **Real cost**: ~100 LoC in gfx.c. API added: `gfx_open_mode(mode)`. Existing apps (g_shell, gfx_demo, future ones) opt in through the flag.
> **Device test pending**: `dbt flash kernel` + `dbt system flash` then `gfx_demo` on the CardPuter with g_shell in init.yaml must no longer exit 16. The SPI conflict warning may remain — that is Phase 24.11.

---

### Phase 24.11 — drv_spi multi-owner sharing (refcount per CS) ✅

**Why this phase**: a hardware-visible regression introduced by the Phase 24 debt #6+#2 (userspace libst7789 migration). Before: the kernel `/dev/disp0` was single-owner — several apps could write to it and the kernel driver serialised the SPI transactions for free. After: each app doing `open("/dev/spi-N")` + `ioctl(SPI_SET_CS, N)` adds its own ESP-IDF `spi_device_handle_t`. Two apps with the same CS pin (obvious case: g_shell + gfx_demo, both CS=37 for the display) trip `"GPIO N is conflict with others and be overwritten"`, the GPIO matrix routing is overwritten for the second device, and when the second closes its fd the first one's routing is not restored → the first app loses its transactions. Observed 2026-05-20 on the CardPuter: `gfx_demo` exits 1 (without STREAM) or g_shell freezes after gfx_demo has run.

**Status**: ✅ validated on device 2026-05-20.

- [x] **Design: a pool of shared devices keyed by CS pin** — each `spi_bus_slot_t` has a `pool[MAX_DEVICES_PER_BUS]`; the first fd to `SPI_SET_CS=N` creates the ESP-IDF handle, the following ones refcount++. Close decrements, the last user removes it from the bus. Last-writer-wins on SET_MODE/SPEED (acceptable for same-chip sharing). Public API unchanged, transparent for apps.
- [x] **First attempt `c74f234` broke the boot** (root cause not identified) → reverted in `ed95012`.
- [x] **Second attempt `b19496b`**: lazy mutex (created on first use instead of in `register_one_bus`) + klog tracing at each step. Boot OK + multi-app SPI tested on device — g_shell + gfx_demo concurrently with no GPIO conflict, no more g_shell freeze after gfx_demo.
- [x] **Final device test**: g_shell + gfx_demo concurrently OK 2026-05-20.

---

### Phase 24.12 — Aligning the device interfaces on Linux (ADR 019) 🟡 IN PROGRESS

**The three open items moved to the Finished Xtensa product milestone (§6, 2026-12-13).**
**Why**: the `/dev` interfaces (app-facing) must follow Linux semantics, not ESP-IDF vocabulary — so that Linux userspace knowledge and code transpose directly, and to hold to the "partial POSIX layer" goal. ESP-IDF stops at the HAL ([ADR 009](docs/adr/009-driver-boundary.md)); the layer above speaks Linux. Decision recorded in [ADR 019](docs/adr/019-linux-device-interface-semantics.md). Started during the 2026 sprint (i2cscope app, sniffer).

- [x] **I²C → i2c-dev**: `struct i2c_msg {addr, flags, len, buf}` + `I2C_M_RD`, `I2C_SLAVE`/`I2C_RDWR` ioctls (array of msgs), kernel primitive `i2c_transfer()`. A probe is a write msg of len 0. Drivers (drv_i2c, expanders, libbq27220) migrated; `i2c_bus_write_read`/`I2C_SET_ADDR` removed from the ABI.
- [x] **GPIO events → gpio chardev line-events**: `GPIOCHIP_SET_IRQ` arms an edge, `read()` returns timestamped `gpio_event_t`.
- [x] **`select()` on `/dev`**: `esp_vfs` bridge (`start_select`/`end_select` in `vfs_dev.c`) + a per-driver `readable()` callback; gpio/input wake the waiting selectors. The exported `select` is esp_vfs's `select` (VFS + sockets), no longer the NET-only `lwip_select`. (`poll()` on `/dev` is still to be done — esp_vfs has no `poll`.)
- [x] **I²C reinit**: `ioctl(I2C_RESET)` (a DuneOS extension) re-initialises the controller to restore the SCL/SDA mux after a sniffer has taken the pins back as GPIO — changes use without a reboot.
- [ ] **SPI → spidev**: `struct spi_ioc_transfer`, `SPI_IOC_MESSAGE(n)`, `SPI_IOC_WR_MODE`/`WR_MAX_SPEED_HZ`/`WR_BITS_PER_WORD`. Replaces the current homemade SPI ioctl.
- [ ] **UART → termios**: `tcgetattr`/`tcsetattr`, `cfsetspeed`.
- [ ] **input (evdev) / fb (fbdev) review**: check the drift against the Linux models.

---

### Phase 24.13 — Reducing the app ELF section count (ADR 022) ✅

**Why**: apps are ET_REL files produced by `ld -r` with `-ffunction-sections`/`-fdata-sections`, hence one section per function/object (+ its `.rela` twin). The relocatable link GCs nothing, and the loader maps **every** `SHF_ALLOC` section (no GC there either). Two costs: (1) the **section count** explodes — the modular `i2cscope` reached 584 and exceeded `MAX_SECTIONS=512` on 2026-06-06; (2) the **dead code of the libs** (uncalled `ui_*`/`gfx_*` functions) is loaded into the 64 KB IRAM exec pool — the scarcest resource on the CardPuter without PSRAM. `-ffunction-sections` only makes sense with `--gc-sections`, which the app link does not do → today the flag only inflates the count without returning anything. Decision recorded in [ADR 022](docs/adr/022-app-elf-section-optimization.md).

**Status**: ✅ closed. The stopgap raised the cap; lever (A) then removed the cause. The measurement, the decision and the implementation all landed.

- [x] **Stopgap 2026-06-06**: `MAX_SECTIONS` 512→1024 in `loader.c` (the `section_bases[]` array is `calloc`ed per app and freed on unload — ~4 B/entry, transient). Unblocks multi-file apps; does not address the cause.
- [x] **Measure**: done on the launcher — **528 sections** with per-function/per-data sections, **18** without (`sdkconfig.defaults:106`). The section-header table the loader reads dropped from ~28 K to <1 K, which is what unblocked the app arena.
- [x] **Choose the lever** (ADR 022): **(A) chosen** — drop `-ffunction-sections`/`-fdata-sections` from the app CFLAGS (free, kills the inflation, loses the granularity of a future GC); (B) real function-level GC (partial link with an entry root — pays the most, riskier); (C) merge the sections through a linker script (`*(.text .text.*)` — fixes the count, keeps all the code).
- [x] **Implement** in `tools/dbt/constants.py` — `CFLAGS_COMMON` (`constants.py:45-46`) carries neither flag, and the comment there records why (`ld -r` does no `--gc-sections`, so per-function sections eliminate nothing and only inflate the loader's per-load transient). No app source changed, no linker script needed. Outcome in `sdkconfig.defaults:100-107`.

---

### Phase 24.14 — Input portability: intents, not key codes 🟡 CODE COMPLETE, hardware validation open

The launcher dropped every non-`INPUT_EV_KEY` event, so the T-Embed rendered a carousel its rotary could not move. Apps now dispatch on ten intents translated in `sdk/input/libinput.c` from the board's own `ioctl(INPUT_GET_TOPOLOGY)` answer — [ADR 042](docs/adr/042-input-intents-in-the-sdk.md). A button declares `intent:` (not `code:`), long-press ships so vocabulary reachability is a board-declaration property, and the on-screen keyboard costs nothing in an app that does not list it. Migrated: launcher, waves, wifi's prompt (then all of wifi, INPUT-02), files, drview and radar (INPUT-03a), snake and tetris through `sdk/game` (INPUT-03c), which stay in the t-embed profile with no keyboard marker.

Flash/RAM cost (criterion 15), measured against `9df68b5` with `xtensa-esp32s3-elf-size -A`:

| app | lists vkbd? | `.text` | `.rodata`(+`str1.1`) | `.data` | `.bss` | total |
| --- | --- | --- | --- | --- | --- | --- |
| launcher | no | +1038 | +80 | 0 | **0** | **+1118** |
| waves | no | +1016 | +58 | −4 | **0** | **+1070** |
| wifi | yes | +2018 | +211 | 0 | **+168** | **+2397** |

`.bss` is flat for the two apps that keep their translation state on the stack. wifi's **+168 B** is the file-scope `duneos_input_t s_dev` — `quit()` and the scan-wait loop both need it, and the app declares `heap_size` so it always runs spawned, where BSS sits inside its own slot's bounds. Zero-byte claim: `ui_text_entry.o`'s only undefined symbols are `ui_input_{init,draw,intent}` — no vkbd symbol at all — and launcher's ELF carries 0 vkbd/text-entry symbols against wifi's 8.

- [~] **INPUT-02 — every wifi action reachable through intents** (`specs/SPEC-input-02-wifi-intents.md`, ADR 042 amendment 2026-12-08). Tenth intent `INPUT_INTENT_MENU`, long-press only and unreached by the keyboard; the T-Embed knob declares `intent_long: MENU`, `long_ms: 600` — the first `intent_long:` on any board, so VALIDATE there is now release-timed in every app. A short click on a long-capable key still drives the double-click ALT latch (press-to-press gap); a long press neither completes nor anchors one. New pure helpers: `duneos_input_intent_label()` (hint words from the topology) and `sdk/ui/ui_action_menu.c` (wifi's Rescan / Disconnect / Forget on MENU). CardPuter keeps `r`/`d`/`f` and Enter, no menu. Code and host tests done; board runs open.
  Size delta vs `827530d` (`.text`+`.literal` / `.rodata` / `.data` / `.bss`, bytes, T-Embed build; section sizes read from the ELF section headers — the same figures `xtensa-esp32s3-elf-size -A` reports):

  | app | `.text` | `.rodata` | `.data` | `.bss` |
  | --- | --- | --- | --- | --- |
  | wifi | **+1382 — over the +1 KiB flag** | +258 | 0 | +56 |
  | launcher | +274 | +134 | 0 | 0 |
  | waves | +276 | +134 | 0 | 0 |

  wifi's `.text` is the action menu (state machine + draw) plus the derived hints; its `.bss` is the menu state and item array, legal because wifi runs spawned. launcher and waves pay for `duneos_input_intent_label` without calling it (`ld -r` does no `--gc-sections`, see Phase 24.13).
  - [ ] **AC16** — T-Embed, launcher and waves: knob moves, short press launches/opens, side key returns, a hold launches nothing; waves' double-click still toggles zoom ↔ pan. Not run.
  - [ ] **AC17** — T-Embed, wifi: rows 1-10 of the spec's table with knob, press, hold and side key only (Forget checked in `/data/wifi/known.yaml`, Disconnect → "Disconnected", Rescan with an empty list and with `wifi_daemon` stopped; vkbd hold commits nothing). Not run.
  - [ ] **AC18** — CardPuter: wifi's Enter, Esc, Up/Down, `r`, `d`, `f` exactly as on `827530d`, no menu; launcher and waves unchanged. Not run.
  - [ ] **Follow-up — fire MENU at the `long_ms` threshold, not on release.** Needs `btn_gpio` to emit REPEAT while a button is held (`libinput` already resolves on the first REPEAT past the threshold); without it nothing marks the 600 ms and the menu appears only when the knob is let go. Deferred by the PO on 2026-12-07.
- [~] **INPUT-03 — the remaining raw readers, ruled app by app** (ADR 042 amendment 2026-12-11). Split in three cycles, in this order.
  - [~] **INPUT-03a — files, drview and radar read intents** (`specs/SPEC-input-03a-browsing-apps-intents.md`). The wheel moves files' list and scrolls its viewer, moves drview's carousel and steps radar's zoom; a press opens (files, drview) or toggles radar's demo mode (Enter does too on the CardPuter, the one addition); BACK returns or quits, and in files without a keyboard it goes to the parent directory and quits from `/`. A latched wheel (double-click) keeps its primary function. Hints come from `duneos_input_intent_label()`. g_shell declares `requires: {keyboard: true}`; bin/input stays a raw diagnostic with no marker. No change under `sdk/input/`, `sdk/ui/`, the kernel or the boards. Code done; board runs open.
    Size delta vs `778ad41` (bytes, T-Embed build, `xtensa-esp32s3-elf-size -A`):

    | app | `.text` | `.rodata` | `.rodata.str1.1` | `.data` | `.bss` |
    | --- | --- | --- | --- | --- | --- |
    | files | +1612 | +88 | +43 | −4 | +124 |
    | drview | +1336 | +64 | +61 | −4 | +124 |
    | radar | +1368 | +92 | +95 | −4 | +124 |

    `.bss` +124 is the file-scope `duneos_input_t` (legal: all three declare `heap_size`, so they run spawned); `.text` is libinput plus the hint builders.
    - [ ] **AC9** — T-Embed (LEG-37): files — one notch = one row, press enters/opens, wheel scrolls the viewer, BACK returns, BACK in browse goes up and quits from `/`; drview — wheel moves, press opens, BACK returns, BACK in the gallery quits; radar — wheel cycles the zoom, press toggles demo, BACK quits. After a double-click the wheel does the same thing; a ≥600 ms hold triggers nothing. No reboot, watchdog or stack-watchpoint report. Not run.
    - [ ] **AC10** — CardPuter: every key of files, drview and radar as on `778ad41`, hints in the same words ("Enter", "Esc", "Left", "Up"/"Down"); only addition, Enter toggles radar's demo mode. Not run.
    - [ ] **AC11** — T-Embed launcher: g_shell shows the REQ-02 marker and the "needs a keyboard" prompt, confirming still launches it; files and drview carry no marker. Not run.
  - [~] **INPUT-03b — i2cscope reads intents** (`specs/SPEC-input-03b-i2cscope-wheel.md`, ADR 042 INPUT-03b amendment). Every screen reads `<duneos/input.h>`; scan's `reg:` and xfer's `tx:` hex prompts go through `ui_text_entry` (the vkbd below the entry on a board without keys, cleared and kept open after each submit), and the letter commands become MENU action-menu entries on a board without a keyboard: Rescan (scan and scenario lists), Save VCD (sniff), Run again (scenario result). The keyboard keeps its letters; on it the app drops Up/Down in the prompts and Left/Right on the lists, so the only CardPuter difference is the loss of Fn+Backspace forward-delete in the prompts (as in wifi). No change under `sdk/`, the kernel or the boards. Code done; board runs open.
    Size delta vs `86d0b12` (bytes, T-Embed build, `xtensa-esp32s3-elf-size -A`; i2cscope and the SDK files it linked are identical at `1b62114`):

    | app | `.text` | `.rodata` | `.rodata.str1.1` | `.data` | `.bss` |
    | --- | --- | --- | --- | --- | --- |
    | i2cscope | +3836 (under the +4 KiB flag) | +228 | +134 | −4 | +280 |

    `.text` is libinput + libinput_fd, `ui_text_entry`, the vkbd and the action menu, plus the hint builders; `.bss` is the file-scope `duneos_input_t`, two `ui_text_entry_t` and the shared `ui_action_menu_t` (legal: `heap_size: 4096`, so it runs spawned); `.data` −4 is the gone `g_input = -1`. The computed app stack goes from 5312 B to 5504 B.
    - [ ] **AC10** — T-Embed (LEG-37), deployed with `dbt deploy` including `/sd/i2cscope/*.scn`: main menu one notch = one row, press opens, BACK quits; scan lists 0x55 and 0x6B, Hold → Rescan (also after an empty result), a press opens the `reg:` vkbd, `0 4` + OK pushes a hexdump and a second command works, BACK returns twice; xfer `55 r2` logs one green `+`; sniff press captures, BACK stops, Hold → Save VCD writes `/sd/i2csniff-NNN.vcd`, Scan works afterwards; scenario `bq27220.scn` runs, Hold → Run again and Hold → Rescan work. After a double-click the wheel still moves lists by one row; no hint truncated; no reboot, watchdog or stack-watchpoint report. Not run.
    - [ ] **AC11** — CardPuter: (a) tracked `board.yaml`, the no-I2C screen quits on any key that yields an intent; (b) with the local, uncommitted I2C swap of `boards/m5stack-cardputer/board.yaml`, every key behaves as on `1b62114` (except Fn+Backspace in the prompts), hints still say Enter/Esc/R/S, no action menu ever appears. Not run.
    - [ ] **AC12** — both boards: one knob press / Enter opens exactly one screen (main menu, scan address). Not run.
    - Follow-ups: a hex-only vkbd layout (an SDK change, Q3); i2cscope in a T-Embed profile (Q6).
  - [~] **INPUT-03c — snake, tetris and `sdk/game` read intents** (`specs/SPEC-input-03c-games-wheel.md`, ADR 042 INPUT-03c amendment). `sdk/game` reads `<duneos/input.h>` and hands out one intent per call of its tick-or-input wait, the rest of a fast-spin batch on the next calls; what each intent means is pure code in `sdk/game/game_intents.c`, host-tested by `test_game_intents`. On the T-Embed the wheel moves the tetris piece (clockwise = right) or turns the snake relative to its heading (two fast notches = a U-turn over two steps), a press rotates (tetris) or pauses (snake), a ≥600 ms hold hard-drops on release (tetris), and the side key pauses, then quits from the pause screen. The CardPuter keeps every key, plus Enter = rotate (tetris) and Enter = pause (snake). The double-click latch is resolved by an app-set `alt_latch_off` in `duneos_input_state_t` (zero default, every other app unchanged; no topology or ABI bump). The `requires: {keyboard: true}` marker is dropped from both and the REQ-02 tests pin its absence; the stale gfx_demo comment in `profiles/t-embed-gfx/profile.yaml` is fixed. Code done; board runs open.
    Size delta vs `1b62114` (bytes, T-Embed build, `xtensa-esp32s3-elf-size -A`):

    | app | `.text` | `.rodata` | `.rodata.str1.1` | `.data` | `.bss` |
    | --- | --- | --- | --- | --- | --- |
    | snake | **+1880 — over the +1 KiB flag** | +168 | +112 | 0 | +208 |
    | tetris | **+2024 — over the +1 KiB flag** | +168 | +112 | 0 | +196 |

    `.text` is libinput + libinput_fd (≈1.1 KiB, as in INPUT-02/03a), the pure mapping and snake's turn queue, and libgame's pause screen and hint builders; tetris adds the hard drop. `.bss` is the `duneos_input_t` and the pending-intent batch now inside the file-scope `game_t` (legal: both declare `heap_size`, so they run spawned). `heap_size` is unchanged in both manifests: tetris' +196 B `.bss` fits the slack of its 20480 B pool next to the 14.4 KiB well canvas.
    - [ ] **AC10** — T-Embed (LEG-37). tetris: one notch = one column, clockwise = right; a short press rotates on release; two quick presses rotate twice; a ≥600 ms hold hard-drops on release; the side key pauses, then the press resumes and the side key quits; after game over the press restarts and the side key quits. snake: a clockwise notch turns right relative to the heading, counter-clockwise left; two fast notches make a U-turn over two steps; a press pauses and resumes; the side key pauses, then quits. Both: no keyboard marker in the launcher; no reboot, watchdog or stack-watchpoint report. Not run.
    - [ ] **AC11** — CardPuter: every binding of the base commit (`1b62114`), held Down soft-drop and the "any key" game-over text included; only Enter = rotate (tetris) and Enter = pause (snake) are new. Not run.
    - [ ] **AC12** — T-Embed regression: launcher, waves (double-click still toggles zoom/pan) and files behave as before — the latch opt-out did not leak. Not run.
- [~] **Board validation, both boards (LEG-37)**: criteria 18 and 19 of `specs/SPEC-input-portability.md` — rotary direction and one-notch-per-item on the T-Embed, launcher/waves/g_shell unchanged on the CardPuter, and the text entry presenting the vkbd on one board and the line editor on the other. Encoder direction (A/B swap) is a hardware fact no host test can check. `wifi` is in the `t-embed-gfx` profile because it is the only app exercising the vkbd.
  **Partly closed 2026-11-12 on a t-embed**: the carousel renders and the rotary
  navigates it — but at the **inert 4-count ratio** (MAGIC-02's include was
  missing, so the board.yaml `2` never reached the HAL; corrected in PR #21).
  One-item-per-notch at 2 is now wired, and slow rotation was confirmed
  one-item-per-notch on hardware 2026-12-07; fast rotation is ENC-01 (§4quater).
  Still owed: direction sign checked deliberately rather than incidentally, the
  CardPuter side unchanged, and the text entry on both boards. Long-press has no
  bench coverage yet — the T-Embed is the first board to declare `intent_long:`
  (knob hold = MENU, INPUT-02), so its board run below is the integration test.
  - **If the rotary skips or loses steps, suspect contact bounce before `counts_per_step`.** Unfiltered bounce puts spurious counts across the ±8 limit between watch events — each becomes a phantom detent — and `translate_rel`'s reversal-discard then drops real steps too. The PCNT glitch filter that answers it shipped as MAGIC-03 (§4quater): `encoder.glitch_filter_ns` → `pcnt_unit_set_glitch_filter` in `hal_encoder.c`, 5000 ns on the T-Embed, hardware-confirmed 2026-12-07. The GPIO fallback backend has no hardware filter.
  - **`counts_per_step` is in detents, and 1 is correct.** The arch HAL already divides (`hal_encoder.c` watches ±`DETENT_COUNTS`=4 and clears the counter). Raising it makes navigation **slower**, never faster.
- [x] **PO call — settled 2026-11-13**: the spec's criterion 1 and the first `ui_wave` pan/zoom assignment together inverted waves' arrows on the CardPuter, against criterion 18's "unchanged". The PO kept the CardPuter: `ui_wave_intent` now maps PREV/NEXT→zoom and ALT→pan (the topology makes UP/DOWN the primary pair), and a **double-click of VALIDATE** toggles an ALT latch in `libinput` so the T-Embed wheel pans too. See ADR 042 and the five double-click tests in `tests/host/test_input_intent.c`.
- [ ] **Follow-up — one place should own the detent ratio.** `hal_encoder.c:28` `#define DETENT_COUNTS 4` sits in arch code no board can override, upstream of and multiplicative with the SDK's `counts_per_step`, so the YAML parameter can only ever divide further: a board whose detent is genuinely 2 raw counts **cannot be expressed at all**. The two backends (PCNT and the GPIO fallback) agree at 4 by coincidence of two independently hardcoded constants, not by design — which defeats this cycle's own goal of one declaration per hardware fact. Make it board-declared (`board.yaml` → bspgen → arch HAL) so one place owns the whole ratio. Spec under-specification, found in verification round 1; deliberately not fixed here.

---

### Phase 24.9 — Kernel-side driver self-registration (ADR 015 Pattern 1) ✅

Eliminates the hardcoded `#ifdef CONFIG_DUNEOS_DRV_*` + `extern void drv_*_register(void)` in `vfs_dev.c`. The Linux `module_init` pattern, **achieved through GCC constructors rather than an ELF section** (dodging ESP-IDF v6 linker friction).

**Status 2026-05-21: shipped.** Solution C (constructor-based) chosen after the custom ELF-section solution hit ESP-IDF v6's `--orphan-handling=error` (custom sections create a gap between `.flash.appdesc` and `.flash.rodata` that `esp_app_format` rejects).

- [x] **`kernel/duneos_kernel/include/duneos/driver_init.h` header**: a `DUNEOS_DRIVER_REGISTER(prio, fn)` macro emitting a GCC constructor `__attribute__((constructor(101)))`. At runtime the constructor calls `_duneos_driver_record(prio, fn, name)`, which appends to a static list. Constructor execution priority 101 guarantees we run after `esp_libc_init` (klog/malloc already OK).
- [x] **Registry in `vfs_dev.c`**: `s_registry[DUNEOS_MAX_REGISTERED_DRIVERS=32]`, `_duneos_driver_record()` (simple append, single-threaded at constructor time), `duneos_drivers_run_init()` which insertion-sorts by priority then calls each init.
- [x] **`vfs_dev.c` simplified**: the extern `#ifdef` block and the call `#ifdef` block replaced by a single `duneos_drivers_run_init()`. ~50 lines removed, ~30 added (registry + iterator). USB MSC/CDC stay manual (different init phase — `drv_usb_preinit` runs BEFORE the mount, from `vfs.c`).
- [x] **CMakeLists.txt — `WHOLE_ARCHIVE`**: added to `idf_component_register`. Without it, the `.o` files of drivers with no external reference (the `register` fn is no longer called by `vfs_dev.c`) would be skipped from the static archive. No perceptible binary overhead (the drivers were all already linked through the externs).
- [x] **13 drivers migrated**: `drv_null`/`uart`/`klog` (prio 5), `drv_gpio` (prio 2 — provides gpiochip0), `drv_i2c`/`spi` (prio 1 — bus controllers), `drv_battery_adc_simple`/`input`/`fb_st7789`/`raw80211` (prio 5), `drv_gpiochip_sx1509`/`pcf8574`/`mcp23017` (prio 8 — bus consumers). Each one: `#include <duneos/driver_init.h>` + one `DUNEOS_DRIVER_REGISTER(prio, drv_X_register);` line at the end of the file.
- [x] **Smoke test**: `dbt flash kernel --build-only` OK on the CardPuter AND the T-Embed (both Kconfig configurations). `dbt buildall` → 29/29 OK.

> **What it changes concretely**: adding a new kernel driver = create `drv_newchip.c`, add 1 `DUNEOS_DRIVER_REGISTER(prio, drv_newchip_register);` line at the end of the file, 1 Kconfig entry, 1 CMakeLists line. **Zero `vfs_dev.c` change**. Adding a driver now matches the Linux `module_init` UX. Before: 4 files to touch, including 2 sites in vfs_dev.c.

> **Why constructors rather than an ELF section?** ESP-IDF v6's `--orphan-handling=error` + the `esp_app_format` check make custom ELF sections non-trivial without a dedicated linker fragment (poorly documented for v6). GCC constructors go into `.init_array`, a section ESP-IDF knows about, with zero friction. Bonus: portable across arch/toolchain (future RP2040, STM32).

---

> ### 2026 sprint — over, and no longer a rule
>
> The 2026 launch sprint froze Phases 26-29 until 2026-08-31. **That freeze has
> lapsed and nothing in this roadmap is frozen any more.** The dedicated sprint note is deleted; what it
> held that was not recorded elsewhere is salvaged into Phase 25.6 below.
>
> What the sprint left behind, and why the roadmap still shows its shape: it absorbed Phase 24.7 and a
> minimum-viable Phase 25, and it is where `i2cscope`, the games, the launcher and the per-app icon
> model ([ADR 023](docs/adr/023-app-icon-assets.md) — `icon:` is a name, the `.dr` lives in
> `/share/icons`, not in the `.dap`) came from. **Phase 25.6 is that work**, and it is the only place
> the sprint still matters.

---

### Phase 25 — dbt system (image recipes & verification)

A Yocto without Yocto's complexity. The central concept is the **profile**: a YAML file in `profiles/<name>/profile.yaml` declaring board + apps_flash + init_flash + apps_sd + init_sd. A repo has many profiles (as it has many boards and many apps). The user chooses which one through `dbt system use <name>` or a per-command `--profile` flag.

**Sub-phases**:

- [x] **25.1 — Foundation** (shipped 2026-05-21)
  - `profiles/<name>/profile.yaml` schema (name, board, description, apps_flash, init_flash, apps_sd, init_sd)
  - `tools/dbt/capability_map.py`: `DUNEOS_PERM_*` ↔ `CONFIG_DUNEOS_DRV_*` table (parsed from `boards/<board>/sdkconfig.board`)
  - `tools/dbt/system.py`: parser + active-profile resolver + check/build/flash logic
  - `dbt system list`: lists the available profiles, marks the active one
  - `dbt system use <name>`: writes `.duneos_profile` (gitignored) + aligns `.duneos_board`
  - `dbt system check [--profile X]`: validates app references + init_flash/sd coherence + warnings on perms vs kernel CONFIG
  - `dbt system build [--profile X]`: compiles only the profile's apps (apps_flash + apps_sd, deduplicated)
  - `dbt system flash [--profile X]`: stages only apps_flash + renders init_flash → flashes the sysbin (reuses `cmd_flashimg` with the profile attached)
  - `dbt system deploy <sd> [--profile X]`: copies apps_sd to the SD card (reuses `deploy_single`)
  - 4 example profiles delivered: `cardputer-default`, `cardputer-recovery`, `t-embed-default`, `t-embed-recovery`
- [x] **25.2 — TUI refactor** (shipped 2026-05-21)
  - `ProfilePickScreen`: profile selector (similar to BoardPickScreen), Enter writes `.duneos_profile` + aligns `.duneos_board`
  - `ProfileEditorScreen`: two-column editor with flash/SD side by side, `←→` navigation between columns, `↑↓` cursor, `Space` cycles (□/☑/☑+init), `R` cycles the restart policy, `S` saves → `profiles/<active>/profile.yaml`
  - Round-trip YAML serialisation (`yaml.safe_dump` block style, key order preserved)
  - Menu reorganised into sections: Image composition (profile edit/pick/check) / Flash device (kernel/sysbin/monitor) / SD / Build / Legacy / Settings
  - 3 new `DbtApp` handlers: `_run_profile_edit`, `_run_profile_pick`, `_run_system_check` (captures check_profile's stdout to display it in the RichLog)
  - The legacy `InitCfgScreen` (boards/<board>/init.yaml) is **kept** for boards without a profile — labelled "Init Config (board legacy)"
- [x] **25.3 — Polish** (shipped 2026-05-22)
  - `dbt system size`: reports kernel + sysbin + SD with `[████░░] X KB / Y KB (pp%)` bars. Parses `boards/<board>/partitions.csv` for `factory` (kernel) and `sysbin` (flash). Lists the top-5 apps by size for the flash image and for /sd. Non-zero exit when an overflow is detected.
  - `dbt system diff <other>`: compares the active profile against another, reads `apps_flash`/`apps_sd`/`init_flash`/`init_sd`, shows +/- per section; flags differing boards as a warning.
  - `system.py`: helpers `parse_partition_sizes(board)`, `app_elf_size(name)`, `kernel_image_size()`, `compute_image_sizes(profile)`, `_fmt_kb`, `_bar`, `report_sizes`, `report_diff`.
  - TUI editor: each column's border title becomes a live progress bar `[██░░░░░░] 157.7/1024 KB 15%`. Updated on every cycle. `✗ OVERFLOW` status when the `sysbin` partition is exceeded. The SD column shows count + total (informational, since SD card storage is dynamic).
  - TUI editor: an orange `⚠` indicator in front of every app whose perms mismatch the kernel CONFIG (reads `sdkconfig.board` once at load). Each app's size shown in an `N.N KB` column.
- [x] **25.5 — Standard config + image format** (shipped 2026-05-22)
  - The `/etc/<app>/config.yaml` convention is the DuneOS standard. The libdune helper `duneos_config_path(app_name, buf, sz)` returns the canonical path. `boards/<board>/etc/` is the source of truth; `dbt flashimg` copies it verbatim to `/etc/` in the LittleFS sysbin (skipping `.example`/`.template`). `.gitignore` targets the sensitive files (wifi credentials); a documented `config.yaml.example` stays committed for the schema.
  - `.dr` raster format (Dune Raster): an 8-byte header `{ magic=0xD12E, w, h, fmt=0 (RGB565 LE) }` + raw pixels. `sdk/image/libimage.c` loads the file into a malloc → a buffer ready for `gfx_blit()`. No external dependency; PNG decoding stays in the backlog (`libimage_png`).
  - Converter `dbt img convert <input.png> <output.dr> [--resize WxH] [--background R,G,B]` — lazy Pillow import (a clear error if absent, no effect on the daily build).
  - `wifi_daemon` migration: reads `/etc/wifi_daemon/config.yaml` (`:` or `=` separator), with a `/sd/wifi.conf` fallback for the transition.
  - `splash` migration: if `/etc/splash/config.yaml` contains `logo: /sd/etc/splash/logo.dr`, blit the logo centred (libimage), otherwise procedural dune art. The CardPuter tracks `boards/m5stack-cardputer/etc/splash/logo.png`; `dbt system deploy` converts it to `/sd/etc/splash/logo.dr` (aspect-preserving, downscaled to the panel); flash holds no logo (ASSETS-01). No `.dr` is tracked, and the root `duneos_logo.png` it was once said to derive from is gone (LEG-13).
  - Backlog: `libimage_png` (a full PNG decoder when the need arises — picopng or the ESP-IDF jpeg_decoder), writable state, now `/data/<app>/` (DATA-01).
- [x] **25.4 — Branding + sequenced boot** (shipped 2026-05-22)
  - Kernel: an `after:` field in `init.yaml` (`duneos_service_desc_t.after`), an exit observer in `supervisor.c` (`duneos_supervisor_set_exit_observer`), `duneos_init_run()` orchestrating immediate vs deferred launch with a pending-queue mutex. Refuses dependencies on `restart: always` services (warns but launches anyway). `main.c` delegates to `duneos_init_run`.
  - `apps/user/splash`: a one-shot libgfx STREAM mode — desert gradient + dune silhouette + centred "DuneOS" wordmark, ~1.5 s then exit. The CardPuter `init.yaml` launches `splash` then defers `kb_iomatrix` through `after: splash` (a demo).
  - `duneos.yaml`: the `icon:` field is recognised (string ≤ 64 chars), with parse validation and a warning on unknown keys (typo guard). Embedded as-is in the JSON manifest; no ABI bump (consumed by the future launcher).
  - `dbt` TUI: a `SplashScreen` with an ASCII "DuneOS" wordmark + desert tagline, 1 s at startup, dismissable by any key. Can be suppressed through `DUNEOS_TUI_NO_SPLASH=1` (CI).

- [ ] **25.7 — Headless board shell (`dbt shell run`)** (owner, 2026-12-14)
  - `dbt shell run "<cmd>" [--board-port …] [--timeout S]`: sends one command to the board's shell and prints its output, then exits with a status. It is not interactive. `dbt monitor` stays the interactive console.
  - Port handling is shared with `dbt flash` (DBT-FLASH-01/02 resolver): DuneOS CDC on the CardPuter and, since USB-04, on the T-Embed, an ACM number that changes on every reboot, and refusal when two boards make the target ambiguous.
  - Known board quirks are handled inside dbt and not in each caller's script: a board on USB-Serial-JTAG (none today; the T-Embed left it with USB-04) resets when its port is opened, so dbt waits for the prompt; and the end of a command's output is detected by a sentinel echo.
  - Why: every board campaign (board runs 1–4) drove the shells through an ad-hoc pyserial script. The goal is that the owner and the headless agents test a board with dbt alone.

---

### Phase 25.6 — Demo apps + launcher icons 🟡 IN PROGRESS

**Why**: the demo needs a visual identity (launcher icons) and apps showing that DuneOS is a real OS. `i2cscope` is delivered (✅, 2026-06-06 — scan/xfer/sniff/scenarios, `/dev/logic0`, libsmbus). What remains is the identity + the remaining apps.

**Recommended order** (from the strongest lever to the weakest): **icons → file explorer → games**. Icons are a multiplier (every app added afterwards inherits them, and the launcher is the demo's front door) and they freeze an architectural decision; the explorer is the best "real OS" showcase (VFS, the flash root + /sd, side-loading); the games are the fun cherry on top, the weakest lever.

- [x] **i2cscope** — the I²C Swiss army knife (scan / xfer / Pulseable VCD sniff / SD scenarios). Modular structure (1 file per screen) = the reference layout for multi-screen apps.
- [x] **Per-app icons (ADR 023, freedesktop model)** — standard size **32×32 RGB565**. Delivered. **The shared theme dir is `/share/icons`, not `/flash/share/icons`** — the flash filesystem is the root (`vfs.c:33`):
  - [x] `dbt build`: build-time conversion of `icon.png` → `build/icon.dr` (`build_app_icon`, non-fatal if Pillow is absent). The developer drops in a PNG, that's all. (2026-06-06)
  - [x] `dbt`: icon install — prefers a hand-authored `apps/<app>/icon.dr`, falls back to the build-time `build/icon.dr`, under the manifest's `icon:` name. It was staged into the sysbin as `/share/icons/<icon-name>.dr`; since ASSETS-01 `dbt system deploy` writes it to `/sd/share/icons/` instead (`flashimg.stage_sd_assets`). `deploy.py` copies the `.dr` next to the `.dap` on the SD card.
  - [x] launcher: name→file resolution in `sdk/ui/ui_carousel.c` — (1) a `.dr` adjacent to the `.dap` (the side-loaded case), (2) `/share/icons/<icon-name>.dr` by manifest name, (3) `/share/icons/application.dr` as the generic fallback. ASSETS-01 (milestone item 6) added the SD step: each of (2) and (3) tries `/sd/share/icons/` before flash. Carousel UI delivered.
  - [x] a generic fallback shipped in the image — superseded by ICONS-02: `icons.render_flash_icons` renders `assets/icons/application.svg` into `/share/icons/dune/<size>/application.dr` (the only icon flash holds); the 48 px PNG pipeline (`_install_default_icons`, `build_app_icon`) is removed.
- [ ] **Responsive views (ADR 024)** — the demo runs on the CardPuter **and** the T-Embed without changing the apps. The layout derives from `ui_size()` / `board.info` (`width`/`height`), never from hardcoded pixels. Launcher: icon size derived (48 px focus, scaled previews). ✅; audit/fix of the rest (the `i2cscope` value column at `x=150`, review of `g_shell`/`gfx_demo`/`splash`). ⏳
- [ ] **Graphical file explorer**: tree navigation of the flash root + `/sd` (`opendir`/`readdir`/`stat`), libui `list` + `textview`, hexview for binaries / textview for text, `.dap` launching (loader/launcher tie-in). Reuses the i2cscope modular pattern.
- [ ] **Games**: `snake` + `tetris` (libgfx STREAM + input), `lua` REPL. The weakest architectural lever — demo fun, doable at any time.

#### Salvaged from the 2026 sprint note (deleted 2026-09-06)

That file's only content not recorded elsewhere was its **"In-flight polish (2026-06)" queue** — an
ordered work list whose sequencing rationale existed nowhere else: *each item reuses the foundation
laid by the ones above, and **no item adds an always-on daemon**, because RAM is the binding
constraint on the CardPuter* ([ADR 025](docs/adr/025-app-concurrency-ram-limited.md)). That rule
outlives the sprint and is why the WiFi app is on-demand rather than a boot service. Checked
against the tree today:

- [x] **Boot OOM / frugal WiFi buffers** — `sdkconfig.defaults`, [ADR 030](docs/adr/030-wifi-frugal-memory.md).
- [x] **Ambient state** — `/tmp/state/*`, `kernel/duneos_kernel/include/duneos/ambient.h`, [ADR 027](docs/adr/027-ambient-system-state.md).
- [x] **Status bar widget** — `sdk/ui/ui_statusbar.c`.
- [x] **Modifier lock (Fn/Shift/Opt)** — latched in `apps/system/kb_iomatrix/kb_iomatrix.c`, published to `/tmp/state/kbd`.
- [x] **`wifi` config app** — `apps/user/wifi/`, on-demand join, credentials in `/data/wifi/known.yaml` seeded from `/etc/wifi/known.yaml`. (The sprint note said `/flash/etc/wifi/known.yaml`; both halves of that path were wrong.)
- [ ] **`edit` — a minimalist nano-style text editor.** **The one item with no other record anywhere.** No app, no ADR, no spec, no backlog entry: it existed only in the deleted file. Explicitly independent of the five above, which is why it was listed as a good standalone milestone. Kept here rather than dropped — deleting it would have lost the idea silently.
- [x] **`waves` partial rendering** — `gfx_canvas_new`/`_present` in `sdk/display/include/duneos/gfx.h`, [ADR 028](docs/adr/028-offscreen-canvas-partial-rendering.md).

Nothing else from that file survived scrutiny. Its icon design (a `.duneos_icon` ELF section plus
`iconconv.py`) is **superseded** by [ADR 023](docs/adr/023-app-icon-assets.md), which put the `.dr`
in `/share/icons` and kept it out of the `.dap`; its Lua choice is superseded by
[ADR 035](docs/adr/035-micropython-app.md); its two risk rows (the 64 KiB gfx back-buffer, the
captured-app exit killing the shell) became Phases 24.10 and 24.9.5 and CLAUDE.md lessons; the rest
was submission logistics — pitch text, video arc, prize targets — with no engineering content.

> **These last three checkboxes are stale and were not re-scored here, deliberately.** `apps/user/`
> contains `files`, `launcher`, `snake` and `tetris` today, so the explorer and the games clearly
> exist in some form — but "the directory exists" is not the same claim as "the item is closed", and
> this roadmap's own rule (§4, Phase 24 debt) forbids marking `[x]` on anything short of closure.
> Whoever built them should say so. The scripting item drifted too: no `lua` app exists, while
> [ADR 035](docs/adr/035-micropython-app.md) picks MicroPython.

---

## 4bis. Kernel runs from flash, not PSRAM — HIGH PRIORITY, measured (2026-11-13)

Measured on the LilyGO T-Embed CC1101: an app load took **~4.0 s** from the
splash leaving to the launcher's first frame. The cause is not the SD read (a
separate, deeper issue, in `docs/backlog.md`) but **where the kernel executes**.

`tools/duneos-bspgen.py` emits, for every `psram_type: opi` board,
`CONFIG_SPIRAM_FETCH_INSTRUCTIONS=y` + `CONFIG_SPIRAM_RODATA=y`, copying the
kernel's code and rodata into OPI PSRAM (80 MHz) at boot — markedly slower than
the flash instruction cache. The T-Embed's flash is DIO, so these are **not
required** (they matter only when an OPI flash and an OPI PSRAM contend for the
one MSPI). bspgen set them blindly. Turning them off cut the same load to
**~1.16 s — 3.5x faster**, board booting and drawing normally.

- [x] **PSRAM-01 — DONE.** `psram_kernel_exec: flash | psram` (OPI only, default
  psram so no board changes silently); bspgen emits the two `CONFIG_SPIRAM_*`
  from it, the key is validated and tested (17 cases), the T-Embed opts into
  flash. esp32s3-devkitc untouched. Runtime already proven on hardware (1.16s).
  Original plan:
  blanket OPI default (that is the bug). A board declares it (e.g.
  `psram: { kernel_exec: flash | psram }`); bspgen emits the two `CONFIG_SPIRAM_*`
  only for `psram`, and the key joins `KNOWN_BOARD_KEYS`. The default must not
  silently change **esp32s3-devkitc** (also OPI PSRAM, untested here): either
  keep today's behaviour as default and set the T-Embed to `flash`, or confirm
  devkitc's flash is DIO/QIO first and default `flash` for all. Gotcha: an
  sdkconfig change needs the root `sdkconfig` cleared before the rebuild. Size S,
  already proven on hardware — only the generator wiring and the board
  declaration remain.

## 4ter. Semantic duplication — HIGH PRIORITY (2026-11-11)

The same hardware, wire format or algorithm implemented **twice by different
code**, under different names, in different trees. The 2026-09 legacy audit did
not see this class: its lens was *textual* — it found LEG-18 (a verbatim copy of
a parser) and LEG-20 (a byte-identical font) — and two implementations of one
controller with different APIs do not look alike textually.

Found 2026-11-11 while debugging a t-embed's display: the ST7789 is driven by
two separate code paths depending on board topology, and they had already
diverged. Full survey the same day.

**Why this sits above the legacy debt.** It is not cosmetic redundancy: each
pair is a place where a fix reaches only half the repo. The ELF hardening of
LEG-01/34/41 — two host suites and a fuzzer — protected `elf_parse.c` only,
while `libappmeta.c` read the same untrusted files from `/sd` with none of
those bounds and not one test. DUP-01 closed that one by making the two sides
one compile unit; DUP-02 did the same for the ST7789 command layer, and DUP-04 gave bspgen and boardgen one Python source: no pair still holds.

| # | Pair | Duplicated | Diverged | Exercised | Size | Status |
| --- | --- | --- | --- | --- | --- | --- |
| DUP-01 | `kernel/duneos_loader/src/elf_parse.c` ↔ `sdk/app/libappmeta.c` | ELF32 parse + `.duneos_manifest` | yes — SDK side had no bounds, no tests | one only | M | **DELIVERED (host, build and QEMU gates), CardPuter pass open** — the one reader now lives at `lib/elf/elf_parse.c`, [specs/SPEC-dup-01-elf-parse-dedup.md](specs/SPEC-dup-01-elf-parse-dedup.md) |
| DUP-02 | `kernel/.../display/st7789_hw.c` ↔ `sdk/display/libst7789.c` | ST7789 init + windowing, RGB565 byte-swap | yes — init order, `RAMCTRL` | one board each | M | **DELIVERED (host and build gates), board runs open** — one command layer at `lib/st7789/st7789_seq.c` (T-Embed sequence retained, `RAMCTRL` now also on the CardPuter), [specs/SPEC-dup-02-st7789-shared-layer.md](specs/SPEC-dup-02-st7789-shared-layer.md) |
| DUP-03 | `arch/xtensa_esp32/arch.cmake` ↔ `arch/xtensa_esp32s3/arch.cmake` | guarded HAL list + `REQUIRES` | yes — stated in the file itself | one copy never compiled | S | DELIVERED — [specs/SPEC-dup-10-small-duplication-sweep.md](specs/SPEC-dup-10-small-duplication-sweep.md) |
| DUP-04 | `tools/duneos-bspgen.py` ↔ `tools/dbt/boardgen.py` | 15 `DUNEOS_*` macros, MADCTL table, `/dev/spi-N` index | yes — `HAS_SD` source (`has_sd` vs `sd_card`), legacy `spi_host` for `DISPLAY_DEV_INDEX`, `FREQ_HZ`/`BL_PIN` defaults, `MADCTL` `int()` cast | both | M | DELIVERED — one module, `tools/dbt/board_facts.py`; [specs/SPEC-dup-04-board-macros-dedup.md](specs/SPEC-dup-04-board-macros-dedup.md) |
| DUP-05 | `apps/user/wifi/wifi.c` ↔ `apps/system/bin/iw/iw.c` | *writing* `known.yaml` | yes — overflow handling | both | S | **DELIVERED (host and build gates), board run open** — one writer, `known_yaml_serialize`/`known_yaml_save`/`known_yaml_store_save` in `sdk/net/known_yaml.c`; [specs/SPEC-dup-05-known-yaml-writer.md](specs/SPEC-dup-05-known-yaml-writer.md) |
| DUP-06 | `ambient.h` ↔ `boardgen.py` ↔ `bin/battery.c` | `/tmp/battery` path and blob format | no | all three | XS | DELIVERED — [specs/SPEC-dup-10-small-duplication-sweep.md](specs/SPEC-dup-10-small-duplication-sweep.md) |
| DUP-07 | `shell_cmds.c sh_globmatch` ↔ `bin/find/find.c globmatch` | glob matcher | no — identical | both | XS | **DONE** (board run 2026-12-14, main `fc8c2e7`) — [specs/SPEC-dup-10-small-duplication-sweep.md](specs/SPEC-dup-10-small-duplication-sweep.md) |
| DUP-08 | `sdk/sensor/libbq27220.c` ↔ `sdk/i2c/smbus.c` | 16-bit SMBus register read | no | one only | XS | **DONE** (board run 2026-12-14, main `fc8c2e7`) — [specs/SPEC-dup-10-small-duplication-sweep.md](specs/SPEC-dup-10-small-duplication-sweep.md). The same hand-built `I2C_RDWR` pattern remains in `libbq25896.c` and `bqinfo.c` |
| DUP-09 | `abi.h` ↔ `tools/dbt/capability_map.py` | permission bitmask (ABI) | no | no cross-check test | XS | DELIVERED — [specs/SPEC-dup-10-small-duplication-sweep.md](specs/SPEC-dup-10-small-duplication-sweep.md) |

`sdk/net/known_yaml.c` had `parse`/`read`/`load` but no writer, which forced
DUP-05. It now owns the writer too: the file is built whole first (`-ENOSPC` or
`-EINVAL` leave the existing list untouched), values that would not survive the
parser's trim are quoted, and a short write or failed `close` is `-EIO`. A
git-index gate in `test_gates_cover.py` fails if a second `.c` file emits the
entry format.

**DUP-01, delivered 2026-11-14.** The reader moved to a neutral `lib/elf/`
compiled in place by both sides ([ADR 043](docs/adr/043-shared-pure-units.md));
`appmeta_read()` now goes through `duneos_elf_image_open()` and the field-offset
table, `rd16`/`rd32`, `read_name` and the batching fast path are gone. The dedup
ADDED the one check only the SDK side had (`e_shentsize`), with its own reject
enumerator and corpus case (24 cases now). `tests/host/test_appmeta` compiles
the shipped `libappmeta.c` against the shipped `elf_parse.c` and recorded 15
failures against the pre-change file. `dbt` gained a `$ROOT/` source prefix so
an app can name a unit under `lib/`.

Criteria 1-15 and 17 are green and were run, independently twice: host suites,
32 M fuzz runs, 709 pytest, `dbt flash kernel --build-only` with 0 warnings
(criterion 11; the moved unit's `git diff -M` is rename-pure plus the one added
`e_shentsize` check, and `objdump` gives byte-identical frames, so the loader's
documented 96 B / 672 B figures are unchanged by measurement), `buildall` 60/60
(criterion 12), `dbt qemu` exit 0 with `qemu_smoke` + `qemu_calloc` PASS
(criterion 15), and criterion 17's sweep over all 60 built `app.elf` plus all 22
`.dap` — field-for-field identical to the pre-change reader, ASan/UBSan clean.
Criterion 14's two figures: launcher code delta **+1100 B** (`.literal` +
`.text` + `.rodata.str1.1`, per object: old `libappmeta.o` 1294 B -> new
`libappmeta.o` 932 B + `elf_parse.o` 1462 B), inside the +2048 B budget; peak
transient heap **864 B** (max over the 60 ELFs: `e_shnum` 18, `shstrtab` 143 B,
manifest 428 B), leaving 7328 B in the 8 KiB pool, so the 2 KiB trigger is not
reached and `heap_size` is unchanged. **Open: criterion 16 only** — the
CardPuter launcher-grid before/after on real hardware.

**Not checked** by this survey, so not to be read as clean: USB (`drv_usb.c`,
`drv_usb_cdc.c`), Ethernet (`drv_eth.c` ↔ `hal_eth.c`/`hal_phy.c`),
`drv_raw80211.c`, `drv_wifi.c` against the userspace wifi ABI, the inside of
`sdk/ui/*` against `gfx.c`, `libdune/src/*` against the kernel VFS, `qemu.py`,
`tui.py`, `capabilities.py`, `kb_iomatrix.c` against `drv_input.c`, and the
`/tmp/state/wifi_scan` blob format.

## 4quater. No magic value in kernel or arch code — HIGH PRIORITY (2026-11-11)

*Opened at the Product Owner's explicit request during the input-portability
cycle, not by that cycle's spec. MAGIC-02 and MAGIC-03 come from it; MAGIC-01
and MAGIC-04 are separate findings parked here because they are the same class.*

**The ADR already exists, twice. What is missing is enforcement.**

ADR 015 states the principle and names the symptom: *"the system pretends to be
configuration-driven but actually requires code edits at every level"*, and
promises that adding a display becomes *"one line in board.yaml … zero kernel
touch, zero app touch"*. ADR 018 goes further, mandates sizing tables from
`sizeof(descs)/sizeof(descs[0])` — *"no magic ceiling"* — and records that a
hardcoded value **contradicts ADR 015**.

Three violations were found in a single hardware session on 2026-11-11, and in
all three the ADR predated the code:

| Violation | Where | Effect |
| --- | --- | --- |
| Display geometry describing no real panel | `boards/lilygo-t-embed-cc1101/board.yaml` | 240x280 vs a 320x170 panel. Nothing contradicted it because no graphical app had ever run on that board. |
| A declared pin nothing drove | same, `pwr_enable_pin` under `lora:`/`rfid:` | bspgen kept the keys only so validation passed; no macro emitted, so the switched 3V3 rail (CC1101, LEDs, IR, speaker amp) stayed off; SD and display failed with it, most likely from the unpowered CC1101 loading the shared SPI2 lines. |
| A hardware constant in arch code | `arch/xtensa_esp32s3/hal/hal_encoder.c:28` `DETENT_COUNTS 4` | Imposes 4 counts per detent on every board of that architecture, upstream of and multiplicative with the board-declared divisor, so a board whose detent is 2 counts cannot be expressed at all. |

A further ADR restating the rule would change nothing: the rule was already there
and already written twice. **A check would.** bspgen owns the `DUNEOS_*` macro
vocabulary, so a pin number, a frequency, a count or a geometry literal in
`kernel/` or `arch/` that does not arrive through a generated macro is
detectable mechanically.

Owed, each its own cycle:

- **MAGIC-01** — **DONE.** `tools/dbt/magic.py` + `tools/dbt/tests/
  test_magic_literals.py`, carried by the existing pytest gate (no fifth pre-PR
  command). Three rules over the tracked content of `kernel/` and `arch/`: a
  `#define` whose name carries a hardware concept segment and whose value is a
  constant integer other than 0 or 1, unless one `DUNEOS_*` macro guarding it
  **repeats the quantity the literal carries, names every generator-known
  subsystem the literal names, and is not a presence flag** — four clauses,
  which together stop `#define SD_CS_PIN 10` hiding under
  `#if DUNEOS_HAS_SD`, under `#if DUNEOS_SD_CD_PIN >= 0` or under
  `#ifdef DUNEOS_DISPLAY_CS_PIN`. Requiring a single *shared* segment was not
  enough: nearly every generated pin macro carries `PIN`, so 9 of the 44 live
  guarded directives exempted every pin literal written inside them, including
  `#ifdef DUNEOS_HAVE_RECOVERY_PIN`, a presence flag. Two classes still pass,
  both declared and both pinned in `GUARD_PAIRS`: a sibling quantity on a
  subsystem the guard also names (`UART1_RTS_PIN` under
  `#ifdef DUNEOS_UART1_TX_PIN`), blind spot (f); and a *different device's*
  quantity whose device word no generator emits, which leaves the subsystem
  clause nothing to require (`TOUCH_RST_PIN` under
  `#if DUNEOS_DISPLAY_RST_PIN >= 0`, `LORA_TX_PIN`, `IMU_HOST`), blind spot (g)
  — sized exhaustively at 20 escaping combinations out of 75 guarded sites x 26
  realistic literals, where the round-2 rule was a universal key. A pin literal
  written into each of the 75 guarded sites the sweep enumerates is a test, and
  so is the neutering experiment: disabling `guard_exempts()` adds exactly 2
  findings to the whole tree, both `DETENT_COUNTS 4`, which is the evidence the
  conjunction is not over-tightened. Also: a `DUNEOS_*` guard on a macro no
  generator emits; and a translation unit reading a generated macro without
  reaching `board_config.h`. The vocabulary is harvested by *running* bspgen and
  boardgen over all 8 board YAMLs — 7 of the 26 guarded names are
  f-string-interpolated and a source grep reports them as unknown. The lexicon
  and its exclusion set partition that vocabulary's 142 segments exactly, in
  both directions: 56 concepts and 86 exclusions each carrying a reason, so a
  new bspgen macro whose segment is in neither reddens, and so does an exclusion
  nothing emits any more. Measured false-positive rate on the tree: 6
  candidates, all six waived with a reason in a pinned, self-expiring list (a
  waiver matching nothing reddens) — five genuine false positives (two register
  opcodes, two RAM buffer lengths, one driver-API default) and one real finding,
  MAGIC-05 below, since fixed (its waiver is gone).
  **Declared blind spots**, in the module docstring and tested: (a) a
  board-varying literal in an expression rather than a `#define` — 260 such
  literals, none defensibly separable from bit packing, protocol field widths
  and panel power-up delays; (b) a literal named only out of the 86 excluded
  segments, the measured extent of the hole rather than a `#define FOO 15`
  illustration, with the costliest exclusion (`GPIO`, five false positives)
  named as such; (c) an enum constant rather than a `#define`; (d) a body whose
  every literal is 0 or 1, `(1 << 0)` included; (e) a literal reached through
  another macro, since no expansion is performed; (f) a sibling literal inside
  the region guarded by its own subsystem's pin macro; (g) a literal whose
  device word no generator emits (`TOUCH`, `LORA`, `RADIO`, `IMU`, `OLED`,
  `TFT`, `KNOB`), which makes the subsystem clause vacuous — both per the guard
  rule above, and both measured rather than argued.
  `COUNT`, `NUM` and `N` were promoted out of the exclusion set after
  measurement — SPEC §1 sanctioned excluding `COUNT` as a capacity word, but
  bspgen emits `DUNEOS_BTN_GPIO_COUNT`, `DUNEOS_NUM_RAW_SPI_BUSES` and
  `DUNEOS_INPUT_N_{AXES,KEYS}` as board-varying integers and all three cost zero
  false positives. `MAX` (31) and `SIZE` (5) stay out, which is what §1 was
  about.
- **MAGIC-05** — **DELIVERED (host and build gates), board run open** (2026-12-14: battery reading 4192 mV vs 3864 mV earlier, needs a multimeter to judge) ([spec](specs/SPEC-magic-05-adc-calibrated-mv.md)), raised by MAGIC-01's first
  run. `drv_battery_adc_simple.c` had `ADC_FULL_SCALE_MV 3100`, a linear
  full-scale valid only at 12 dB that skipped the per-chip eFuse calibration.
  Fixed: the HAL returns calibrated pin millivolts (`duneos_hal_adc_read_mv`,
  ESP-IDF ADC calibration, curve fitting on the S3), the driver multiplies by
  `vdiv_factor`, and the conversion math lives in `battery_math.c`, covered by
  `tests/host/test_battery_adc.c`. Calibration unavailable means the read fails
  with `-ENOTSUP` (no fallback table); a failed read now fails the ioctl instead
  of reporting 0 mV. The waiver is removed from `tools/dbt/magic.py`
  (`WAIVER_COUNT` 14). Open: the LEG-37 CardPuter run (three boots, `battery`
  within ±50 mV of a multimeter on battery and on USB).
- **MAGIC-02** — **DONE: wired 2026-11-13 (PR #21), confirmed on hardware
  2026-12-07** (PO session on the t-embed, main 827530d: slow rotation, one
  detent = one item, no phantom step); ENC-01's H5 re-confirms it on the fixed
  HAL.
  `DETENT_COUNTS` is board-declared: `encoder.counts_per_detent` →
  `DUNEOS_ENCODER_COUNTS_PER_DETENT` → both the PCNT backend (`hal_encoder.c`)
  and the polling fallback (`hal_encoder_fallback.c`), which had been two
  independent literals reading 4. The t-embed declares **2**, default stays 4.
  **Correction:** the 2026-11-12 "DONE, confirmed working at 2 on hardware"
  claim was wrong — neither TU `#include`d `board_config.h`, so the macro was
  undefined and both silently fell back to 4. The feature was inert; the knob
  ran at 4 the whole time. PR #21 added the include to both (caught by a ship-pr
  regressions reviewer). The one-notch-per-item feel at 2 was confirmed on
  hardware on 2026-12-07 (above).
- **MAGIC-03** — **DONE, confirmed on hardware 2026-12-07** (same session as
  MAGIC-02: no phantom detent at slow rotation; ENC-01's H5 re-confirms it).
  `encoder.glitch_filter_ns`
  (optional) → `DUNEOS_ENCODER_GLITCH_FILTER_NS`, fed to
  `pcnt_unit_set_glitch_filter` in the PCNT HAL (best-effort, `#ifdef`-guarded;
  a board that says nothing keeps today's behaviour). Validated to the PCNT
  window (1..12000 ns) and tested. The T-Embed declares 5000 ns, its known-good
  firmware's value. PCNT-only; the GPIO fallback has no hardware filter. The
  bounce-rejection effect itself is invisible to host tests; the on-device
  confirmation is the 2026-12-07 session.
- **MAGIC-04** — **DONE.** `MAX_APPS 32` capped the carousel silently. The scan
  now keeps counting past the cap, sets a flag, logs a `DLOGW` once, and shows a
  trailing `+` on the status-bar count when the list is truncated. The cap value
  is unchanged — it is now visible, not silent.
- [~] **ENC-01** — **code and host suite done, hardware runs open**
  ([spec](specs/SPEC-enc-01-encoder-fast-rotation.md)). Fast rotation on the
  t-embed jumped several items and sometimes moved against the knob. Root cause:
  the PCNT callback called `pcnt_unit_clear_count()` wherever the ISR found the
  counter — past the watch point under fast motion, or mid-bounce — so zero
  stopped sitting on a detent rest and the spring back into the detent crossed
  the opposite watch point: one mechanism, overshoot and reversal both. The ±4
  limit wrap only lost counts (sign comes from the configured threshold); the
  5000 ns glitch filter is >300x below edge spacing at fast rotation. Fixed by
  `kernel/duneos_kernel/src/drivers/input/enc_decode.c`: a pure unit fed the
  accumulated count (`accum_count`), whose reference moves only by whole
  detents, remainder kept; the counter is cleared only at open. Both backends
  use it. `tests/host/test_enc_decode.c` models the old clear-on-reach rule and
  asserts it emits the reverse step on a flick-and-settle while the unit does
  not. The S3 PCNT has five comparators, all armed (±D, 0, ±2D limits), which
  is why the limits could not widen: every multiple of D in the hardware range
  must raise an event. The fallback's alias limit (one transition per 2 ms
  poll) is documented, not changed.
  **ENC-02 folded in** (PO): `drv_input_push_event` called `xSemaphoreGive`
  and the task-form select notify from the PCNT ISR; it now takes the
  `FromISR`/`_isr` path with `portYIELD_FROM_ISR` when `xPortInIsrContext()`,
  and daemon callers keep the task path. Since `drv_input.c` is linked on the
  CardPuter, a CardPuter boot with keyboard navigation and g_shell typing is
  owed before merge.
  **Hardware (to record):** H0 baseline on 827530d — reversal vs carousel wrap;
  H1-H8 on the fix; the CardPuter boot. Raw events were observed through a
  temporary E-level per-delta klog trace (usb_shell cannot run on this board),
  not merged. Once SAFE-01 lands, H2/H3 are re-run with `input` over
  jtag_shell and recorded here; this entry stays `[~]` until then.
- [~] **ENC-02** — **method delivered, hardware runs open**
  ([spec](specs/SPEC-enc-02-encoder-ccw-loss-and-stray-reversals.md)). Not the
  ISR-safe push folded into ENC-01 above, which is unrelated. After ENC-01 the
  T-Embed still showed short fast CCW flicks and stray reversed steps (PO
  session 2026-12-11, `input` over jtag_shell, R = 24, D = 2):

  | Symptom | Gesture can explain? |
  | --- | --- |
  | Fast CCW 18-20 vs 24 (H3) | Yes: a CCW flick can cover less than a turn |
  | Slow CCW 22, slow CW 23+/1− (H1) | Yes: clicks counted by feel |
  | Reversal at motion start or direction change (H1 `++-+`, H4 `--+…`) | Yes: back-off or regrip |
  | `-+-+` at a fast CCW start (H3 run 3) | Weakly |
  | One `−` after 17 `+` mid-leg (H4 run 2) | No: the only firmware-only datum |
  | H4 net ≠ 0 ending on the mark | No, but not proof of decode loss: every H4 window is exactly 80 lines, a ring-overflow ceiling candidate |
  | H2 run 5, 25 lines | Yes: overshoot by one click |

  **Branch taken: method only — no firmware cause reproduced on host.**
  `enc_decode.c` is untouched; `hal_encoder.c` only gains the diagnostic.
  Candidates:
  1. Input ring drops the newest event when full — *needs hardware* (P3).
     Real code behaviour (`drv_input.c:71`, no counter before ENC-02); it
     cannot explain an 18-event H3 window.
  2. PCNT backend leaves the encoder pins without pull-ups — *needs hardware*.
     `pcnt_new_channel` touches no pull, the fallback sets pull-ups, `board.yaml`
     declares none, and no schematic in the repo says whether GPIO4/5 have
     external ones. The trace reports the internal pull-up and idle level of
     both pins.
  3. Level pin bouncing across the other pin's edge — *reproduced on host as a
     pin-level mechanism, not as a firmware cause*
     (`tests/host/test_enc_replay.c` `case_level_bounce`). Pins reading
     10→00→01→11 instead of 10→11 leave the counter 4 counts short; at D = 2
     the ENC-01 path emits 23 forward + 1 back over a 24-detent turn, exactly
     H1 slow CW and the shape of H4 run 2. But the PCNT model counts that trace
     edge for edge (the replay checks the Gray lift), and the identical pin
     trace comes from a genuine motion, half a step forward then 1.5 back, so
     no decode can reject one without misreporting the other — the reversal
     AC2(e) keeps. The levers are electrical (`glitch_filter_ns`, pulls), both
     out of ENC-02's scope. P1 decides whether it happens.
  4. IDF accumulation races (`pulse_cnt.c:1029-1036`, DIG-683 compensation) —
     *needs hardware*: a raw delta short by a multiple of 4. Candidate 3 also
     loses multiples of 4, so a short raw delta alone does not separate them.
  5. `enc_decode` — *ruled out* (`enc_decode.c:13-16`: truncating division, the
     reference moves by whole detents, no direction branch); `case_mirror`
     replays 1000 random traces and their A/B mirrors and gets the exact
     negation event by event.
  6. Edge/level action table — *ruled out* (`hal_encoder.c:26-32` against
     `:138-157`); the replay's Gray-lift check fails if channel B's level
     actions are swapped.
  7. 5000 ns glitch filter losing edges — *ruled out* for edge loss
     (`hal_encoder.c:126-128`; edges ~2 ms apart in a fast flick). Open only
     if the S3 filters the level path differently, which the repo cannot settle.

  **Diagnostic.** `CONFIG_DUNEOS_ENCODER_TRACE` (Kconfig, default n; enable
  with `idf.py menuconfig` or `CONFIG_DUNEOS_ENCODER_TRACE=y` appended to
  `sdkconfig`, then rebuild). Each time the knob rests 1.5 s, klog gets
  `window raw=… emitted=… D=… drops=… idle A=… B=… pullup A=… B=…`; read it
  with `klog`. A correct path gives raw = ±turns·R·D, emitted = raw/D, drops =
  0 and `input` lines = emitted.
  **Hardware (to record here, trace on, a mark on the knob):** P1 — five fast
  CW then five fast CCW flicks, each mark to mark, one window each (let go 2 s
  between flicks): raw, emitted, drops, `input` lines; pass = raw ±R·D,
  emitted raw/D, drops 0, lines = emitted. R is re-derived as raw/D over a slow
  mark-to-mark turn. P2 — H5's ten slow detents each way and one slow turn
  each way, same four numbers, same pass. P3 — H4 (2 fast CW + 2 fast CCW
  ending on the mark, ×3): pass = raw net 0; emitted, drops and lines settle
  whether the 80-line ceiling was ring overflow. P4 — per window: raw off →
  hardware counting (candidates 2/3/4/7); raw right, emitted off → decode;
  emitted right, fewer lines → delivery (candidate 1); all match → the
  original symptom was the gesture. `drv_input.c` changed (a drop counter,
  under the switch only, which needs the encoder driver the CardPuter lacks, so
  its object code is unchanged): AC10 still owes, because the file changed, a
  CardPuter boot with keyboard navigation and g_shell typing post-merge (LEG-37).
## 4quinquies. The manifest cannot say "not launchable" (2026-11-12)

- [x] **LAUNCH-01 — DONE (core); all-dir scan is the follow-on.** The manifest
  carries a `launchable` field (default true; false = boot asset / the
  launcher). builder embeds it, libappmeta reads it, the launcher drops
  `launchable: false`, and splash + launcher declare it — so scanning `/bin` no
  longer puts them on the home screen. What remains (unlocked by the flag, left
  for a hardware pass) is dropping the SD-first/flash-fallback ordering so the
  launcher scans every dir in the loader's own order. Original analysis:
  `appmeta_t` carries `name`, `icon` and `has_display`, and the launcher's only
  membership test is `has_display`. So `splash`, a boot animation, and the
  launcher itself are both valid carousel entries: staging them in `/bin`
  put them on the home screen, and selecting "launcher" chains the launcher
  into a second launcher. Worked around in PR #19 by scanning the SD app dirs
  first and flash only when they are empty. Two costs of that workaround, both
  accepted knowingly: a flash-only board still lists both, and the fallback is
  all-or-nothing, so a single display-capable `.dap` on the card hides every
  flash-staged app (reachable today on `t-embed-gfx`, whose GUI apps all live
  in flash). Merging the two sources instead would re-open the defect above,
  which is why the workaround stands.
  **The fix is a manifest field** (`launchable: false`, default true), read by
  `appmeta_read` and honoured by any menu. Four files: `tools/dbt/builder.py`'s
  manifest emission, `sdk/app/include/duneos/appmeta.h`, `sdk/app/libappmeta.c`,
  and `apps/user/splash/duneos.yaml`. Then the launcher can scan every dir in
  the loader's own order, which is what it wanted to do in the first place.

## 4sexies. Settings app — hardware-aware, read-only first (2026-12-08)

`specs/SPEC-settings-01-settings-app.md`. Every panel reads a runtime source, never a
compiled-in board fact (ADR 024), and a panel whose source is absent is hidden — a missing
ambient file means the service is not running, not that the board lacks the hardware.
Order (PO, 2026-12-08): 02 → 03 → 04 → 06 → 05 → 07 → 08.

- [~] **SETTINGS-01 — app shell + every panel needing no new interface.** `apps/user/settings/`:
  About (board, ABI from the API table, app version, uptime), Memory, Display (read-only,
  `/board.info`), Storage (each mount; `/sd` only with a card), Battery (`/tmp/battery`),
  Network (`/tmp/state/wifi`, known count, "Open Wi-Fi" hands off to `wifi.dap`, ADR 031),
  Input (topology + `duneos_input_intent_label`), Time (UTC or "not set"), Restart (confirmed).
  The pure half (`settings_model.c`) is host-tested by `tests/host/test_settings_model.c`.
  Ships in `t-embed-gfx` (flash) and `cardputer-full` (SD). Code and host tests done;
  board runs open.
  Sizes, `xtensa-esp32s3-elf-size -A`, bytes (`.text` already holds `.literal` after `ld -r`;
  `.rodata` is `.rodata` + `.rodata.str1.1`), measured against `wifi.dap` built from the same tree:

  | board | app | `.text`+`.literal` | `.rodata` | `.data` | `.bss` |
  | --- | --- | --- | --- | --- | --- |
  | lilygo-t-embed-cc1101 | settings | 14202 | 2132 | 0 | 60 |
  | lilygo-t-embed-cc1101 | wifi | 14210 | 1980 | 0 | 3588 |
  | m5stack-cardputer | settings | 14694 | 2159 | 0 | 60 |
  | m5stack-cardputer | wifi | 14702 | 2007 | 0 | 3588 |

  The 8 B of `.text` headroom on both boards is why the known-network count reuses
  `sdk/net/known_yaml.c` and stops there: another hand-rolled reader of that file is what
  the shared parser was written to end.
  - [ ] **AC9** — CardPuter: Up/Down, Enter opens, Esc back then exit; every panel reachable,
    Display width 240 / height 135, Input "keyboard: yes"; no clipped line — a 32-character
    SSID takes the rows under its key, split at the 29-column row. Not run.
  - [ ] **AC10** — T-Embed: one row per detent, press opens, side key back, hold on Network
    opens the action menu; Display 320×170; Input "keyboard: no"; no clipped line. Not run.
  - [ ] **AC11** — no SD → no `/sd` row; no `/tmp/battery` → no Battery; no `wifi.dap` and
    no `/tmp/state/wifi` → no Network. Not run.
  - [ ] **AC12** — CardPuter: "Open Wi-Fi" chains to `wifi.dap`, exiting wifi relaunches
    Settings. Not run. The watch is depth-1, so the launcher that opened Settings is no
    longer armed once Settings hands off; Settings, back with `restart: always`, hands off
    to `launcher.dap` on exit rather than restarting itself (`leave()`, kept by the PO).
    Its side effects, to check on the board: (a) the launcher comes back with
    `restart: no`, and the watch stays armed launcher→settings; (b) with no `launcher.dap`
    installed, exiting Settings restarts it in a loop; (c) run from a shell with
    `restart: always`, it starts a second launcher. The real fix is a deeper ADR 031
    return path.
  - [ ] **AC13** — both boards: Restart asks first (VALIDATE confirms, BACK cancels). Not run.
  - [ ] **AC14** — CardPuter: every panel opened then exit, no `alloc`/`ENOMEM` in `klog`,
    `free` back within 512 B. Not run.
  - [ ] **Follow-up — the `display` capability pulls `sdk/display/libst7789.c` into the
    T-Embed build with 3 warnings** (unused parameter `c`, unused `gpio_set_out` and
    `open_spi_dev`); every display app on that board shows them, `wifi.dap` included.
- [~] **SETTINGS-02 — persisted preferences + system theme**
  ([spec](specs/SPEC-settings-02-persisted-preferences-theme.md),
  [ADR 054](docs/adr/054-persisted-system-preferences.md)). `duneos_pref_get/set` in libdune
  over `duneos_data_path()` (DATA-01), a `/data/settings/` prefs file, and a fallback when
  `/data` is absent; the `theme` key is the system-wide theme. Prerequisite of 04, 07, 08.
  Code and host gates done; board runs open (§6 "Pending board runs").
  Sizes, bytes, summed from the ELF section headers of the built `app.elf` (`.text*` +
  `.literal*`, `.rodata*`, `.data*`, `.bss*`; the size tool is not available to the cycle), same
  convention as SETTINGS-01 (SETTINGS-01's `.text` ceiling is retired for Settings, spec Q4;
  `.bss` stays at most 1024 B: Settings is 64 B on both boards). `dbt buildall` (symcheck
  included) passed on the T-Embed with no warning. `dbt system build --board m5stack-cardputer`
  refuses unless `.duneos_board` already names that board, so the CardPuter figures come from
  `build_single()` driven in-process with the CardPuter's `board.yaml` (same compiler, flags and
  generated `_board.h` as the board's own build; no warning), then `buildall` rebuilt the T-Embed.
  The Verifier built every app for the CardPuter that way: 69 built, 11 skipped for a missing
  capability, 0 failed, 0 warnings, symcheck included.

  | board | app | `.text`+`.literal` | `.rodata` | `.data` | `.bss` |
  | --- | --- | --- | --- | --- | --- |
  | lilygo-t-embed-cc1101 | settings | 17990 | 3134 | 0 | 64 |
  | lilygo-t-embed-cc1101 | launcher | 19664 | 3360 | 0 | 11872 |
  | m5stack-cardputer | settings | 18734 | 3173 | 0 | 64 |
  | m5stack-cardputer | launcher | 20408 | 3399 | 0 | 11872 |

- [~] **SETTINGS-03 — `board.info` grows up.** `/board.info` gains `version:` and
  `sd_slot`, `battery`, `wifi`, `backlight` (`true`/`false`) on every board, display-less
  ones included; the kernel stays the writer. bspgen emits always-defined
  `DUNEOS_HAS_BATTERY/WIFI/BACKLIGHT` beside `DUNEOS_HAS_SD`; `board_info.h` is a pure,
  always-inline formatter (`tests/host/test_board_info.c`, `tools/dbt/tests/test_board_info_facts.py`).
  Settings 0.2.0: About `kernel`, Memory `PSRAM`, Display `backlight`; Battery, Network and
  `/sd` tell "no hardware" (hidden) from "service off" / "no card". Code and host tests
  done; the SETTINGS-01 `.text` bound is replaced by "growth <= 1024 B over the SETTINGS-01
  figures, `.bss` <= 1024 B".
  Sizes, `xtensa-esp32s3-elf-size -A`, bytes, lilygo-t-embed-cc1101, old and new built with
  the same toolchain (the SETTINGS-01 figures above were taken with another one):

  | app | `.text`+`.literal` | `.rodata` | `.data` | `.bss` |
  | --- | --- | --- | --- | --- |
  | settings 0.1.0 (`main`) | 15838 | 2185 | 0 | 60 |
  | settings 0.2.0 | 16342 | 2295 | 0 | 60 |

  Growth 504 B of `.text` over `main` built with the current toolchain, but +2140 B over
  the spec's literal 14202 B baseline (16342 B vs 14202 B): the re-baselined figure is kept
  because the earlier figures came from another toolchain. This departs from the spec's
  literal Q9 bound (<= 1024 B over 14202 B) and **awaits product-owner sign-off**. The
  CardPuter sizes were not taken: the cycle may not change `.duneos_board` (environment
  limit).

  LEG-37, `write_board_info` stack frame (`entry a1, N` via objdump of `vfs.c.obj`,
  lilygo-t-embed-cc1101): `main` 864 B, plus a 32 B `write_board_info_chunk` on the write
  path (896 B to `write()`, 864 B to `snprintf`); this change 864 B with the formatter and
  the emit callback inlined (`always_inline`), no extra layer: 864 B on both paths, no
  growth. The first version of the formatter had measured +96 B on the display-less path
  and +32/+128 B on display boards (separate `put`/`display_block`/format frames); it was
  flattened into the header for that reason. The display-less (`kincony-A16`/CardPuter)
  frame was not re-measured here: it needs the board built.
  - [ ] **Board run (a)** — CardPuter and T-Embed: `cat /board.info` shows `version: 0.5.0`
    and the four keys (CardPuter 1/1/1/1, T-Embed 1/1/1/1), and Settings → About shows the
    kernel version. Not run.
  - [ ] **Board run (b)** — CardPuter, `battery_daemon` stopped: Battery shows "service
    off"; no SD card: Storage shows `/sd` "no card". Not run.
  - [ ] **kernel build** — `dbt flash kernel --build-only` passes on lilygo-t-embed-cc1101
    with no warning. The CardPuter build is pending.
  - [ ] **Q9 sign-off** — product owner accepts the re-baselined `.text` bound (16342 B on
    the T-Embed, +504 B over `main`, +2140 B over the spec's literal 14202 B). Pending.
  - [ ] **LEG-37, `kincony-A16`** — the display-less boot path now writes more keys
    through the 128 B buffer; the board run is pending (§6 "Pending board runs").
- [ ] **SETTINGS-04 — backlight brightness.** Kernel LEDC on `bl_pin`, a board.yaml PWM /
  polarity key, an ioctl, boot re-apply from SETTINGS-02 prefs. LEG-37: run on both boards.
  Needs 02.
- [ ] **SETTINGS-05 — SD eject / format / card info / remount**, refusing while fds are open
  and never freeing a shared SPI bus (the T-Embed's SD owns SPI2's init).
- [~] **SETTINGS-06 — time.** `settimeofday` export (`DUNEOS_PERM_TIME`, ABI 6), SNTP in
  `wifi_daemon` (`sdk/net/sntp.c`, [ADR 053](docs/adr/053-wall-clock-sntp-in-userspace.md)):
  delivered, board runs open on both boards (LEG-37).
  - [ ] timezone pref read by `ui_statusbar` + Settings → Time picker — needs SETTINGS-02.
- [ ] **SETTINGS-07 — input prefs** (encoder invert, `long_ms`) in `libinput`. Needs 02.
- [ ] **SETTINGS-08 — wallpaper**, streamed by the launcher. Needs 02.
- Sleep / screen timeout is PWR-01..03 in the Finished Xtensa product milestone (§6). Not before a phase that does not exist yet: audio
  volume (6bis.3), status LED (a driver phase).

## 5. Technical debt — the 2026-09 legacy audit

**This section speaks a different language from the phases above and below it.** A phase is a
decision about what DuneOS becomes. A **LEG finding** is an observation about what the repository
already is and should not be. Nothing is promoted from one vocabulary to the other: a finding that
gets fixed stays a finding with a `DONE` status, and a phase never absorbs one.

### Where these findings come from

Produced by `/legacy-audit` on 2026-09-02, revised 2026-09-03, 2026-09-05 and **2026-09-06**
(this merge). **Complete sweep, not sampled**: the four families `hygiene`, `portability`,
`quality`, `safety-net` across **396 tracked files**. **24 raw findings, 24 confirmed by adversarial
validation, 0 rejected.** No `critical` finding: no committed secrets, no tracked build artefacts,
no observed data loss. Priority criterion chosen at arbitration: **risk first**.

**38 IDs total = 24 audit findings + 3 enablers + 11 found by building, running and reviewing.**
LEG-25/26/27 are enablers decided at arbitration. LEG-28/29/30 are defects the Milestone 0 bench
found while being built, fixed in the same PR. LEG-31/32/33 are findings from the same work, specced
but not executed. LEG-34/35 came out of the LEG-26 corpus. LEG-36/37/38 came from flashing hardware
and from reading two pull requests. **None of the last fourteen came from the sweep** — they came
from running the thing the sweep asked for, which is the point of the paragraph below. Knowing which
kind a finding is changes how much you trust its severity, so provenance is stated per finding and
not averaged away.

Execution order is carried by milestone order, then table order, then "Remaining execution order" at
the end of this section, which overrides table order where the two disagree.

### Why a Milestone 0 before any hardening

The maintainer has no hardware on hand. The most severe findings in this audit (LEG-01 to LEG-03)
sit on the application loading path: hardening `elf_validate()` without being able to run
`flash → scan → load .dap` end to end amounts to **fixing blind**, on code where a regression makes
the system entirely unusable. The safety net therefore comes before the hardening.

This test bench is achievable with no hardware and without emulating a single peripheral:

- Espressif's `qemu-xtensa` supports `esp32` and `esp32s3`, and `qemu-riscv32` supports `esp32c3`
  (ESP-IDF v6.0.1 `tools.json`, version `esp_develop_9.2.2_20250817`).
- `idf.py qemu` ships with IDF v6.0.1 (`tools/idf_py_actions/qemu_ext.py`): it produces
  `qemu_flash.bin` + `qemu_efuse.bin`, exposes serial on `socket:5555` and GDB on `3333`.
- DuneOS mounts its LittleFS `sysbin` filesystem **first** and scans `/bin` before the SD card, and
  `dbt system flash` already builds that image with embedded apps. **The end-to-end `.dap` path is
  therefore testable under QEMU with no emulated peripheral.**
- `tests/host/Makefile` already exists with three tests and the CI job `Run host unit tests`
  already runs them: the host bench is grafted onto it, not created from scratch.

**Deliberately narrow bench scope:** QEMU covers **boot and the loader via the flash filesystem
only**. Zero emulated peripherals, no emulated SD card (SDMMC/SPI-SD support in QEMU S3 is
unconfirmed and stays out of scope), no display or keyboard mock. **Peripheral mocks belong to the
Linux simulator of ADR 007 (Phase 26), not to QEMU** — this boundary is deliberate and must not be
crossed along the way.

Relevant targets: `m5stack-cardputer` and `esp32s3-devkitc` (Xtensa); `esp32c3-devkitc` as a RISC-V
bonus. The repository contains no non-S3 `esp32` board.

### Milestone 0 — Test bench (prerequisite for all hardening)

The structural decision behind this milestone — **a minimal QEMU bench before hardening, peripheral
mocks deferred to the Phase 26 Linux simulator** — is recorded in
[ADR 039](docs/adr/039-qemu-test-bench.md), **Accepted** (2026-09-05, once SPEC-leg-27/28/29/30
shipped the bench it describes); it fixes the shape LEG-27 implements (QEMU targets are ordinary
boards declaring only what QEMU models, driven from dbt through `plugin.run_qemu()`) and it carries
its own supersession — step two, booting the shipping CardPuter configuration under emulation, can
**not** be done by putting `qemu: true` on a real board's `board.yaml`, because that flag now
selects an exec write path that is wrong on silicon (`docs/adr/039:43`, and the Consequences bullet
"The `qemu:` key constrains step two" at `:49`).

The hard blocker came first: `kernel/duneos_loader/src/loader.c` (1720 lines) includes
`freertos/FreeRTOS.h`, `freertos/task.h`, `freertos/semphr.h`, `esp_heap_caps.h`, `esp_rom_sys.h`,
`soc/soc.h`, plus `duneos/supervisor.h`, `duneos/api.h`, `duneos/klog.h`, `duneos/shellpipe.h` and
`cJSON.h`. Nothing in it compiled on the host as it stood.

| ID | Finding | Severity | Size | Depends on | Spec | Status |
|---|---|---|---|---|---|---|
| LEG-25 | ELF parser/validator not extractable: `loader.c` is coupled to FreeRTOS, the IDF heap and the supervisor | enabler | L | — | [specs/SPEC-leg-25-extract-elf-parser-host.md](specs/SPEC-leg-25-extract-elf-parser-host.md) | DONE (`8f1d3e6`) |
| LEG-05 | `duneos_loader_load()` 272 lines (not the 229 the audit recorded — it had grown), 10 steps, 6 resources on a single `out` label | minor | M | LEG-25 | [specs/SPEC-leg-05-split-loader-load.md](specs/SPEC-leg-05-split-loader-load.md) | **DONE** — 76 lines, a flat sequence of named `static` steps with all state in a `load_state_t` and one `load_release()`. Behaviour identity verified at the object level (all string literals identical, 85 klog messages unchanged, call-site counts equal, every rc mapping preserved). **Designed against frame size, not readability**, because this is the LEG-37 path: `duneos_loader_load` keeps its 160 B frame and the four deepest-framed callees (`duneos_elf_image_open` 96 B, `extract_manifest` 64 B, `load_sections` 80 B, `apply_relocations` 112 B) are still called directly from it — nothing was pushed behind a step helper. Measured on hardware across three boots, which report **free** space: 924/860/844 B free. `main_task`'s real stack is 5120 B, not the board's 4608 B Kconfig value (`ESP_TASK_MAIN_STACK` adds the 512 B `TASK_EXTRA_STACK_SIZE` of this picolibc build), so the peaks are 4196/4260/4276 B of 5120 B. The worst boot leaves 844 B raw, **784 B after the 60 B watchpoint — the same 784 B it started from**: the worst-case margin is unchanged, not improved. `main_task` also gained its first instrumentation — total and peak published to `/tmp/state/stack` (ADR 027) and shown by `free`, deliberately not a `duneos_meminfo_t` field, which would write past an already-compiled app's buffer. The header stack ledger carried a false claim in each of its first four versions; correcting the fourth is what uncovered **LEG-41** |
| LEG-26 | No tests and no malformed-ELF corpus for the validation path | enabler | M | LEG-25 | [specs/SPEC-leg-26-host-harness-elf-corpus.md](specs/SPEC-leg-26-host-harness-elf-corpus.md) | **DONE** — `tests/host/elf_corpus.c` + `test_elf_validate.c` + `fuzz_elf_validate.c`, run by CI (`ci.yml:14-15` host suites, `ci.yml:55-89` the libFuzzer job) |
| LEG-27 | No way to run `flash → scan → load .dap` without hardware | enabler | M | — | [specs/SPEC-leg-27-smoke-qemu-s3.md](specs/SPEC-leg-27-smoke-qemu-s3.md) | DONE (PR #4, `1d8a14d`) |
| LEG-28 | `esp_adc` linked unconditionally: its `.init_array` constructor busy-waits forever under `qemu-xtensa` on a board with no ADC | major | S | LEG-27 | [specs/SPEC-leg-28-adc-linked-unconditionally.md](specs/SPEC-leg-28-adc-linked-unconditionally.md) | DONE (PR #4, `1d8a14d`) |
| LEG-29 | Loader's exec path unreachable under QEMU (IRAM/DRAM alias) | major | M | LEG-27 | [specs/SPEC-leg-29-qemu-iram-dram-alias.md](specs/SPEC-leg-29-qemu-iram-dram-alias.md) | DONE (PR #4, `1d8a14d`) |
| LEG-30 | `esp32s3-qemu-psram` exhausts the external-memory vaddr window and cannot find `sysbin` | major | M | LEG-27 | [specs/SPEC-leg-30-qemu-psram-vaddr-exhaustion.md](specs/SPEC-leg-30-qemu-psram-vaddr-exhaustion.md) | DONE (PR #4, `1d8a14d`) |

LEG-25, LEG-26 and LEG-27 are not audit findings: they are **enablers** decided at arbitration.
LEG-27 is independent of the other three and could run in parallel.

LEG-28, LEG-29 and LEG-30 are not audit findings either: they are **blockers discovered by LEG-27's
bench during its own construction**, and were fixed in the same pull request that delivered it.
They are recorded here rather than in a milestone of their own because they exist only as
consequences of Milestone 0, and because they are the evidence for the paragraph below.

#### What the bench cost and what it found

The bench was argued for on the grounds that hardening blind is not hardening. It paid for itself
before it was finished. Building it surfaced **five real defects**, each of which would have
mis-attributed a later failure:

1. **`esp_adc`'s constructor** — `WHOLE_ARCHIVE` force-linked an ADC HAL no board asked for, and
   its `.init_array` calibration busy-waited forever under `qemu-xtensa` (LEG-28).
2. **IRAM/DRAM alias** — the loader's exec path was unreachable under emulation (LEG-29).
3. **`fd 1` routing** — console output not reaching the expected descriptor, fixed in PR #4.
4. **PSRAM vaddr exhaustion** — the external-memory window filled and `sysbin` could not be found
   on `esp32s3-qemu-psram` (LEG-30).
5. **`.duneos_board` race** — concurrent board resolution during the build, fixed in PR #4.

Three further findings came out of the same work and are now closed:
**LEG-31**, **LEG-32** and **LEG-33** (Milestones 2 and 3). None of the eight was visible to the
static audit that produced this roadmap; all eight came from running the system. **That is the
argument for Milestone 0, and it is now an observation rather than a prediction.**

### Milestone 1 — ELF loader robustness

The loader parses ELF files coming from a removable SD card, that is, from an untrusted source.
Three findings described the same defect class: indices and offsets read from the file used without
bounds checking. `duneos_loader_scan()` walks this path for **every file encountered**, so a single
file dropped on the SD card triggers it, without launching an app. **The three are now fixed
(SPEC-leg-01, `Status: APPROVED`), each guard verified at its site.**

| ID | Finding | Severity | Size | Depends on | Spec | Status |
|---|---|---|---|---|---|---|
| LEG-01 | `e_shstrndx` unbounded before indexing `shdrs` | major | XS | LEG-26 | [specs/SPEC-leg-01-harden-elf-validation.md](specs/SPEC-leg-01-harden-elf-validation.md) | **DONE** — `elf_parse.c:36` `if (hdr->e_shstrndx >= hdr->e_shnum) return -EINVAL` (`DUNEOS_ELF_REJ_SHSTRNDX`) |
| LEG-02 | `sh_link` unbounded before indexing `shdrs` | major | XS | LEG-01, LEG-26 | same spec | **DONE** — bounded once at parse time (`elf_parse.c:138-145`, only for the section types that actually index with it) and again at the site that indexes (`loader.c:1292-1297`, guard deliberately duplicated where the index is used). The link's TARGET TYPE is bounded alongside it since SPEC-leg-34's verification (`elf_parse.c:147-154`, `loader.c:1305-1312`): an in-range index to a `SHT_NOBITS` section still carried an unbounded `sh_size` into `malloc()` |
| LEG-03 | `sh_name` / `st_name` offsets unbounded before `strcmp` | major | S | LEG-01, LEG-26 | same spec | **DONE** — `sh_name` at `elf_parse.c:131-137`, every string read through `duneos_elf_string()` at `elf_parse.c:243-248`, and all `st_name` bounded in one pass at `loader.c:1328-1336` before any of the three lookups |
| LEG-04 | `calloc` exposed to apps without `n * size` overflow detection | major | XS | — | [specs/SPEC-leg-04-calloc-overflow.md](specs/SPEC-leg-04-calloc-overflow.md) | **DONE** (PR #8) — `supervisor.c:1301` `if (__builtin_mul_overflow(n, size, &total)) return NULL;`, the same primitive `heap_caps_calloc_base()` uses, so the slot-heap and global-heap branches agree by construction. Guards both the `multi_heap_malloc` size and the `memset` length — the latter was the actual corruption vector. A zero product is deliberately not special-cased. Gated on both QEMU boards by `apps/user/qemu_calloc` |
| LEG-34 | No section extent check: `sh_offset + sh_size` may wrap past `UINT32_MAX` or run past EOF and is still read; `duneos_elf_io_t` carries no file size | major | S | LEG-26 | [specs/SPEC-leg-34-bound-section-extents.md](specs/SPEC-leg-34-bound-section-extents.md) | **DONE** — `duneos_elf_io_t` carries the image size; `elf_parse.c` `check_section_extents()` rejects `sh_offset > size` (`DUNEOS_ELF_REJ_SH_OFFSET`) then `sh_size > size - sh_offset` (`DUNEOS_ELF_REJ_SH_SIZE`), before any allocation, so the 2.4 GiB `malloc` the CI fuzzer found is unreachable through `duneos_elf_image_open()` — including through `shdrs[symtab->sh_link]`, whose target must now be an `SHT_STRTAB` (`DUNEOS_ELF_REJ_SH_LINK_TYPE`). `SHT_NOBITS` keeps the `sh_size` exemption only, and only when it is not the section name table (a `.bss` bigger than the object is well-formed); `SHT_NULL` gets no exemption, its `sh_size` being meaningless and zero in every object that reaches the check (`duneos_elf_validate()` already rejects the `e_shnum == 0` extended-numbering form that is the one convention giving `shdrs[0].sh_size` a meaning), pinned by corpus case `null_size_past_eof`; `load_sections()` caps every section against a single memory ceiling (`LOADER_MAX_SECTION_BYTES`) before the 4-byte round-up, which is `size_t` and wraps to 0 on a 32-bit target, and guards both pool accumulators against a sum that overflows `size_t` — 1024 sections at the 4 MiB PSRAM ceiling reach exactly 2^32 and would otherwise wrap to a NULL data pool |
| LEG-35 | A zero-size `.symtab` is not refused by the validator: `symcount = 0`, `malloc(0)`, and the image is rejected only later by an `app_main not found` message that names the wrong cause | minor | XS | LEG-26 | [specs/SPEC-symtab-01-empty-symtab.md](specs/SPEC-symtab-01-empty-symtab.md) | **DONE** — AC12 board run 2026-12-14 (main `fc8c2e7`): the device refuses an empty symtab with the right message. Code: `elf_parse.c` `check_section_table()` rejects a present `SHT_SYMTAB` whose `sh_entsize` is not `sizeof(elf32_sym_t)` (`DUNEOS_ELF_REJ_SYMTAB_ENTSIZE`) or whose `sh_size` is 0 or not a multiple of it (`DUNEOS_ELF_REJ_SYMTAB_SIZE`); corpus cases `symtab_size_zero`, `symtab_entsize_bad`, `symtab_size_not_multiple` |
| LEG-36 | `dbt flash sysbin` ignores the active profile and stages every built app (71 files, 1263 KiB) into a 1024 KiB partition, failing with a raw `LittleFSError -28` traceback; `dbt system flash` stages the same board's profile correctly (35 apps, 500 KiB per `dbt system size`). Two commands disagree on what belongs in the image, and the one that is wrong is the one whose name suggests it. Found by flashing a real CardPuter, not by any test. Aggravating detail: the failure surfaces as a Python traceback from inside the LittleFS binding although the staged size is known before a single byte is written and `dbt system size` already reports the correct figure — a one-line pre-flight would say "staging 1263 KiB > partition 1024 KiB" | major | S | — | [specs/SPEC-leg-36-40-dbt-verbs.md](specs/SPEC-leg-36-40-dbt-verbs.md) | **DONE** — `dbt flash sysbin` and `dbt flashimg` are deleted; both refuse by name and point at `dbt system flash`. `_stage()` takes a profile or raises, the partition size is read from `partitions.csv`, and a byte pre-flight plus a wrapped LittleFS write turn an overflow into one named error. The three profile-less boards got mechanical profiles from their `init.yaml` |
| LEG-37 | `main_task` runs the whole boot — LittleFS mount, SD mount, and the loader scan of every `.dap` — on the 3584 B ESP-IDF default stack, with no measured margin. Adding one call frame to the loader path overflowed it into the adjacent heap: TLSF free-list corruption and a watchdog reboot loop, never a clean stack-overflow report. Fixed by declaring a measured 4608 B (historical: raised to 5120 B by STACK-01 below) in `boards/m5stack-cardputer/board.yaml`, translated by bspgen (peak 3764 B on hardware, 784 B of usable margin after the watchpoint's 60 B), and by arming `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` project-wide (`sdkconfig.defaults:57`) so the next overflow reports itself. Covered by `tools/dbt/tests` | major | S | — | [specs/SPEC-leg-37-per-board-main-stack.md](specs/SPEC-leg-37-per-board-main-stack.md) | FIXED |
| STACK-01 | The 2026-12-13 board run measured the CardPuter's `main_task` below the 844 B floor LEG-05/LEG-41 held every change to: 828 / 812 / 796 / 764 / 748 / 732 B free, worst peak 4388 B of 5120 B. Fixed by raising `main_task_stack` in `boards/m5stack-cardputer/board.yaml` from 4608 to 5120 (5632 B real, 1244 B free at that peak, 1184 B after the watchpoint, +512 B of DRAM), and by `tools/dbt/tests/test_main_task_stack_floor.py`, which holds every declaring board to the floor. | major | S | LEG-37 | [specs/SPEC-stack-01-main-task-stack.md](specs/SPEC-stack-01-main-task-stack.md) | **DONE** — board run 2026-12-14 (main `fc8c2e7`): CardPuter boot-stack free 1260-1436 B over many boots (floor 844 B) |

**One detail of LEG-36 generalised past it and was fixed separately.** `flashimg.py` hardcoded `_SYSBIN_SIZE = 0x100000` — an unlinked duplicate of the partition table. It now reads the board's `sysbin` row through `system.parse_partition_sizes()` and refuses by name when there is none. `duneos-bspgen.py` keeps its own constant: it is the producer.

**LEG-37 was found the hard way, and it is the most important entry in this table.** Merging
LEG-25/27/28/29/01 bricked a working CardPuter into a reboot loop. Bisecting on hardware isolated
LEG-25 — the ELF parser extraction whose commit message says "extraction at constant behaviour" —
and a control build proved it was not a pre-existing bug: baseline clean, LEG-25 corrupt, same
board, same SD, same heap poisoning. The extraction added one struct local and one call frame on a
path that reaches `lfs_bd_crc`, and 3584 B left nothing to absorb it. The failure mode is what makes
it costly: no stack-overflow message, just a corrupted heap detected thousands of instructions
later, at a different place on each boot. `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` named it in one
run — that flag belongs in the diagnostic playbook.

**What no bench caught, and why.** ADR 039 bounds the QEMU bench to "the loader, the VFS and the
boot sequence, not the CardPuter": no display, no SD, no TinyUSB, and a different stack watermark.
The host corpus runs the parser with a host-sized stack. Both did exactly what they were specified
to do. What was missing is a rule, not a tool: **a change that alters what a physical board links or
how deep it recurses must be run on that board before it reaches `main`.** (Also recorded in
CLAUDE.md's Hard-Won Lessons, where every agent reads it.)

**LEG-34 and LEG-35 were found by the LEG-26 corpus, not by the audit sweep**, and were both
outside SPEC-leg-01's scope: that spec bounds indices and string offsets, while these two needed a
notion the pure unit did not have. LEG-34 is now fixed by SPEC-leg-34, which gave `duneos_elf_io_t`
the image size and bounded every section extent against it; its corpus case is green and its
`UNPLANNED` marker is gone. Its adversarial verification found two ways the same exemption stayed
reachable and both were closed in that spec's own change rather than deferred: an `SHT_SYMTAB`
whose `sh_link` named a `SHT_NOBITS` section handed the loader an unbounded `sh_size` to `malloc`
(the fuzzer's 2.4 GiB request through another field — corpus case `symtab_strtab_nobits`), and an
`SHF_ALLOC` `.bss` with `sh_size = 0xfffffffe` wrapped `(sh_size + 3) & ~3` to 0 in 32-bit `size_t`
and got a 4 GiB `memset` into a zero-sized placement — heap corruption, invisible on a 64-bit host,
now capped in `load_sections()` before the round-up. LEG-35 is code complete by SPEC-symtab-01, which
turned its corpus case green and deleted the last `UNPLANNED` marker; its board run (AC12) is open.

### Milestone 2 — Foundations: hygiene, licensing and build reproducibility

| ID | Finding | Severity | Size | Depends on | Spec | Status |
|---|---|---|---|---|---|---|
| LEG-06 | No LICENSE file on a public repository open to PRs | major | XS | — | [specs/SPEC-leg-pin-and-share-dependencies.md](specs/SPEC-leg-pin-and-share-dependencies.md) | DONE |
| LEG-07 | `.gitignore:15` (`*.lock`) hid `dependencies.lock`, which commit `6328583` had already dropped from the index — the audit's "tracked today" reading was wrong. Rule removed, lock re-tracked | major | XS | — | [specs/SPEC-leg-pin-and-share-dependencies.md](specs/SPEC-leg-pin-and-share-dependencies.md) | DONE |
| LEG-08 | The dbt pytest step could not prove it had run anything: no collection root, no count floor, no proof the job goes red. Delivered with LEG-38 | major | XS | — | [specs/SPEC-leg-38-08-gates-that-test-nothing.md](specs/SPEC-leg-38-08-gates-that-test-nothing.md) | DONE |
| LEG-09 | `_DEPS` (`tools/dbt.py:25`) and the four `pip install` lines in CI without version constraints. Pinned in `tools/constraints.txt`, wired in with `-c` at every site | major | S | — | [specs/SPEC-leg-pin-and-share-dependencies.md](specs/SPEC-leg-pin-and-share-dependencies.md) | DONE |
| LEG-10 | CI covered 3 boards of 8 and 1 profile of 10. The matrix is now derived from the tree by `tools/dbt/ci_matrix.py`: a board is built when `arch/<arch_dir>/arch.cmake` exists for its `cpu`. **6 boards and 8 profiles covered, 2 boards excluded by that derivation** — `esp32c3-devkitc` and `esp32p4-devkitm`, until `arch/riscv32/` gets an `arch.cmake` (LEG-24), at which point they enter CI with no workflow edit. No skip list | major | M | — | [specs/SPEC-leg-10-ci-matrix-derived.md](specs/SPEC-leg-10-ci-matrix-derived.md) | DONE |
| LEG-11 | `.devcontainer/` gitignored: development environment not shared. Now tracked and pinned to the CI ESP-IDF tag | minor | XS | — | [specs/SPEC-leg-pin-and-share-dependencies.md](specs/SPEC-leg-pin-and-share-dependencies.md) | DONE |
| LEG-12 | No `.gitattributes` despite `ci/factory.ps1` and Windows contributors. Root file added; the index held no CRLF, so nothing renormalised | minor | XS | — | [specs/SPEC-leg-pin-and-share-dependencies.md](specs/SPEC-leg-pin-and-share-dependencies.md) | DONE |
| LEG-13 | `duneos_logo.png` 1.5 MB tracked and referenced by nothing — the splash chain reads `boards/<board>/etc/splash/logo.png`. Deleted; a test now caps any tracked file at 256 KiB | minor | XS | — | [specs/SPEC-leg-pin-and-share-dependencies.md](specs/SPEC-leg-pin-and-share-dependencies.md) | DONE |
| LEG-14 | No CONTRIBUTING file and no "Contributing" section | minor | XS | — | [specs/SPEC-leg-pin-and-share-dependencies.md](specs/SPEC-leg-pin-and-share-dependencies.md) | DONE |
| LEG-15 | `file(GLOB)` over `arch.cmake` and over `firmware/blobs/*.dap` without `CONFIGURE_DEPENDS`. Both carry it now, guarded off in CMake script mode where it is a hard error | minor | XS | — | [specs/SPEC-leg-pin-and-share-dependencies.md](specs/SPEC-leg-pin-and-share-dependencies.md) | DONE |
| LEG-16 | 4 IDF components at `version: "*"` (lan87xx, ksz80xx, rtl8201, ip101). Bounded at the versions an esp32 resolution actually selects | minor | S | LEG-07 | [specs/SPEC-leg-pin-and-share-dependencies.md](specs/SPEC-leg-pin-and-share-dependencies.md) | DONE |
| LEG-31 | Latent compile break: `CONFIG_DUNEOS_DRV_I2C` means "an I2C section exists" but gates code that dereferences bus 0 by name — a board declaring `i2c: [{id: 1}]` does not build. `validate()` now refuses an `i2c:` list without `id: 0`, and `tools/dbt/tests/kernel_macros.py` derives, per board, every `DUNEOS_*` macro the enabled drivers reference and checks the generated header defines it — with the id-1 board as the negative control that must fail | major | S | — | [specs/SPEC-leg-31-32-33-board-config-correctness.md](specs/SPEC-leg-31-32-33-board-config-correctness.md) | DONE |
| LEG-32 | `CONFIG_DUNEOS_DRV_LOGIC=y` emitted for every board against a `default n` Kconfig. Now gated on a bare `logic:` key, declared by `m5stack-cardputer` alone; `CONFIG_DUNEOS_DRV_GPIO` became `default y` rather than the reverse, GPIO being platform and not peripheral. Verified on `esp32s3-qemu`: no logic object compiled, `drv_logic_register` absent from `duneos.map` | minor | M | — | [specs/SPEC-leg-31-32-33-board-config-correctness.md](specs/SPEC-leg-31-32-33-board-config-correctness.md) | DONE |
| LEG-38 | A test that reads a gitignored build artefact is green only on the machine that produced it — four recorded instances, the last three green having tested nothing. The root `conftest.py` now fails any test that opens one, ignore status coming from git | major | S | — | [specs/SPEC-leg-38-08-gates-that-test-nothing.md](specs/SPEC-leg-38-08-gates-that-test-nothing.md) | DONE |

LEG-31 and LEG-32 come from the Milestone 0 bench work, not from the audit sweep. Both are build
reproducibility, which is why they sit here rather than in Milestone 1.

LEG-31 was **latent** — no board instantiated it — so the observable behaviour is now the
rejection: bspgen refuses the board rather than the compiler refusing the kernel.

LEG-32 landed with `CONFIG_DUNEOS_DRV_GPIO` absorbed as agreed: emitted for every board, so
`default y`. The pinning test holds the unconditional set at `{NULL, UART, KLOG, GPIO}`.

### Milestone 3 — Remaining test safety net and documentation consistency

| ID | Finding | Severity | Size | Depends on | Spec | Status |
|---|---|---|---|---|---|---|
| LEG-17 | ADR 012 prescribed Greatest, a `dbt test` verb and `docs/testing.md`; the tree grew `tassert.h` and **68 suites** instead. ADR 041 supersedes it clause by clause, `dbt test` ships in `tools/dbt/testing.py`, `docs/testing.md` is written. LEG-39 closes with it: `pytest` is in `_DEPS`, so the venv dbt bootstraps can run the gate | major | M | — | [specs/SPEC-leg-17-18-19-21-tests-that-cover.md](specs/SPEC-leg-17-18-19-21-tests-that-cover.md) | DONE |
| LEG-18 | `test_known_yaml.c` compiled a copy of the wifi_daemon parser that had already diverged on the missing-file return the seed fallback branches on. One implementation now, `sdk/net/known_yaml.c`, compiled by the host suite; `iw` and `apps/user/wifi` link it too, which is how the empty-`ssid` bug surfaced — `iw` kept the entry and attached the following `psk:` to it, shifting every later one. **Validated on-board** on an m5stack-cardputer, 2026-09-13: the pre-existing `known.yaml` survived the sysbin flash and read back identical, `iw join` wrote a second entry with each `psk` on its own `ssid` and no shift, and `wifi_daemon` reread the file and reported `connected with SFR-ef60` (WPA2-PSK, channel 6) | major | S | — | [specs/SPEC-leg-17-18-19-21-tests-that-cover.md](specs/SPEC-leg-17-18-19-21-tests-that-cover.md) | DONE |
| LEG-19 | Untested pure logic. `tests/host/test_ld2450.c` covers both protocol worked examples, absent slots, bad header/tail and resync; `tools/dbt/tests/test_pure_logic.py` covers `validate_manifest`, `decode_perms` and `resolve` with their rejection paths | major | M | LEG-08 | [specs/SPEC-leg-17-18-19-21-tests-that-cover.md](specs/SPEC-leg-17-18-19-21-tests-that-cover.md) | DONE |
| LEG-20 | `font8x8.h` duplicated byte-for-byte between `apps/user/g_shell` and `sdk/display/include/duneos`; plus the stale `/flash/...` path sweep (LEG-20.5, LEG-20.6) | minor | XS | — | [specs/SPEC-leg-20-doc-coherence-batch.md](specs/SPEC-leg-20-doc-coherence-batch.md) | DONE — the `/flash` sweep (2026-12-13: ADR 005 body, ADRs 011/015/023/024/026/027/033/039, `docs/`, code comments, `main.c`'s autoboot comment) and the font duplication ([specs/SPEC-dup-10-small-duplication-sweep.md](specs/SPEC-dup-10-small-duplication-sweep.md)) |
| LEG-21 | No test command in CLAUDE.md or README. `CONTRIBUTING.md` is now the single copy of the four pre-PR gates; CLAUDE.md, README and `docs/testing.md` link to it and a test enforces the uniqueness | minor | XS | — | [specs/SPEC-leg-17-18-19-21-tests-that-cover.md](specs/SPEC-leg-17-18-19-21-tests-that-cover.md) | DONE |
| LEG-22 | The ADR count was announced as 17 against 41 actual. Both `README.md:23` and `CLAUDE.md` then said **42** (47 since PERM-01, 48 since PERM-02), the real count of `docs/adr/*.md` minus `README.md` | minor | XS | — | [specs/SPEC-leg-20-doc-coherence-batch.md](specs/SPEC-leg-20-doc-coherence-batch.md) | DONE |
| LEG-23 | No git tag across 213 commits, no VERSION and no CHANGELOG | minor | S | — | [specs/SPEC-release-01-version-and-dbt-release.md](specs/SPEC-release-01-version-and-dbt-release.md) | PARTIAL — version source (`DUNEOS_VERSION_STRING`) and `CHANGELOG.md` done; the first tag (`v0.5.0`) is pushed by the maintainer after RELEASE-02 merges |
| LEG-33 | REQUIRES over-declaration in `arch.cmake` / kernel `CMakeLists.txt`, plus the WiFi opt-out polarity in bspgen. `driver`, `esp_netif` and `esp_ringbuf` deleted — the `m5stack-cardputer` map holds the same 4741 symbols before and after; every surviving entry names a consumer by `file:line`. WiFi is opt-in, so `esp32p4-devkitm` stops claiming a radio it has no hardware for | minor | XS | — | [specs/SPEC-leg-31-32-33-board-config-correctness.md](specs/SPEC-leg-31-32-33-board-config-correctness.md) | DONE |
| LEG-40 | `dbt tui` exposes 13 actions and **no test action** (zero occurrences of qemu/pytest/test/fuzz in `tui.py`), though `_stream()` + `RichLog` already stream a `Popen` live. Blocked twice over: the TUI only shells to `dbt`, so it needs LEG-17's `dbt test`; and the QEMU gate is **unreachable without clobbering `.duneos_board`** — `dbt qemu` reads that file and refuses when `--board` differs (`qemu.py:925`), so exposing the action as-is ships a trap that breaks the developer's physical-board selection | minor | M | LEG-17 | [specs/SPEC-leg-36-40-dbt-verbs.md](specs/SPEC-leg-36-40-dbt-verbs.md) | **DONE** — `t` runs `dbt test`, `T` adds `--fuzz --qemu`, `x` cancels the child. ~~Second blocker~~: `testing._probe_qemu()` already reports the gate unavailable when `.duneos_board` names no QEMU board and never writes that file, so the TUI passes no `--board`. Exit 3 renders as "could not run", not as a failure |
| LEG-41 | **Unbounded cJSON recursion on the boot stack, driven by file content.** `loader.c:1124` parses each `.dap`'s embedded manifest with `cJSON_ParseWithLength()`; cJSON's `parse_value -> parse_object -> parse_value` descent is mutually recursive at **~64 B per nesting level** (measured by objdump: `parse_value` 32 B, `parse_object`/`parse_array` 32 B, `parse_string` 48 B) and `CJSON_NESTING_LIMIT` is **1000** (`third_party/cjson/cJSON.h:137`) — about 64 KiB. The boot scan parses the manifest of every `.dap` it finds, on `main_task`, whose worst measured peak is **4276 B of 5120 B (844 B free, 784 B after the 60 B watchpoint)**: roughly **12 further nesting levels consume the whole margin** — and 480 B of that descent is the *floor*, not the one-level case, since a manifest is itself an object and even a flat one pays it. The manifest is a file anyone can drop on the SD card, opened by the scan without ever being run. **Same failure mode as LEG-37** — overflow into the adjacent heap, TLSF corruption, watchdog loop, never a stack report — but reached by a file instead of a refactor. Found 2026-09-06 by a reviewer chasing a wrong figure in the LEG-05 stack ledger; **not a LEG-05 regression**, the path predates the split | major | S | — | [specs/SPEC-leg-41-manifest-json-recursion.md](specs/SPEC-leg-41-manifest-json-recursion.md) | **DONE** — `duneos_manifest_scan_depth()` walks the raw section bytes in one loop with four scalar locals: no recursion, no VLA, no callee, verified a **32 B leaf** in the linked image (`entry a1, 32`, and `objdump -r` shows only self-referential branches). It gates `extract_manifest()` above the only `cJSON_ParseWithLength()` call site in the firmware, so an over-nested manifest is refused **having spent no descent at all** — rejected before the recursion, not by surviving it. **The limit is 4, derived and not picked**: the chain is `416 + 64n` B, held at or below the **672 B fixed-depth maximum** that already binds this path (38cb7ef); `416 + 64*5 = 736 > 672` is why it is not 5. Real manifests reach depth 3 — one level of headroom, and all 57 built `.duneos_manifest` sections still parse. Rejection is `ESP_ERR_INVALID_SIZE` with a named reason, placed **before** the pre-existing "parse error — boot with defaults; return ESP_OK" branch, so `duneos_loader_load` fails the load and `duneos_loader_scan` skips the `.dap`: a hostile manifest cannot slip through as an app carrying default permissions. `CJSON_NESTING_LIMIT=16` is set in the component's `target_compile_definitions`, not patched into `third_party/cjson`, so a submodule update cannot silently drop it — a second net, not the mechanism. Mutation-verified two ways (raising the constant; widening the comparison), each failing the host suite at exit 2, and the host case asserts stock cJSON *accepts* the depth-64 blob the bound rejects, so it is provably about the bound. A differential fuzz against stock cJSON and an ASan/UBSan run on non-NUL-terminated buffers were done in the authoring session and found nothing, but neither harness is in the tree — not reproducible from the repo. **Measured on hardware 2026-09-07**, three boots: 860/860/908 B free, worst case **peak 4260 B of 5120, 860 B free, 800 B after the watchpoint**, against a 4276 B / 844 B / 784 B baseline — the **worst-case margin is unchanged**, as the derivation predicted, the 16 B being boot-to-boot variance rather than a gain |

LEG-33's deletions are proven by link identity, not by grep: the `driver` umbrella's transitive
dependencies appear in no `#include`. `esp32s3-devkitc`, `lilygo-t-embed-cc1101` and `kincony-A16`
— none of them built by CI — were each built clean after the trim. Its `main/main.c:72`
stale-comment item migrated to LEG-20's batch.

### Deferred — not scheduled in this cycle

| ID | Finding | Reason |
|---|---|---|
| TLSF-ARENA | The app arena's own `multi_heap` (`s_app_arena_heap`, `supervisor.c`) is registered with no lock, like the per-app pools were before TLSF-01. `duneos_supervisor_arena_alloc`/`_free` run from whichever task launches (init, a shell, a handoff) and from the supervisor's reap, so two launches, or a launch and a reap, can interleave on it | Confirmed by TLSF-01, out of its scope. Needs its own lock decision: the reap must never wait on a lock a killed task held |
| LEG-24 | `arch/riscv32/` has **no `arch.cmake` and no `hal/`**: an `esp32c3-devkitc` build would proceed with no arch HAL. **The relocations are not the gap** — `apply_riscv_reloc()` is implemented in `loader.c:735` with its table at `elf.h:89-108`; `arch/riscv32/reloc/loader_reloc_riscv.c` is a 24-line comment stub. What is missing is the build glue and the six HAL files | Severity lowered at arbitration: acknowledged and documented STUB. To reopen when Phase 28 opens — see Phase 28, whose RISC-V bullets carry the same correction. |

### Findings rejected at validation

**None.** All 24 raw findings survived adversarial challenge, each piece of evidence having been
re-read at the source by an independent validator. Two estimate corrections were applied: LEG-24
lowered in severity, and LEG-05 corrected — the claim "only function above 200 lines" was false,
`supervisor_task` is about 213.

### Remaining execution order

Milestone order and table order carry the default sequencing. Three of the four specs this section
originally sequenced are executed (LEG-26, then LEG-01/02/03, then LEG-04), so what is left of that
decision is two entries and one piece of reasoning worth keeping.

LEG-04 is executed (PR #8), so what this section sequences is now:

1. LEG-35's board run only. LEG-35, the last corpus finding, is code complete (SPEC-symtab-01) with
   its CardPuter run (AC12) open; its sibling LEG-34 is done (SPEC-leg-34).

LEG-36 and LEG-40 shipped together (SPEC-leg-36-40), so only LEG-35's board run is left here.

**LEG-31, LEG-32 and LEG-33 shipped together**, in one branch, once the loader hardening that
motivated Milestone 0 was done.

---

## 6. Phases — what comes next

### SCRIPT — scripting on the board 🔵 OPEN (owner, 2026-12-14)

The shell already interprets a useful subset of `sh` ([ADR 037](docs/adr/037-shell-scripting.md)), in all three shells (`shell_core`). It has variables, quoting, `;` `&&` `||`, `if`/`elif`/`else`, `for`, `while`, `break`/`continue`, `$(cmd)`, `$((expr))`, `test`/`[ ]`, and `source FILE`; `boards/m5stack-cardputer/etc/selftest.sh` is an example. A full `bash` or `ash` is out of reach: both assume `fork()`, and there is no MMU. What follows makes the existing interpreter a real script language, then adds a light general-purpose language for what `sh` does badly.

- [ ] **SCRIPT-01 — Finish the `sh` subset.**
  - Positional parameters (`$1`…`$9`, `$#`, `$@`, `shift`).
  - Functions (`name() { …; }`, with `local`) and `return`.
  - `case … esac`.
  - Line continuation `\<newline>`.
  - Interactive multi-line blocks (continuation prompt).
  - A script runnable by name: `script.sh args`, found on the same `/bin` → `/sd/bin` → `/sd/apps` path as `run`.

  This lives in `shell_core`, which is already resident, so the cost is a few KiB of flash and no new resident RAM. Needs a measured stack budget on the shell's 20 KiB task: functions recurse through `ctrl_exec`, and LEG-37 applies.
- [ ] **SCRIPT-04 — Concurrency without `fork()`: streaming pipes, `&`, subshells.**
  - DuneOS has no MMU, so it cannot have `fork()`. It already has the equivalent of `posix_spawn()`: the supervisor launches an app in its own task, with its own memory. That is the same model uClinux uses with `vfork`+`exec`, and the one BusyBox hush uses in its NOMMU mode.
  - Pipeline stages run as concurrent tasks joined by a small buffer (the threaded model of [ADR 034](docs/adr/034-shell-pipelines-redirection.md)). This removes the `/tmp` spool and its RAM cap, about 17 KB per pipe on the CardPuter today (TMPFS-02).
  - `cmd &` launches without waiting, and `jobs`/`wait` track it.
  - `( … )` re-enters the interpreter on the sub-block instead of duplicating the process.
  - Depends on SCRIPT-01. LEG-37 applies (new tasks and stacks).
- [ ] **SCRIPT-02 — A light embeddable language as a `.dap`, sized for the no-PSRAM CardPuter.** Candidates to measure, not chosen yet:
  - **Berry**, designed for MCUs and shipped on ESP32 by Tasmota; its authors claim a ROM footprint in the tens of KiB and a few KiB of RAM at start;
  - **Lua 5.4**, whose minimal heap is several tens of KiB and probably too much at the shell's ~55 KB free.

  The decision is an ADR after a measurement on the CardPuter: interpreter `.dap` size, RAM at start, and RAM for a 50-line script. The language talks to DuneOS through `/dev` and libdune ([ADR 019](docs/adr/019-linux-device-interface-semantics.md)).
- [ ] **SCRIPT-03 — MicroPython on PSRAM boards** ([ADR 035](docs/adr/035-micropython-app.md), proposed). This is the heavyweight option, with the T-Embed as its first board. It stays gated by `requires: {psram: true}` ([ADR 045](docs/adr/045-manifest-requires.md)).
### POSIX — a measured, wider POSIX surface 🟣 MAJOR (owner, 2026-12-14)

DuneOS promises "standard POSIX C" for apps (§1, §2). That promise is unmeasured today. The kernel export table (`symbols.c`) holds about 100 names. The rest of an app's libc comes from what libdune defines inside the app (ADR 046). LOADER-01 showed the cost of that gap: `strpbrk`, `strcasecmp`, `memchr`, `fprintf`/`stderr` were all missing, and three in-tree apps had been loading with calls to address 0. Missing as well: `pthread_cond_*`, `getenv`/`setenv`, signals, `time()`/`localtime`/`strftime`, `qsort`/`bsearch`, `strtok_r`, ctype, `opendir` family coverage, and processes.

The target is a **named profile, not "POSIX" in general**. IEEE 1003.13 defines realtime profiles for exactly this class of system: **PSE51** (minimal: one process, threads, no filesystem), **PSE52** (adds a filesystem) and PSE53 (adds networking and multiple processes). NuttX and Zephyr measure themselves against them. The owner decided on 2026-12-15 that the target is **PSE52, extended with BSD sockets and `posix_spawn`, and extended by need**. PSE53 is not the target: its process model needs `fork()` and `exec`, which a system without an MMU cannot have. DuneOS answers them with `posix_spawn` (POSIX-05, which shares its design with SCRIPT-04) and the inventory measures coverage of that target without claiming conformance.

- [x] **POSIX-01 — Conformance inventory, generated** ([`docs/dev/posix-conformance.md`](docs/dev/posix-conformance.md), `dbt posix`). Check every PSE52 + sockets + spawn interface against what an app can actually link and call: kernel export, a libdune definition, or a toolchain libc function that is safe to compile into the app. Classify each as provided, partial (with what is missing) or absent. A `dbt` test regenerates the table from `symbols.c`, libdune and a recorded header probe build (`tools/dbt/posix_probe.json`, refreshed by `dbt posix --probe` where the Xtensa compiler exists), so it cannot drift (LEG-38). The table is published in `docs/dev` as the single answer to "is X supported?".
- [ ] **POSIX-02 — Pure libc in the app, not in the ABI.** Pure functions (`string.h`, `ctype.h`, `stdlib` `qsort`/`bsearch`/`strto*`, `strtok_r`, `snprintf` family) compile into each app from the toolchain's libc or a vendored subset, instead of being exported one by one. This grows neither the ABI nor the kernel. Only functions that touch kernel state stay in the export table. The LOADER-01 build gate then rejects only true kernel gaps.
- [ ] **POSIX-03 — Threads and time, complete.**
  - The `pthread_cond_*` family, `pthread_once`, `pthread_key_*` (TLS), `pthread_attr_*` (stack size), and `sem_timedwait`.
  - `time`, `localtime_r`, `gmtime_r`, `strftime`, `mktime`, and `clock_nanosleep`.
  - Built on the OSAL ([ADR 050](docs/adr/050-osal-boundary.md)), host-tested on `osal_pthread.c`.
- [ ] **POSIX-04 — Environment and signals, minimal.**
  - A per-app environment (`getenv`, `setenv`, `environ`), inherited from the launcher or shell. SCRIPT-01 needs it for exported variables.
  - `kill`, `raise`, `sigaction`, delivered at safe points (no async interruption without an MMU). `SIGTERM` and `SIGINT` map onto the supervisor's stop, and Ctrl-C in the shell onto the captured app.
- [ ] **POSIX-05 — Processes the nommu way.** `posix_spawn`, `waitpid`, `getpid` and the exit status, built on `duneos_supervisor_launch` (the uClinux `vfork`+`exec` model). Shares its design with SCRIPT-04.
- [ ] **POSIX-06 — I/O multiplexing and sockets.** `poll`/`select` on `/dev` (Phase 27, N4) and BSD sockets (Phase 27, ADR 013) are already planned. They are listed here so the inventory points at them.
- [ ] **POSIX-07 — A conformance suite that runs.** A subset of the Open POSIX Test Suite (or equivalent) for the inventory's interfaces (PSE52 + sockets + spawn), run on the host where it can be and on the boards through `dbt shell run` (25.7). Its results feed the POSIX-01 table.

Order: POSIX-01 first, so every later item closes a measured gap. Then POSIX-02, which removes the class of bug LOADER-01 found. POSIX-03 to POSIX-05 follow by need. Any change to the export table follows the ABI rules (`DUNEOS_ABI_VERSION`).

### DOC-IN-DEPTH — the exhaustive reference wiki 🔵 OPEN

**Two tiers, not one.** The public-launch documentation overhaul (2026-12) delivered the *grands
axes*: a solid onboarding wiki — user guide, SDK (graphics / UI / input / sensors / manifest), the
`dbt` build system (overview / images / testing), and kernel & contributing — enough that someone
can use a device, write an app, or start on the kernel without reading the source. That tier is
deliberately **not** exhaustive: it explains the shape, not every symbol.

This phase is the second tier: the **line-by-line reference**. A deep section under the wiki, with
far more pages and nested subsections, documenting the project at the granularity the onboarding
pages intentionally skip:

- **SDK reference** — one page per library and, where it earns it, per public function: full
  signatures, every parameter, error returns, call-order constraints, worked examples.
- **Driver reference** — one page per `drv_*`: the device-node contract, every `ioctl`, the
  `read`/`write` payload layout, the `board.yaml` keys that drive it.
- **Kernel reference** — per-subsystem deep dives (supervisor slot state machine, loader
  relocation by arch, VFS/devfs internals, the ABI symbol table) keyed to the source.
- **dbt reference** — per-module (`builder`, `flashimg`, `system`, `bspgen`, `boardgen`,
  `toolchain/*`): data flow, every flag, extension points.

**Shape.** It is a *reference* layer beneath the onboarding wiki, not a rewrite of it — the
onboarding page links down into the reference, the reference links back up for context. Built
**incrementally**: a library, driver or subsystem earns its reference page when it stabilises or
when someone needs it, not in one sprint. Candidate home: a `Reference` nav section (or a separate
MkDocs instance if the page count outgrows one nav tree). Keep it honest — a reference page that
drifts from the source is worse than none, so each lands with the code it documents (the
"keep docs in sync" rule already in `CLAUDE.md`).

---

### Phase 25.9 — Config layering: get `sdkconfig.defaults` out of the root 🔵 OPPORTUNISTIC

**Not a milestone. Do it in slices, whenever a phase already touches a config line** — the point is
to arrive at Phase 26 with less to untangle, not to spend a sprint here.

`sdkconfig.defaults` holds 28 `CONFIG_*` lines at the repository root, and every board pays all of
them. That was fine while every target was an ESP32. It stops being fine for two reasons, and
[ADR 040](docs/adr/040-config-layering.md) records the rule:

- **A value can be a project policy or a board measurement, and the two do not belong together.**
  LEG-37 is the worked example: `main_task_stack` is a per-board figure measured on hardware (the
  CardPuter peaks at 3764 B where ESP-IDF defaults to 3584; an `esp32c3` will not need the same
  number, because RISC-V does not spill a register window per call frame the way Xtensa does), while
  `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` is a policy that should hold everywhere. It is not free —
  ESP-IDF's Kconfig help states the usable stack "decreases by up to 60 bytes" per task — but the cost
  is uniform across boards rather than derived from any one of them, which is what puts it at the root.
  Putting the first at the root makes every board pay one board's maximum.
- **`sdkconfig.defaults` is an ESP-IDF artefact.** RP2040 (Phase 29) has no such file, and neither
  will the Linux simulator that Phase 26's `pthread_osal.c` unblocks. Anything expressed only as a
  Kconfig symbol has to be re-expressed for each new SDK; anything expressed in `board.yaml` is
  translated by the generator, which is the shape [ADR 015](docs/adr/015-declarative-driven-architecture.md)
  already established for `console:`, `psram:` and `qemu:`.

**Rough shape of the sort** (28 lines today: 12 `ESP_*`, 7 `LWIP_*`, 3 `FREERTOS_*`, 2 `VFS_*`,
2 `FATFS_*`, 1 `LOG_*`, 1 `DUNEOS_*`). Each line lands in exactly one of:

| Where | What | Example |
|---|---|---|
| root — **policy** | true for every board; any cost is uniform, not derived from one target | stack-overflow watchpoint, log level |
| `board.yaml` — **measurement or capability** | a number derived from *this* board, or a peripheral it has | `main_task_stack`, PSRAM, console, SD |
| `arch.cmake` — **architecture** | true for an ISA/SDK family, not for one board | anything conditioned on Xtensa vs RISC-V |
| delete | inherited, no longer justified by anything | to be found by reading each line's history |

**How to make progress without a sprint**: when a phase edits a `CONFIG_*` line for its own reasons,
classify it and move it then. Do not migrate lines nobody is touching — an untested move is worse
than a misplaced line, since the failure mode is a board that silently loses a setting.

**What this buys Phase 26**: the OSAL has to answer "what is target-specific?" for every primitive it
abstracts. Every line already sorted is one fewer to sort under the pressure of a rewrite, and the
`board.yaml` ones are the ones that survive the arrival of a second SDK unchanged.

---

### Phase 25.10 — Distribution model: reaching a board somebody already owns 🔵 OPEN QUESTION

**No arbitration and no ADR in this phase.** Two candidate routes are recorded here so the
constraint is visible before Phase 26 starts moving code around the boot path. Choosing one, both,
or neither is a later decision.

**Context.** The ESP32 community installs firmware through launchers (M5Launcher, Bruce,
M5Stack-SD-Updater). They copy a `.bin` from the SD card into an OTA app slot, set the boot
partition and reboot. Two facts follow, and they are what the routes below split on: what a launcher
writes is the **app image alone**, and **the partition table stays the launcher's** — our
`partitions.csv` is never flashed. So `sysbin` and `userdata` do not exist under a launcher, and
today that is a dead boot: `duneos_vfs_mount_flash()` is the first thing `duneos_vfs_init()` does
and its failure is fatal (`vfs.c:394`), so `main.c:112` goes straight to `kernel_idle()` — **before**
the SD is even mounted (`vfs.c:405`). Not a degraded boot: no `/init.yaml`, no `/bin`, no SD, no
`.dap`.

**Route A — launcher-compatible (SD-only boot).** Ship `DuneOS.bin` as something a launcher can
start. What it costs:

- Make the flash mount **non-fatal** and add an SD-only boot path (init from `/sd/init.yaml`, apps
  from `/sd/apps`). This is the real change: it makes "flash-first, fatal if absent" conditional,
  and that is a boot invariant, not a detail.
- `duneos_vfs_provision_flash()` (firmware-embedded blobs → `/bin`) has nowhere to write. Either it
  targets the SD or the SD image has to ship those apps.
- No `userdata` partition → nothing survives a reflash (wifi `known.yaml`, scores, prefs need an SD
  fallback or disappear).
- Fit inside the launcher's app slot (`factory` is `0x180000` today — probably fine, to be checked
  per launcher).
- A way **back** to the launcher (`esp_ota_set_boot_partition()` on a key combo), otherwise the user
  is stuck in DuneOS. Ties into Phase 24.7's hold-key work.
- Console/USB: TinyUSB takes the USB back from the launcher; behaviour to be checked, not assumed.

Value: "try DuneOS without overwriting your Cardputer" — the cheapest possible first contact for
somebody who already owns the board.

**Route B — full-image install.** One artefact (bootloader + partition table + app + `sysbin`
image) flashed with esptool or M5Burner. This is the honest shape for an OS: it takes the device
over, table included, and every invariant holds unchanged. `dbt system flash` today builds and flashes
**only** the `sysbin` LittleFS image, so what is missing is the merge into a single distributable
`.bin`, a documented one-liner, a release artefact, and possibly an M5Burner entry.
**Delivered by RELEASE-01:** `dbt release --profile <p>` writes the merged `.bin` (flashed at offset 0
with esptool), an ESP Web Tools `manifest.json` and the `.dap` catalogue
([`specs/SPEC-release-01-version-and-dbt-release.md`](specs/SPEC-release-01-version-and-dbt-release.md)).
**Delivered by RELEASE-02** ([spec](specs/SPEC-release-02-online-flash.md)): the tag-triggered workflow, the GitHub Release and the web flasher page; the maintainer pushes the first tag.

**Open questions, deliberately unanswered here:**

- Are both wanted, or does B make A a distraction?
- If A: build variant (`board.yaml` → `boot: sd_only`?) or runtime fallback on a missing `sysbin`?
- Does relaxing the flash-first invariant need an ADR before any code?
- Ordering: Phase 26 does not touch `vfs.c`'s mount logic, but **Phase 27 rewrites the VFS
  wholesale**. Doing Route A before 27 may mean writing the SD-only path twice.

---

## 6bis. The pocket multitool — Flipper-class firmware on the T-Embed 🟣 MILESTONE

**A goal spanning several phases, not one of them.** The T-Embed CC1101 carries far more
hardware than `board.yaml` declares, and the full inventory — taken from LilyGO's own
`docs/pinmap_cn.md`, which cross-checks the schematic against `examples/factory_test/
utilities.h` — is the backlog:

| Hardware | Real pins | Declared today |
| --- | --- | --- |
| CC1101 sub-GHz | SPI shared, CS 12, GDO0 3, GDO2 38, SW1 47, SW0 48 | `lora:` declared; userspace `sdk/radio/libcc1101.c` (receive, register polling) |
| PN532 NFC | I2C shared, IRQ 17, RST 45 | `rfid:` declared; userspace `sdk/nfc/libpn532.c` (UID read, status-byte polling) |
| IR | TX/EN GPIO2, RX GPIO1 | `ir:` (RX, GPIO1) declared; kernel `/dev/lirc0` (RMT, LIRC mode2) + userspace `sdk/ir/ir_decode.c`. TX/EN GPIO2 not declared (IR-02) |
| Digital mic (PDM) | DATA 42, CLK 39 | `audio.mic` declared and validated; no capture driver yet (AUDIO-04 (capture)) |
| Speaker (MAX98357A, I2S) | BCLK 46, LRCLK 40, DIN 7 | `audio.speaker` declared; kernel `/dev/dsp` (ADR 049), `tone` app |
| nRF24 (2nd 2.4 GHz radio, header) | SPI shared, CE 43, CS 44 | nothing |
| WS2812 ×8 | DATA 14 | `leds:` declared — verify the pin |
| BLE 5.0 | ESP32-S3 radio | only `wifi: true` |

**One conflict the audio work had to resolve** (resolved by AUDIO-01, hardware run open): the
speaker's I2S LRCLK is GPIO40, which `board.yaml` assigned to the display RST. It is a documented board
quirk, not our mistake — and LilyGO's own answer is instructive: their TFT setup
(`Setup214_LilyGo_T_Embed_PN532.h`) declares `TFT_RST -1`, i.e. no software display reset at
all; the panel resets off the power rail / EN button, leaving GPIO40 free for the audio
LRCLK. AUDIO-01 moved the display RST to `-1` and made GPIO40 the LRCLK, and bspgen now
refuses an audio pin any other section declares. Still to verify on hardware (AC18 of
`specs/SPEC-audio-01-i2s-audio.md`): the panel, which used to reset on a GPIO pulse, must
come up on SWRESET alone after a cold power-on and after a shell `reboot`.

The ambition is the developer experience of a Flipper Zero or a Bruce build: a handheld
that reads and replays sub-GHz, reads and emulates NFC, speaks IR, records and plays audio,
and scans WiFi — each an ordinary `.dap` a user installs, not a kernel feature. The battery
work (PR #20) was the warm-up: two chips nobody had configured, brought under `board.yaml` +
a userspace driver, and it is the pattern every item below repeats. **Most of this is not
T-Embed-specific** — the CardPuter has an I2S mic and speaker too, so the audio stack serves
both, and `optional_capabilities` (shipped in PR #20) is exactly what lets an audio app
build on a board that has only one of the two.

The order is deliberate: each step reuses a bus the one before it proved.

- [ ] **6bis.1 — CC1101 sub-GHz, the centrepiece.** The SPI bus is already there
  (`/dev/spi-1`), so this is a userspace `sdk/radio/libcc1101.c` + a `radio` capability,
  same shape as the battery backend. Receive → store a capture → replay. The `gdo0`/`gdo2`
  interrupt pins are declared but unused; async RX needs a GPIO-interrupt path to userspace
  (overlaps Phase 31's input-ISR work). **The single most valuable app for the Flipper
  comparison, so it goes first.**
  Status: **receive by register polling is code-complete** (CC1101-01,
  `specs/SPEC-cc1101-01-subghz-scan.md`): `sdk/radio/libcc1101.c` over `/dev/spi-1`, the
  `radio` capability, `lora.xosc_hz` and the `lora.rf_switch` table (copied from LilyGO's
  `cc1101_recv_irq` example) in `board.yaml`, host-tested by `tests/host/test_cc1101`.
  **Transmit + replay are code-complete** (SUBGHZ-02,
  `specs/SPEC-subghz-02-transmit-and-sub-files.md`): the library gained an OOK / 2-FSK async
  raw-timing TX path (STX/SFTX strobes, PATABLE and TX-FIFO writes, `cc1101_config_tx` /
  `cc1101_transmit_raw` over the same injected transport, host-tested in `test_cc1101`); a
  pure Flipper `.sub` reader/writer `sdk/radio/sub_file.c` (parse, serialise, round-trip,
  host-tested in `tests/host/test_sub_file`); and the side-loaded `apps/user/subghz_replay`
  that browses `.sub` files under `/sd/subghz` and replays a RAW capture once. No kernel
  change, no ABI bump (ADR 009, userspace-linked).
  **Open:** RX capture-to-file (still needs the GDO interrupt path, overlaps Phase 31), and
  the hardware runs. CC1101-01 AC12 (PARTNUM `0x00` / VERSION `0x14` read on the T-Embed) and
  AC13 (a 433.92 MHz remote peaks the `subghz_scan` sweep; rotary cursor; BACK exits), and
  SUBGHZ-02 AC11 (replaying an operator-captured RAW triggers the original receiver, once per
  activation, on the frequency shown) have not been run on a board.
- [ ] **6bis.2 — PN532 NFC over I2C.** The I2C bus and the `rfid` declaration exist;
  `irq_pin`/`reset_pin` are declared. `sdk/nfc/libpn532.c` + an `nfc` capability: read a
  tag's UID and blocks, then emulate. Reuses the I2C groundwork the gauge and charger laid.
  Status: **UID read by status-byte polling is code-complete** (NFC-01,
  `specs/SPEC-nfc-01-pn532-reader.md`): `sdk/nfc/libpn532.c` over `/dev/i2c-0`, the `nfc`
  capability (`rfid:` in `board.yaml`), and the side-loaded `nfc_read` app (UID, ATQA, SAK,
  card-type guess), host-tested by `tests/host/test_pn532`. **Open:** block reads, then
  emulate; the IRQ path; and the hardware run — AC13 (`PN532 v1.6` on the T-Embed with
  `battery_daemon` still reporting) and AC14 (NTAG and MIFARE Classic 1K read; BACK within
  1 s; second launch without a reboot) have not been run on a board.
- [ ] **6bis.2a — USB-CDC NFC relay (Proxmark-style, host-driven).** A userspace bridge
  (NFC-USB-01, `specs/SPEC-nfc-usb-01-pn532-usb-relay.md`) exposes the PN532 to a host PC
  over USB-CDC so libnfc (`pn532_uart`) drives it: `nfc-list`, firmware/UID, and known-key
  `InDataExchange`/APDU relay. **Honest limit:** `mfoc`/`mfcuk` nested/darkside attacks are
  **not** reliable over this path — USB-CDC latency + I2C @ 100 kHz + status-byte polling
  inject jitter the nonce-timing loop cannot tolerate. The bottleneck is the transport, not
  the ESP32 CPU.
  Status: **code-complete**: `sdk/nfc/libpn532_hsu.c` carries arbitrary PN532 information
  frames host↔chip verbatim (HSU↔I2C — strips the I2C status byte, absorbs the HSU wake
  preamble, **no** command whitelist so `InDataExchange`/`InCommunicateThru` pass where
  NFC-01's read library refuses them), host-tested by `tests/host/test_pn532_hsu`; the
  side-loaded `nfc_bridge` app pumps frames between `/dev/ttyUSB0` and `/dev/i2c-N`
  (`docs/nfc-usb-relay.md`). **Open** (spec R2/Q1): no current board has both a PN532 and a
  CDC node, so hardware AC11/AC12 were deferred until the T-Embed got a `usb:` CDC section.
  USB-04 gave it one (OTG, `console: none`, safe-mode shell `usb_shell`); the hardware run
  is still open.
- [ ] **6bis.2b — CCID / PC-SC reader driver (the real `mfoc`/`mfcuk` path).** For
  Proxmark-grade host-driven NFC, enumerate the device as a USB-CCID (PC-SC) smart-card
  reader, or drive the PN532 from a reader firmware with tight on-device timing, instead of
  the 6bis.2a serial relay. This is what lets desktop `mfoc`/`mfcuk` run their nested/darkside
  attacks without the CDC jitter ceiling. Needs: a USB-CCID interface descriptor set (a
  second TinyUSB interface alongside CDC, or a CCID-only build), the PC-SC `XfrBlock`/APDU
  transport mapped onto PN532 `InDataExchange`/`InCommunicateThru`, and the on-device timing
  budget measured against what the nested attack needs. Larger than a userspace app — likely
  a kernel USB-CCID driver (ADR 009 criterion: USB endpoint/timing is hardware) plus an ABI
  review. Not started; no pin or descriptor work exists. Prerequisite for closing the
  Proxmark comparison that 6bis.2a deliberately leaves open.
- [ ] **6bis.3 — Audio: mic + speaker over I2S.** A kernel I2S driver (`drv_i2s` → `/dev/dsp`,
  OSS-shaped, [ADR 049](docs/adr/049-audio-pcm-device-interface.md)) plus an `audio:` board
  section, then userspace codecs. **Shared with the CardPuter** — the point where "declared
  hardware, shared driver" pays off across boards. Overlaps Phase 30.
  Status: **playback code-complete, capture open, hardware run open (AC19 partial 2026-12-14, tone needs a human)** (AUDIO-01,
  `specs/SPEC-audio-01-i2s-audio.md`): `/dev/dsp` behind `CONFIG_DUNEOS_DRV_I2S` (single
  opener, ring allocated on `open`), `DUNEOS_PERM_AUDIO`, `audio:` declared on both boards
  (the CardPuter drops its header-less UART0 for G43, the T-Embed's display RST becomes
  `-1`), the `audio` capability, `sdk/audio/libtone.c` and the side-loaded `tone` app,
  host-tested by `tests/host/test_pcm_params` and `test_tone`. **Open:** PDM capture
  (AUDIO-04 (capture)); the hardware runs AC17-AC20 (audible tone, NAV/VALIDATE/BACK, second launch,
  display after cold and warm boot on the T-Embed, `free` deltas, `EBUSY` on a second open).
- [ ] **AUDIO-02 — one universal audio-file player (WAV + RTTTL).**
  [`specs/SPEC-audio-02-universal-player.md`](specs/SPEC-audio-02-universal-player.md). A pure,
  host-testable decoder layer under `sdk/audio/` behind `duneos/audio_decode.h`
  (probe/open/read_pcm/close, caller-owned state, S16_LE only, no float/ESP-IDF/allocation in
  the hot path, bytes via a read/seek callback pair). Tier 1 both reliable this cycle:
  `sdk/audio/libwav.c` (RIFF/PCM, 8/16-bit, mono/stereo, stream-decoded, `-ENOTSUP` on non-PCM)
  and `sdk/audio/librtttl.c` (Nokia/Flipper RTTTL rendered monophonic through `libtone`,
  22050 Hz mono S16). The side-loaded `apps/user/audio_player` app browses `/sd`, dispatches on
  extension confirmed by `probe()`, configures `/dev/dsp` from the decoder's `pcm_format_t` and
  pumps PCM in chunks while polling BACK; host-tested by `tests/host/test_wav` and `test_rtttl`.
  No kernel/HAL/ABI change (`DUNEOS_ABI_VERSION` stays 3). **Open:** the hardware runs
  AC10-AC12 (audible WAV, recognizable RTTTL, BACK within 1 s, bounded `free` delta) on both boards.
- [ ] **AUDIO-03 — MP3 and SMF/MIDI (follow-on to AUDIO-02).** Deferred from AUDIO-02 for honest
  reasons, not half-done. **MP3** needs a real decoder vendored in `third_party/` (libhelix /
  esp-audio-codec) and real-time decode is tight on the no-PSRAM CardPuter. **SMF/MIDI** (type 0/1)
  is materially harder than WAV and RTTTL combined: concurrent tracks merged in delta-time order
  force either whole-file buffering (against the "never load a whole file" constraint and the
  ~50-80 KiB heap) or N read windows plus running-status/VLQ/tempo-meta parsing and a fixed-voice
  polyphonic synth with a documented voice cap — a decoder design in its own right.
- [ ] **6bis.4 — Infrared.** A kernel `drv_ir` on the ESP32 RMT before any userspace codec,
  then learn a remote's carrier + timing and replay it. The device follows ADR 019: it is
  `/dev/lirc0` with LIRC mode2 samples, not the `/dev/ir0` first sketched here.
  Status: **receive is code-complete** (IR-01, `specs/SPEC-ir-01-infrared-receive.md`):
  `ir:` (`rx_pin`, optional `active_low`) in `board.yaml` and `KNOWN_BOARD_KEYS`, the kernel
  `/dev/lirc0` (`drv_ir.c` over `hal_ir.h`, RMT claimed at `open()`, gated on
  `CONFIG_DUNEOS_DRV_IR`) whose run-to-mode2 conversion is host-tested by
  `tests/host/test_ir_mode2`, the `ir` capability, the userspace NEC / RC5 / SIRC decoders in
  `sdk/ir/ir_decode.c` host-tested by `tests/host/test_ir_decode`, and the side-loaded
  `ir_read` app. **Transmit is code-complete too** (IR-02,
  `specs/SPEC-ir-02-infrared-transmit.md`): `/dev/lirc0` gains a `.write` of mode2 words plus
  `LIRC_SET_SEND_CARRIER`/`DUTY_CYCLE` over a new RMT-TX HAL entry
  (`duneos_hal_ir_tx_claim`/`_release`/`_send`, carrier default 38 kHz), `ir: { tx_pin: 2 }` on
  the T-Embed (GPIO2, bspgen `DUNEOS_IR_TX_PIN`), the pure userspace encoder `sdk/ir/ir_encode.c`
  round-trip host-tested through the shipped decoder (`tests/host/test_ir_encode`) and the Flipper
  `.ir` parser `sdk/ir/ir_file.c` (`tests/host/test_ir_file`), and the side-loaded `ir_remote`
  app. **Open:** carrier learning and capture storage (6bis.6), and the hardware runs — IR-01
  AC16/AC17 (receive) and IR-02 AC12/AC13 (transmit: a reference receiver confirms a sent NEC
  button, the TX RMT channel claims/releases across ≥20 cycles with no leak) have not been run on
  a board. The CardPuter's IR hardware is still to verify: nothing in the repo documents an IR
  part on it, and its GPIO1/GPIO2 carry the radar's UART1.
  **tvbgone** (TV-B-Gone) is **code complete, hardware validation open** (`specs/SPEC-tvbgone.md`):
  a T-Embed-only side-loaded app that sweeps a built-in ~40-entry const table of NEC/RC5/SIRC
  consumer power-toggle codes out `/dev/lirc0` (no SD file, unlike `ir_remote`), its table and
  sweep cursor host-tested in `tests/host/test_tvbgone` (AC4/AC5/AC6); AC8 — a nearby TV powering
  off on the T-Embed — is the open hardware run.
- [ ] **6bis.5 — nRF24 and BLE.** Lower priority. The nRF24 is a header accessory, not
  on-board; BLE is the ESP32-S3 radio DuneOS does not yet bring up. Both after the four above.
- [ ] **6bis.6 — The app layer that makes it a multitool.** A launcher category, per-tool
  capture storage on SD, and the UI to browse and replay captures. The `launchable` flag it
  once waited on is done (§4quinquies).
  - **Launcher categories — code complete, board runs open** (LAUNCH-01 (categories),
    [spec](specs/SPEC-launch-01-launcher-categories.md)). Manifest `category:` (radio, nfc,
    wifi, tools, games, utilities, system; untagged → Other), checked by dbt, read by
    libappmeta; the launcher opens on a category screen and each category on its carousel.
    Open: the CardPuter and T-Embed runs (criteria 11 and 12).
  - Per-tool capture storage on SD: open.
  - The capture browse/replay UI: open.
  The cross-board half (manifest `requires:`, `/data/<app>/`, the daemon control plane) is §6ter.

**6bis.5 is not started, nor 6bis.6 past its launcher categories: no pin, no line of driver
code for any of them**; 6bis.3 has its playback half (AUDIO-01) and 6bis.4 both halves, receive
(IR-01) and transmit (IR-02), both above. The other existing assets are the WiFi stack (`drv_wifi.c`,
`drv_raw80211.c`, the `wifi` app), the bus declarations, the battery/charger backends, the
CC1101 receive library of 6bis.1 and the PN532 UID-read library of 6bis.2. Each sub-item is
sized when it is picked up, against
the board.

---

## 6ter. The app collection — DuneOS as a multi-board multi-tool (APPS-01)

**What makes the collection possible, not the apps themselves.** §6bis brings T-Embed chips under
`board.yaml` one at a time; this section is the cross-board layer that lets an app declare what it
needs, keep its own state, and talk to a daemon the same way on every board. Chip libraries stay in
§6bis and are referenced by number.

**Scope line:** the collection is built to receive, analyse and use the owner's own devices;
transmit functions aimed at third parties (deauth, jamming, BLE spam) are out of scope.

### Infrastructure, in dependency order

- [x] **CTRL-01 — Daemon control-plane ADR** ([ADR 044](docs/adr/044-daemon-control-plane.md)).
  Bless the convention wifi converged on before the battery, BLE and audio daemons each copy it
  divergently: short command verbs over the supervisor
  mailbox (payload capped at `DUNEOS_MSG_DATA_MAX` = 64 bytes, `supervisor.h:32`), binary state in
  `/tmp/state/*` ([ADR 027](docs/adr/027-ambient-system-state.md)), credentials and config in
  files. Credentials never transit the mailbox. Depends on: nothing. Verified by:
  `docs/adr/044-*.md` Accepted and indexed in `docs/adr/README.md`.
- [ ] **REQ-01 — Manifest `requires:` and an incompatibility warning.** ADR-worthy; it rests on
  [ADR 006](docs/adr/006-manifest-extensibility.md) (unknown manifest fields are ignored, so older
  loaders skip it). The manifest gains an extensible `requires:` block (`psram`, `min_heap`, a
  capability token from `tools/dbt/capabilities.py` such as the `radio` token 6bis.1 adds).
  `board.info` is the vendor-neutral descriptor the check reads, not `CONFIG_SPIRAM`: the kernel
  writes it at boot (`write_board_info` in `vfs.c`) on every board, display or not, with `psram`
  (MB, from the `DUNEOS_PSRAM_SIZE_MB` fact bspgen emits into `board_config.h`) and `heap` (free
  8-bit heap measured at boot, a runtime value with no static source). `libappmeta` exposes the
  fields; the launcher warns before launch ("needs PSRAM — run anyway?") and `dbt` warns at
  `deploy`/`flashimg`. Warn, never hide; each app declares, no central compatibility table. First
  consumers: MicroPython ([ADR 035](docs/adr/035-micropython-app.md)) and an SSH shell, both
  `psram: true`. Depends on: nothing. Verified by: pytest on bspgen's `board_config.h` emission of
  the PSRAM fact and on the `dbt` warning; on hardware, `/board.info` carries them on both boards,
  and a `requires: {psram: true}` app warns on the CardPuter and not on the T-Embed.
  Status: code-complete ([ADR 045](docs/adr/045-manifest-requires.md),
  `specs/SPEC-req-01-manifest-requires.md`); the hardware run (AC9, `test_requires_psram`) is open.
- [ ] **REQ-02 — "Needs a keyboard" marker, with its launcher rendering.** PO decision 3 of
  `specs/SPEC-input-portability.md`. `requires: {keyboard: true}`, checked against the board's
  `ioctl(INPUT_GET_TOPOLOGY)` answer, not a compile-time define. The launcher already filters on
  the manifest's `has_display` (`launcher.c:130`), so the rendering hook exists. The app stays
  listed with a warning icon and stays launchable; `snake` and `tetris` go back into
  `profiles/t-embed-gfx`. No marker without the launcher half. Depends on: REQ-01. Verified by:
  snake listed with the marker on the T-Embed and launchable from it.
  Status: code-complete (`specs/SPEC-req-02-keyboard-marker.md`, key row in
  [ADR 045](docs/adr/045-manifest-requires.md)); the hardware run (AC10, both boards) is open.
- [ ] **DATA-01 — App writable state under `/data/<app>/`.** A libdune `duneos_data_path()`
  mirroring `duneos_config_path()` (`libdune_sys.c:154`), on the `/data` mount (`vfs.c:34`).
  Small state goes in `/data/<app>/`, bulk captures on `/sd`. Depends on: nothing. Verified by: a
  value an app writes survives a reboot on the CardPuter.
  Code: `libdune/src/libdune_data.c`, host suite `tests/host/test_data_path.c`, probe
  `apps/user/test_data` ([spec](specs/SPEC-data-01-app-data-path.md)). Open: the reboot run on
  the CardPuter.
- [ ] **DATA-02 — Move the hand-built `/data` paths onto `duneos_data_path()`.** `wifi_daemon.c:41`
  and `apps/user/wifi/wifi.c:141` build `/data/wifi/…` and `mkdir` it themselves. Depends on:
  DATA-01. Verified by: neither file spells `/data/` any more, and a saved network survives a
  reboot.
  Code: the one `duneos_data_path("wifi", "known.yaml", …)` call is
  `known_yaml_store_locate()` (`sdk/net/known_yaml.c:113`, the call at `:115`); the pure
  write and read-order decisions are `known_yaml_store_write()`/`known_yaml_store_read()`
  (`:118-132`), and `known_yaml_store_load()` (`:134`) loads the first file that exists. Callers:
  `wifi_daemon.c:74` `load_known`, `apps/user/wifi/wifi.c:136` `load_known` and `:151`
  `save_known` (a refused save shows in the bottom bar, `:319` `note_save`), `iw.c:150`
  `update_known`. Without `/data` reads see the `/etc/wifi/known.yaml` seed only and writes are
  refused with the helper's errno — nothing is written to sysbin. Host suite
  `tests/host/test_known_yaml.c` (`test_store_*`) ([spec](specs/SPEC-data-02-wifi-data-path.md)).
  Open: the reboot runs on the CardPuter (wifi app join, then `iw join`).
  Follow-up for SETTINGS-01, done at merge: `settings.c` `known_count()` walks
  `known_yaml_store_read()` into its heap scratch (`known_yaml_store_load()` would put the
  3.6 KiB read buffer on its stack). Since PERM-01 it and `wifi_daemon.c` `load_known` locate
  the store with `known_yaml_store_lookup()`, which creates nothing; only the writers (`wifi`,
  `iw`) keep `known_yaml_store_locate()` and its `mkdir`.
- [ ] **PERM-01 — FS_WRITE enforced at call time** ([ADR 046](docs/adr/046-fs-write-at-call-time.md)).
  libdune defines `open`/`unlink`/`rename`/`mkdir`/`rmdir` inside the app, so the load-time
  `required_perm` check never saw a mutation: Settings (no FS_WRITE) created `/data/wifi`. The
  API-table wrappers (`api.c`) and the legacy `duneos_open` (`symbols.c`) now apply the pure
  `duneos_fs_perm_check()` (`kernel/duneos_kernel/src/fs_perm.c`, host suite
  `tests/host/test_fs_perm.c`) through `duneos_supervisor_fs_permit()`, which attributes
  permissions per task (captured app on its own task, slot, thread creator; none otherwise).
  `duneos_data_path_lookup()` and `known_yaml_store_lookup()` find `/data/wifi/known.yaml`
  without creating it. `test_hardening` gained FS_WRITE
  ([spec](specs/SPEC-perm-01-fs-write-enforcement.md)). Open: the post-merge CardPuter runs (AC10).
  Follow-up PERM-02: FS_READ and device-node bits at call time, below.
- [ ] **PERM-02 — FS_READ and device-node bits at call time** ([ADR 047](docs/adr/047-fs-read-and-device-bits-at-call-time.md)).
  `duneos_fs_perm_needed()` (`fs_perm.c`, `tests/host/test_fs_perm.c`) now also asks FS_READ of
  a reading `open`, `stat` and `opendir`, and the node's own bit of a `/dev` open (GPIO, I2C, SPI,
  UART, FB, INPUT, BATTERY, NET, NET_RAW); `stat`/`opendir` under `/dev` stay free and an
  unattributed task reads nothing. `api.c` and `symbols.c` wrap `stat` and `opendir`. No
  caller-holds-callee check on launch (ADR 047 §7). Every manifest under `apps/` audited: display
  apps gain GPIO|SPI|FB, the bins that read `/tmp/.exec_args` gain FS_READ, the serial shells
  gain UART ([spec](specs/SPEC-perm-02-read-and-device-bits.md)). Open: the post-merge CardPuter
  run (AC12).
- [ ] **PERM-03 — the ESP-IDF console VFS paths need UART; unmapped `/dev` names are refused**
  ([ADR 047](docs/adr/047-fs-read-and-device-bits-at-call-time.md)). `open` of `/dev/console`,
  `/dev/uart` and anything below it, `/dev/secondary` and `/dev/cdcacm` now needs UART; a `/dev`
  name no row of the table lists is refused to every app, all bits included, with the deny line
  `… denied, unmapped device`. Every in-tree devfs node has a row in `tests/host/test_fs_perm.c`;
  every `/dev` path opened under `apps/`, `sdk/` and `libdune/` was audited for every board: no
  manifest change. Kernel and ESP-IDF stdio opens stay raw
  ([spec](specs/SPEC-perm-03-console-vfs-paths.md)). Open: the post-merge T-Embed run (AC13:
  `jtag_shell` prompt, `cat /dev/console` refused at once with
  `app 'cat': open /dev/console denied, no UART`, `ls /dev` intact) and, if a board is at hand,
  `uart_shell` on the kincony-A16 (AC14).
- [ ] **SVC-01 — `stop` / `start` for supervised services** ([spec](specs/SPEC-svc-01-stop-start.md)).
  `stop <name>` tears a service down without relaunching it whatever its policy; `start <name>`
  relaunches it from its RAM-only stopped record; `services` lists stopped rows. Open: the
  post-merge CardPuter run (AC10). Its follow-ups are SUP-02, below.
- [ ] **EXIT-01 — "Captured" decided per task** ([ADR 016](docs/adr/016-captured-app-exit.md)
  addendum). `duneos_exit` longjmped and `pthread_create` refused `EPERM` whenever *any* task
  was captured, so a spawned app exiting while a shell ran a bin jumped onto the shell's stack.
  The captured run is now a record in `supervisor.c` over the pure
  `kernel/duneos_kernel/src/captured_state.c` (host suite `tests/host/test_captured_state.c`):
  only the task inside the app body unwinds or is refused threads; a second shell gets
  `ESP_ERR_TIMEOUT` ("busy"), a nested run `ESP_ERR_INVALID_STATE`; the exit code is kept per
  task; reaping a crashed host drops the run, its checkpoint and its code instead of leaking a
  mutex held by a deleted task ([spec](specs/SPEC-exit-01-per-task-captured.md)). Frames of both
  runners and `duneos_exit` unchanged (208/128/32 B). Open: the post-merge `cardputer-net`
  run (AC11). Its follow-ups are SUP-02, below.
- [ ] **SUP-02 — Supervisor hardening follow-ups** ([spec](specs/SPEC-sup-02-supervisor-hardening.md)).
  `restart_by_name` refuses before any side effect and returns -errno (`-EINVAL`, `-ENOENT`,
  `-EAGAIN` for a slot still loading) through the pure `duneos_supervisor_target_check()` it
  shares with `stop_by_name`; the `restart` bin prints each case. Each slot carries a generation
  advanced on every launch and copied into every exit message, so a stale stop, restart or
  self-exit can no longer kill the instance relaunched into the same slot
  (`duneos_supervisor_exit_current()`, host suite `tests/host/test_svc_policy.c`). The buffered
  `duneos_loader_run_captured` gained the `CAPTURED_MIN_STACK` guard (LEG-37), and the guard
  itself, inert on every board until now (it measured only under `configUSE_TRACE_FACILITY`,
  never enabled), reads `xTaskGetStackStart()`. The software WDT decides and snapshots a slot
  against one generation and skips a slot still loading (`duneos_supervisor_wdt_fires()`). Only
  an active slot's task may acquire the captured run; a thread gets `ESP_ERR_NOT_ALLOWED`, so no
  task the reap cannot see can die holding it ([ADR 016](docs/adr/016-captured-app-exit.md) addendum).
  Open: the post-merge CardPuter run (AC12).
- [x] **SUP-03 — A clean exit no longer trips the restart circuit breaker**
  ([spec](specs/SPEC-sup-03-breaker-clean-exit.md)). Found on the T-Embed: typing `exit` four
  times in 30 s in `jtag_shell` tripped the breaker and left the board with no console. The
  decision moved into the pure `duneos_supervisor_breaker_record()` (host suite
  `tests/host/test_svc_policy.c`): an exit counts when its code is non-zero, or when it is 0 and
  the instance ran under 1 s (the `btn_gpio` stub on a board without buttons); a user `exit` past
  that second, or `restart <name>`, never counts and leaves the window alone. Thresholds
  unchanged: the 4th counted exit within 30 s trips. Known limit: a captured bin that crashes
  kills its shell with code 127, so four `run test_crash` in 30 s still trip the console; a
  cooldown for that case is a separate follow-up after the ADR 016 on-device test. Board run
  2026-12-14 (main `fc8c2e7`): repeated `exit` restarts do not trip the breaker.
- [x] **SUP-03b — A restarted service lands back in the app arena**
  ([spec](specs/SPEC-sup-03-restart-keeps-arena.md)). Board run 4: after the first `exit` of
  `usb_shell` (`restart: always`) free internal RAM fell from ~55.8 KB to 33.2 KB and `/tmp` was
  full. Reasoned from the code, not measured (no board in the cycle): the restart path freed the
  slot's 20 KiB stack, then relaunched; the new image's data pool took the span the old instance
  left, and the remainder was stack-sized but too small for a 16-aligned `multi_heap_aligned_alloc`
  (alignment gap plus header), so `duneos_supervisor_arena_aligned_alloc()` silently fell back to the
  kernel heap (arena free 6412 -> 26896 B, largest 20480 B: the unused block). Fix: the supervisor
  keeps the stack across the relaunch, passed explicitly to the restart's launch only (`stack_stash.c`, host suite `tests/host/test_stack_stash.c`,
  10 simulated restarts) and `launch` takes it back when the size matches; any arena fallback of
  4 KiB or more logs one `klog_w` with the size. Each launch allocation (data pool, heap pool, stack)
  logs size and arena/heap at debug level. Board run 2026-12-14 (main `fc8c2e7`): 5 shell restarts on the
  CardPuter, free RAM within 8 B of boot; 3 on the T-Embed.
- [x] **SUP-03c — ~2.1 KB of internal RAM lost after a series of SD app runs**
  ([spec](specs/SPEC-sup-03-restart-keeps-arena.md)). Second loss of board run 4, not explained by
  the restart path of SUP-03b (those are captured runs on the shared pool, a different cause).
  **Closed as by design (2026-12-14)**: not a leak. `test_hardening`'s `/tmp/.hw_state` (one 2 KiB
  chunk) plus ~124 B once on the first pthread use.
- [ ] **Board-run follow-ups (2026-12-14, main `fc8c2e7`)**, all small:
  - `splash`'s 16 KiB heap pool and 6 KiB stack do not fit the CardPuter app arena at boot, so the
    SUP-03 fallback warning fires on every boot (transient app, harmless, noisy).
  - The loader's exec pool reclaims only from its top (`loader.c` ~453-462): a restarted service
    leaves a ~13 KB hole once (22.6 -> 35.8 KB used of 64 KB on the CardPuter), stable afterwards.
  - klog keeps D-level lines out of the ring (`klog.c:95`), so the SUP-03 launch-allocation debug
    logs cannot be read on the board.
  - After a Kconfig default change, existing build trees kept the old value until `sdkconfig` was
    regenerated; DBT-SDKCONFIG-02 addresses it (`specs/`).
- [x] **TMPFS-03 — `ls /tmp` lists every file, `run` finds `/bin` commands**
  ([spec](specs/SPEC-tmpfs-03-readdir-and-run-path.md)). Board run 4 found `ls /tmp` showing one of
  eight files and `run test_crash` failing on the T-Embed (no SD apps). `tmpfs_opendir` returned a
  context that did not begin with a `DIR`, so ESP-IDF's `dd_vfs_idx`/`dd_rsv` write overwrote the
  scan cursor; the context now starts with a `DIR` member (`devfs` already did, no other in-tree
  driver has an `opendir`). `run <name>` searches `/bin`, `/sd/bin`, `/sd/apps` (the loader's
  order) through `shell_run_path.h`. Host suites `test_tmpfs_readdir` and `test_shell_run_path`.
  Board run 2026-12-14 (main `fc8c2e7`), both boards: 8 files listed, `run test_crash` found on the T-Embed.
  TMPFS-01 and TMPFS-02 (pipe and redirect spool in `/tmp`) passed the same run, with the pipe cap of SHELL-02 (~17 KB on the CardPuter).
- [ ] **USB-02 — bin apps that read arguments must declare FS_READ**
  ([spec](specs/SPEC-usb-02-bin-arg-permission.md)). Follow-up to USB-01 (`SPEC-usb-01-mode-switch`,
  #75), found on the CardPuter 2026-12-12: `usbmode jtag` printed usage and `reboot download`
  degraded to a plain reboot. Both manifests declared `permissions: 0`, but both call
  `duneos_bin_args()`, which `open()`s `/tmp/.exec_args` — gated on FS_READ (bit 32); with no bit
  the open fails, `argc` is 0 and the argument is never seen. The mode-switch logic was correct.
  Fix: `permissions: 32` on `apps/system/bin/usbmode` and `apps/system/bin/reboot`. Regression guard:
  `tools/dbt/tests/test_bin_args_need_fs_read.py` scans every app manifest from the git index and
  requires FS_READ on any app whose C source calls `duneos_bin_args(`. ABI-neutral (no `abi.h`
  change). Open, board-only (AC7): `usbmode jtag` brings the next boot up in mode B, `usbmode otg` /
  cold cycle return to mode A, and `reboot download` enters ROM download without the BOOT button.
- [~] **DBT-FLASH-01 — flash through whatever port the board enumerates as**
  ([spec](specs/SPEC-dbt-flash-01-rom-port.md)). Found on the CardPuter 2026-12-13: `system flash`
  resolved its port apart from `flash kernel` and queried the ROM class per esptool call, so after
  `reboot download` the write ran with no `--before/--after` and exited 2. One pure resolver
  (`tools/dbt/serial_ports.py`) now serves both commands, the staleness read included. Delivered on
  the host gates; board run 2026-12-14 (main `fc8c2e7`): ROM-mode flash 6/6, the T-Embed flashes normally. Open: the Windows `COMn` check (needs a human on Windows).
- [~] **DBT-FLASH-02 — never flash the wrong board, survive ROM re-enumeration**
  ([spec](specs/SPEC-dbt-flash-02-port-safety.md)). A listed running-DuneOS configured port is
  refused instead of swapped for a JTAG board; `system flash` waits for the ROM port to return
  between the read and the write. Delivered on the host gates; board run 2026-12-14 (main `fc8c2e7`): a running DuneOS board is refused when another is attached. Open: the Windows `COMn` check (needs a human on Windows).
- [ ] **BLE-01 — Measure what BLE costs before promising it.** The cost has never been measured;
  the only radio figure on record is WiFi + lwIP at ~70 KiB
  ([ADR 030](docs/adr/030-wifi-frugal-memory.md)). Method: free internal heap
  (`heap_caps_get_free_size(MALLOC_CAP_INTERNAL)`) with and without the controller and NimBLE,
  WiFi on and off, on the CardPuter and the T-Embed. An ADR then decides "every board" or
  "PSRAM-gated via REQ-01". Depends on: CTRL-01. Verified by: the measured figures and that ADR.
  Spec: [specs/SPEC-ble-01-measure-ble-cost.md](specs/SPEC-ble-01-measure-ble-cost.md). The
  opt-in measurement build (`DUNEOS_BLE_PROBE=1`, `sdkconfig.ble-probe`), its probe and the
  static-image figures are delivered; the record is
  [docs/audit-ble-cost-2026-12.md](docs/audit-ble-cost-2026-12.md) and the decision rule is
  [ADR 048](docs/adr/048-ble-board-scope.md) (Proposed). Open: the board runs (AC9) — the
  16 heap cells on a CardPuter and a T-Embed, then ADR 048 to Accepted and the "BLE scan"
  App-families row to the outcome its rule produces.
- [ ] **SETTINGS-01 — Settings app.** Specified separately. Depends on: DATA-01, CTRL-01.
  Verified by: the acceptance criteria of its own spec.

Chip libraries come from §6bis: 6bis.1 (CC1101) first, then 6bis.2 to 6bis.5. Each adds its
capability token to `tools/dbt/capabilities.py`, which REQ-01 checks against.

### App families

| Family | Boards | Board capability (`board.yaml`) | Prerequisite |
| --- | --- | --- | --- |
| Sub-GHz receive / analyse / replay own devices | `lilygo-t-embed-cc1101` | `lora` (`type: cc1101`, on `spi`) | 6bis.1, REQ-01 |
| NFC/RFID read | `lilygo-t-embed-cc1101` | `rfid` (`type: pn532`, on `i2c`) | 6bis.2, REQ-01 |
| WiFi tools (scan, channel analyser) — see [WIFISCAN-01](#wifiscan-01) | `m5stack-cardputer`, `lilygo-t-embed-cc1101` | `wifi` | REQ-01 |
| Bus and hardware tools | `m5stack-cardputer`, `lilygo-t-embed-cc1101` | `logic`, `i2c`, `uart` | none, the buses exist |
| IR receive (delivered, IR-01) / transmit and replay own devices (code-complete, IR-02) | `lilygo-t-embed-cc1101` (`m5stack-cardputer` to verify: no IR part documented in the repo) | `ir` (`rx_pin`, `tx_pin`) | 6bis.4 receive delivered (IR-01); transmit code-complete (IR-02), hardware run open |
| BLE scan, own-device tools | `m5stack-cardputer`, `lilygo-t-embed-cc1101` | none declared | BLE-01, 6bis.5 |
| GPS | `m5stack-cardputer` (Grove) | `uart` id 1, today the radar's | to decide |
| Audio (recorder, tuner) | `m5stack-cardputer`, `lilygo-t-embed-cc1101` | `audio.speaker` (`type: i2s`) on both boards; capture not declared yet | 6bis.3 |
| Utilities (files, notes, settings) | every board declaring `display` | `display` | DATA-01, SETTINGS-01 |
| Games | every board declaring `display` | `display`, `keyboard_matrix` for some | REQ-02 |

### First app

**`subghz_scan` — a receive-only CC1101 RSSI sweep on the T-Embed.** It comes first because it is
the first consumer of 6bis.1 and needs nothing more than register polling: no GDO interrupt, no
transmit. It declares `requires: {radio: cc1101}` (the token 6bis.1 adds), which makes it REQ-01's
first real capability token. On the CardPuter it is not warned about: it also declares
`capabilities: [radio]`, so dbt build-skips it by capability there (REQ-01 Q3). Prerequisites:
6bis.1, REQ-01.

**Code-complete, hardware run open** (CC1101-01: AC12/AC13 not yet run on a T-Embed);
side-loaded with `dbt deploy`, in no profile. CLAUDE.md's status table has no row for this section or for §6bis yet; adding
them is a follow-on.

### WIFISCAN-01

**`wifiscan` — a read-only WiFi scanner and 2.4 GHz channel analyser**
([spec](specs/SPEC-wifiscan-01-wifi-analyser-app.md)). One row per BSSID, hidden SSIDs included,
sortable by RSSI, SSID or channel; a channel view (AP count and strongest RSSI on channels 1-13);
a detail view; auto-refresh and active/passive scan, all reachable by intents through the action
menu. It never touches the radio: it starts `wifi_daemon` on demand and sends it the new
`SURVEY [PASSIVE]` verb, which publishes `/tmp/state/wifi_survey` (ADR 044), so it holds no NET
permission. The daemon calls the new kernel export `duneos_wifi_survey()` (per-BSSID records with a
DuneOS-owned auth enum, legacy table only, no ABI bump); `duneos_wifi_scan`, `SCAN`, `wifi` and
`iw` are unchanged. It declares `capabilities: [display, wifi]` and `requires: {wifi: true}` (the
new `wifi` marker token). Ships in `cardputer-full` (SD) and `t-embed-gfx` (flash).
Prerequisites: CTRL-01, REQ-01, INPUT-02. Verification: `test_wifiscan_model` (host),
`test_wifi_capability.py` (pytest), `idf.py build` and `dbt buildall` on both boards.

**Code-complete, hardware run open (AC12-AC15)**: the launch-and-navigate runs on the CardPuter
and the T-Embed, the 2-minute auto-refresh run while associated, and the `wifi_daemon` stack
figure after 10 `SURVEY` cycles.

---

### Phase 26 — OSAL and scheduler portability

**Swapped with the former Phase 26 (native VFS).** Reason: the OSAL is a smaller API surface, unblocks `dbt sim` sooner, validates the abstraction on 2 Espressif arches (Phase 28) before the riskier VFS rewrite, and provides the primitives (mutex, sem) the native VFS will use in Phase 27.

**Status: IN PROGRESS — the OSAL seam and the staged ABI migration (S1–S4) are all merged and board-validated ([ADR 050](docs/adr/050-osal-boundary.md); OSAL-01, `specs/SPEC-osal-s1-seam.md`). The core purge of `freertos/*.h` and `esp_heap_caps.h` (OSAL-02) is landed in code and waits on its two-board hardware run; PicoLibc (OSAL-03) and WiFi-blob confinement (OSAL-04) remain — see "Associated migrations".** Delivered as 4 independently-mergeable stages, risk rising last:
- **S1 — Introduce the seam (merged).** `duneos/osal.h` + `osal_freertos.c` as thin pass-throughs, wired into the kernel build; nothing calls them yet (dead-but-compiled). No ABI bump. Proves AC1 (header parses standalone), AC2 (cardputer `idf.py build` clean), AC8 (`pytest` green).
- **S2 — Route the core through OSAL (merged).** task.c, supervisor.c, init.c, klog.c, vfs_dev.c, vfs_tmp.c and loader.c's mutex call OSAL; direct primitives removed from those files (AC3 grep empty). Signatures still `esp_err_t`. No ABI bump (still 3). osal.h gained ISR critical-section wrappers (`osal_critical_enter_isr`/`_exit_isr`) for vfs_dev's select-notify ISR. CI builds all 4 boards + qemu-smoke were the S2 gate; host-side AC3 grep and AC8 pytest passed.
- **S3 — Migrate the 6 public signatures + ABI bump (merged; both boards validated).** `task.h` (1: `duneos_task_create`) and `supervisor.h` (5: `duneos_load_fn_t`, `duneos_run_fn_t`, `duneos_supervisor_init`, `_launch`, `_launch_policy`) → `int`/-errno, `esp_err.h` dropped from both headers, loader's `duneos_loader_load`/`duneos_loader_run` and every core caller (supervisor.c, init.c, api.c, symbols.c) converted, api.c dispatch-table casts removed, `DUNEOS_ABI_VERSION` 3→4 (`0.4.0`). Binary-compatible (esp_err_t is `typedef int`); apps declaring `required_abi_version: 1` still load under the loader's `>` rule and rebuild against ABI 4 in CI. **AC9 — the LEG-37 two-board hardware gate — satisfied**: T-Embed (PSRAM) interactive run/exit, no leak, no canary/WDT; CardPuter (no-PSRAM) boot + supervisor spawn/reap (`'splash' exited (code 0)`), no leak, no canary/WDT.
- **S4 — Host backend + host tests (merged).** `osal_pthread.c` (the POSIX-pthread backend, `#ifndef ESP_PLATFORM`, excluded from the ESP-IDF kernel build) + `tests/host/test_osal_{sem,queue,mutex}.c` wired into the host Makefile `TESTS` and picked up by `dbt test` (which runs `make -C tests/host test`). No ABI bump. Proves AC7 (`make -C tests/host` passes on gcc) and AC8 (`pytest` green).

Abstract FreeRTOS behind a clean interface. **DuneOS does not reimplement a scheduler** — FreeRTOS stays the scheduler on every target that supports it. The OSAL lets targets without native FreeRTOS (the Linux simulator, future architectures) use an alternative implementation. **API frozen by ADR 002, 003, 004 — do not deviate without a new ADR.**

- [x] **`duneos_osal.h`** (shipped as `kernel/duneos_kernel/include/duneos/osal.h`, S1/S2, OSAL-02): task (plus `osal_task_current`/`_name`/`_stack_high_water`, `osal_core_id`, `osal_yield_from_isr`), mutex, sem, queue, time, critical-section (incl. ISR), `osal_panic_print`, the stack-overflow handler hook and — new in OSAL-02 — a software timer (`osal_timer_*`, needed by the supervisor's WDT tick) and the memory primitives `osal_mem_alloc`/`_calloc`/`_realloc`/`_aligned_alloc`/`_free`/`_info` with `OSAL_MEM_INTERNAL`/`EXTERNAL` (ADR 003) plus `EXEC`/`DMA`/`ANY`/`BYTE` classes for the kernel's own pools and accounting. Host-tested by `test_osal_mem`. This went beyond the single alloc/free pair the OSAL-02 spec named: the supervisor and the loader also realloc, calloc, over-align, take an executable pool and read heap statistics, and the spec's grep criteria forbid `heap_caps_*` there.
- [x] **`freertos_osal.c`** (shipped as `osal_freertos.c`, S1): the FreeRTOS backend, built into the ESP-IDF kernel. Re-used across Xtensa + Espressif RISC-V; RP2040 SMP is Phase 29.
- [x] **`pthread_osal.c`** (shipped as `osal_pthread.c`, S4): POSIX-pthread backend (`#ifndef ESP_PLATFORM`), host-tested (`test_osal_{sem,queue,mutex}.c`). Wiring it into a real `dbt sim` target is Phase 28.5.
- [ ] **WiFi blob confinement**: isolate the Espressif WiFi blob dependency behind the FreeRTOS OSAL `.c` (the FreeRTOS callbacks and structs the blob expects stay there).

**Associated migrations — purging `freertos/*.h` and `esp_heap_caps.h` from the kernel core**:

> **Status (OSAL-02, code landed; board gate AC7 still open).** `freertos/*.h` is gone from
> `supervisor.c`, `task.c`, `symbols.c`, `vfs_dev.c`, and `heap_caps_*`/`esp_heap_caps.h` from
> `supervisor.c`, `symbols.c`, `vfs.c`, `loader.c`, `drv_fb_st7789.c`. Remaining, each its own slice:
> `drv_wifi.c` (`esp_heap_caps.h`, WiFi-blob confinement = OSAL-04), PicoLibc not yet vendored
> (OSAL-03), `loader.c` still includes `freertos/*.h` for `xTaskGetStackStart`/`portSTACK_GROWTH`.
> Phase 26 is "code-core complete" once the LEG-37 two-board run of OSAL-02 passes.

- [x] **`task.h`, `supervisor.h`**: public `esp_err_t` signatures migrated → `int` (-errno) in S3; `esp_err.h` dropped from both headers.
- [x] **`supervisor.c`, `task.c`, `symbols.c`, `klog.c`, `api.c`** — done in OSAL-02. `vApplicationStackOverflowHook` now lives in `osal_freertos.c` and calls the supervisor's handler through `osal_set_stack_overflow_handler`; the WDT tick is an `osal_timer_t`.
- [x] **`esp_rom_printf` → `osal_panic_print()`**: done — `supervisor.c` and `loader.c` no longer call `esp_rom_printf`; `osal_panic_print` (ESP-IDF → `esp_rom_printf`, host → `stderr`) is in `osal.h` and used in the crash paths. No `klog_e()` fallback, as required.
- [x] **`vfs_dev.c`, `vfs_tmp.c`** — done in OSAL-02. Note: `esp_vfs.h` stays, Phase 27 removes it.
- [x] **`drv_fb_st7789.c`**: PSRAM framebuffer through `osal_mem_alloc(size, OSAL_MEM_EXTERNAL)`, its lock an `osal_mutex_t`. On a board with no PSRAM `OSAL_MEM_EXTERNAL` now falls back to internal RAM instead of failing (the driver is only enabled on PSRAM boards).
- [x] **`duneos_loader/src/loader.c`** — heap part done: app data pool → `OSAL_MEM_EXTERNAL` then `OSAL_MEM_INTERNAL`, ESP32 staging scratch → internal, exec pool → `osal_mem_aligned_alloc(…, OSAL_MEM_EXEC)`.
- [ ] **`loader.c` — `soc/soc.h`**: memory map constants (used by the internal range checks). Decision: (a) expose the ranges through a new `duneos_memmap_t` struct provided by arch.cmake (preferred), or (b) an arch-specific mini-header `hal_memmap.h`. To be settled at the start of the phase. Concerns only `loader.c` today.
- [x] **Reword the `task.h:8-10` comment** "FreeRTOS abstraction" → "OSAL abstraction".
- [x] **OSAL-02 board gate (LEG-37)** — board run 1, 2026-12-14 (main `fc8c2e7`): CardPuter and T-Embed, no leak, no canary/WDT.

**Libc prerequisite — PicoLibc in `third_party/`**:

Up to this phase it is `esp_libc` (an ESP-IDF component) that provides PicoLibc and its syscall stubs. As soon as `pthread_osal.c` is implemented for the Linux simulator, there is no ESP-IDF left to provide the libc. That is the **mandatory trigger point** for bundling PicoLibc:

- [ ] **`third_party/picolibc`**: git submodule (the same strategy as cJSON/LittleFS). Compiled for the current target by the toolchain plugin.
- [ ] **`tools/dbt/toolchain/esp_idf.py`**: remove the implicit dependency on `esp_libc` — pass the PicoLibc include path and linker script explicitly through the plugin.
- [ ] **Multi-SDK coherence**: the pico-sdk provides newlib (not PicoLibc) — slightly different `stdio`/`errno` behaviours. Use the bundled PicoLibc on **every** target (decision recorded by this phase, validated by Phase 29).

---

### Phase 27 — VFS rework and network stabilisation

**Status: NOT STARTED in-tree — do not close before Phase 20 (TLSF) and Phase 26 are at 100 %.** Two first slices exist as *draft, hardware-gated* PRs and are deliberately held, not merged: **net-n3** (#89, the kernel owns the WiFi `struct netif`, dropping `esp_netif`; ABI-neutral) and **net-n4** (#90, `poll()` on `/dev` + `vfs.h` → `int`/-errno, ABI → 6). `third_party/lwip` is not yet vendored. Nothing here lands until the two earlier phases are honestly complete.

**Swapped with the former Phase 27 (OSAL).** Reason: see Phase 26. The native VFS needs the OSAL primitives (a mutex for the VFS global structures, a sem for the `poll`/`select` wait queues), so it cannot be written before.

Prepare the network stack before facing the WiFi decoupling. **API frozen by ADR 001 and 005 — -errno codes, documented path conventions.**

**Remaining hardware DHI migrations** (the only ones still on `driver/spi_master.h` after Phase 24a):

- [ ] **`vfs.c` SD init**: replace `driver/spi_master.h` + `driver/gpio.h` (the SD card's SPI bus init) with `hal_spi.h` + `hal_gpio.h` — the implementations already exist, migration only.
- [ ] **`display/st7789_hw.c/.h`**: replace `driver/spi_master.h` with `hal_spi.h` — `spi_device_handle_t` types encapsulated in the implementation, the public header purged of `esp_err.h`.

**Network architecture** — frozen by [ADR 013](docs/adr/013-network-architecture.md): POSIX sockets + vendored lwIP + a per-medium HAL (`hal_wifi.h` ≠ `hal_eth.h`) + lwIP's `struct netif` directly as the registry. No `duneos_netif_t` wrapper. No `esp_netif`.

**Vendoring lwIP**:

- [ ] **`third_party/lwip` git submodule**: stop using the lwIP shipped by ESP-IDF. Compiled for the current target by the toolchain plugin. Decision recorded by ADR 013; the same stack everywhere = the same behaviour, the same DNS resolver, the same API. A prerequisite for Phase 29 (the RP2040 has its own lwIP through the pico-sdk, to be substituted).
- [ ] **`tools/dbt/toolchain/esp_idf.py`**: remove the implicit dependency on the ESP-IDF `lwip` component; link the compiled `third_party/lwip` explicitly.

**Network HAL (split per medium, ADR 013)**:

- [x] **`kernel/duneos_kernel/include/duneos/hal_wifi.h`**: pure C interface — `hal_wifi_init/scan/connect_sta/disconnect/start_ap/get_rssi/set_event_cb` + `hal_wifi_tx_packet` + an RX callback. No esp_wifi / cyw43 type. **N1 (2026-12): header + `arch/xtensa_esp32s3/hal/hal_wifi.c` backend landed dead-but-compiled — no caller yet. N2 (2026-12, done): `drv_wifi.c` now routes active scan / STA associate / plain disconnect / RSSI read through this seam (`hal_wifi_scan`/`connect_sta`/`disconnect`/`get_rssi`) and uses OSAL for every critical section, signal and timeout — all direct FreeRTOS primitives removed (`specs/SPEC-net-n2-drv-wifi-osal.md`, ABI-neutral). esp_netif / esp_event / the ip_info handler / esp_wifi_stop / get_mac / the survey scan stay raw until N3.**
- [x] **`kernel/duneos_kernel/include/duneos/hal_eth.h`**: MAC control — `hal_eth_init/tx/set_rx_cb/get_stats`. **Exists**, implemented in `arch/xtensa_esp32/hal/hal_eth.c` by the kincony-A16 board work — see the RMII bullet below, which already said so. Its backend is still `esp_netif` + esp_eth; **what remains in this phase is the rewrite onto vendored lwIP + `struct netif`, not the header.**
- [x] **`kernel/duneos_kernel/include/duneos/hal_phy.h`**: MDIO abstraction — `hal_phy_read/write/get_link`. **Exists**, implemented in `arch/xtensa_esp32/hal/hal_phy.c`, dispatching across LAN8720 / KSZ8081 / RTL8201 / IP101 at runtime (`kernel/duneos_kernel/idf_component.yml:20-35` gates the four PHY components on `target == esp32`). Same caveat as `hal_eth.h`: delivered, pre-Phase-27 backend.
- [x] **`arch/xtensa_esp32s3/hal/hal_wifi.c`**: wraps esp_wifi + esp_event as the ESP-IDF backend. **N1 (2026-12): landed with the header above, dead-but-compiled.**

**Link-layer drivers**:

- [ ] **`kernel/duneos_kernel/src/drivers/net/wifi_esp.c`**: rewrite the current `drv_wifi.c` — uses `hal_wifi.h` (no more direct `esp_wifi`), registers an lwIP `struct netif` with a `linkoutput` callback, bridges packet rx_cb → `netif->input()`.
- [ ] **`drv_raw80211.c`**: stays functionally identical (802.11 injection bypassing the IP stack). Migrated to `hal_wifi.h` only for the shared initialisation config bits.
- [ ] **Loopback `lo`**: created at kernel init through native lwIP. Useful for tests without hardware ([[ADR-012]]).
**Network configuration API** (replacing the Linux ioctl/netlink mess):

- [ ] **`duneos_netif_set_ip/set_dns/get_status/list`**: header `kernel/duneos_kernel/include/duneos/netif.h`. Consumed by apps + `apps/system/bin/ifconfig`.
- [ ] **`duneos_netif_wait_ip()`**: reimplemented on top of `struct netif` flags + `osal_sem`. Same public symbol.

**Native VFS**:

- [ ] **`vfs.h`**: migrate the 6 public `esp_err_t` signatures → `int` (-errno). Debt inherited from Phase 24.
- [ ] **Native `duneos_vfs`**: replace `esp_vfs.h` in `vfs.c`, `vfs_dev.c`, `vfs_tmp.c` — natively handles `poll()`/`select()` and sockets through wait queues built on `osal_sem`. **Interim delivered 2026-06-06** (Phase 24.12): `select()` on `/dev` fds through the `esp_vfs` bridge (`start_select`/`end_select` in `vfs_dev.c` + a per-driver `readable` callback). The native rewrite will replace that bridge; `poll()` on `/dev` is still to be done (esp_vfs has no `poll`).
- [ ] **VFS sockets**: route the BSD calls to lwIP through the new internal stack.
- [x] **Userspace GPIO IRQ**: `GPIOCHIP_SET_IRQ` **delivered 2026-06-06** (2026 sprint) — arms a line for edge detection, `gpio_event_t` events read through `read()` on `/dev/gpiochip0`, `select()`-able. Linux gpio chardev line-events model ([ADR 019](docs/adr/019-linux-device-interface-semantics.md)). Did not need to wait for the native VFS.

**RMII Ethernet** (optional, depends on the availability of a target board):

- [x] **ESP32 MAC (not the S3)**: the **kincony-A16** reference board delivered (`feature/kincony-a16`). Arch `xtensa_esp32`, LAN8720 PHY, `arch/xtensa_esp32/hal/hal_eth.c` + `hal_phy.c`, kernel driver `/dev/eth0` (`drv_eth.c`), `duneos_eth_get_info` + `ifconfig` eth0. Hardware-validated: 100M FD link → DHCP → IP in ~3 s. **Pre-Phase-27 backend = `esp_netif` + esp_eth** (will be rewritten on vendored lwIP + `struct netif` here).
- [ ] **Gap: `duneos_netif_wait_ip()` does not cover Ethernet.** The current implementation (`drv_wifi.c`) only listens to the WiFi event group; an `IP_EVENT_ETH_GOT_IP` does not wake the waiters. An app blocking on "network up" through that API therefore does not see the eth (workaround: query `/dev/eth0` / `duneos_eth_get_info`). The clean fix is the `wait_ip` reimplementation on top of the `struct netif` flags above; in the interim, have `hal_eth.c`'s `IP_EVENT` handler signal the same event group.

---

### Milestone — Finished Xtensa product 🟣 GATES PHASE 28 AND THE PUBLIC RELEASE

**Owner decision, 2026-12-12/13.** No non-Xtensa port (Phase 28 onward), no first public release
and no launch posts (Reddit, Discord, later Hacker News) until this milestone is closed. Reason:
know what the HAL really is, and what a port must rewrite, before attacking another architecture.
Phase 28.5 (ESP-IDF decoupling) stays out of it: only Phase 29 needs it.

1. **Finish Phases 20, 26 and 27.**
   - [x] TLSF-02 — a pool for captured runs (`specs/SPEC-tlsf-02-captured-pool.md`): board run 2026-12-14.
   - [ ] TLSF-01 board runs AC11/AC12 (Phase 20).
   - [x] OSAL-02 — `freertos/*.h` and `esp_heap_caps.h` out of the last core files
     (`specs/SPEC-osal-02-core-purge.md`): board run 1, 2026-12-14.
   - [ ] N3 (kernel owns the WiFi `struct netif`, #89) and N4 (`poll()` + `vfs.h` → `int`/-errno,
     #90), both hardware-gated (Phase 27).
2. **Power management**, pulled forward from Phase 31.
   - [~] **PWR-01 — screen off on inactivity**: backlight off + ST7789 `SLPIN`, wake on any input.
     DELIVERED (host/pytest gates); board run 2026-12-14: the idle knob works, darkness and wake need a human; board run open ([spec](specs/SPEC-pwr-01-screen-off-idle.md),
     [ADR 051](docs/adr/051-screen-idle-policy.md)); two-board run (CardPuter, T-Embed, 60 s) pending.
   - [ ] **PWR-02 — automatic light sleep** (`CONFIG_PM_ENABLE` + tickless idle). Blocked by the
     polled keyboard/encoder and by USB-Serial-JTAG/CDC dropping in light sleep: needs Phase 31's
     input ISR first.
   - [ ] **PWR-03 — "sleep" menu entry / button** = deep sleep, wake on an RTC GPIO; wake is a
     reboot. The CardPuter's matrix keyboard cannot wake the chip, a dedicated button can.
   - [ ] **Wake locks** (`PM_LOCK_CPU`, `PM_LOCK_DISPLAY`), moved from Phase 31.
3. **Settings and look.**
   - [ ] SETTINGS-03..07 (§4sexies).
   - [~] **System-wide theme**: DELIVERED by SETTINGS-02 (code and host gates; board runs in §6).
     The choice is the persisted `theme` pref (ADR 054): `ui_create()` and `ui_icon_theme()`
     resolve it once per process, Settings saves it, the launcher, `iconcache` and `drview`
     follow. Palettes: the owner's landing-site palettes (5 palettes × dark/light) plus `dune`
     (brand navy/orange/sand), the default — owner decision 2026-12-15; the eleven palettes
     shipped with ICONS-02. Left: apps already running keep their theme until restarted (no
     live broadcast).
   - [ ] SETTINGS-08 — wallpaper.
   - [~] **ICONS-03 — prototype of the on-device SVG icon renderer, judged on host**
     ([spec](specs/SPEC-icons-03-svg-render-prototype.md)): nanosvg's rasterizer (11 KB measured on
     xtensa `-Os`; full nanosvg is 33 KB plus unexported libm and soft double, rejected) + a path-only
     parser, single precision. Host PNGs of style B (dark tile, category-colour border and Material
     glyph) at the carousel's exact sizes, 2 themes, both panels. Owner decision 2026-12-14.
   - [ ] **ICONS-02 — SVG icons rendered once per size and theme, cached on the SD**
     ([spec](specs/SPEC-icons-02-svg-icon-cache.md)): `icon_svg` in the manifest (path subset,
     ≤ 2 KB, ≤ 8 shapes, theme-role fills); dbt prerenders `/sd/share/icons/<theme>/<size>/`; a
     one-shot `iconcache` bin renders what is missing on the device; the carousel blits 1:1, the
     launcher never contains the renderer; generic `application` icon as the only fallback.
     Owner validated style and sizes 2026-12-15; eleven themes, `dune` by default. Code
     delivered (renderer `tools/iconproto` shared with dbt's `iconrender` and the `iconcache`
     bin, ABI unchanged); **board visual check on M and T pending (§6)**. Follow-up
     (RELEASE-04): the SD tree built by `dbt release` and `dbt system deploy` holds the
     icon cache of the `apps_flash` and `apps_sd` apps; the `data:` trees (e.g.
     `i2cscope/*.scn`) are not in the release zip yet.
4. **Close the open board validations.**
   - [ ] 24.7 — recovery pin (SAFE-01 criterion 13; AC16 passed 2026-12-14, AC13 needs a human holding the side key).
   - [ ] 24.14 — input intents, criteria 18/19 of `specs/SPEC-input-portability.md`.
   - [x] 24.9.5 — `run test_crash` returns to the prompt without restarting the shell (2026-12-14).
   - [ ] AUDIO-01 — board runs AC17-AC20 (`specs/SPEC-audio-01-i2s-audio.md`); AC19 partial 2026-12-14, the audible tone needs a human.
   - [~] **BRICK-01 — no board ends up unrecoverable without opening it**
     ([spec](specs/SPEC-brick-01-no-unrecoverable-board.md)): task-watchdog panic, explicit
     interrupt watchdog and print-and-reboot (project-wide), the reset reason logged at boot, and a
     `dbt system check/build/flash` rule that a TinyUSB profile keeps `reboot download` reachable.
     Kernel liveness sections (`liveness.c`, `liveness_guard.c`) reboot the board when one elementary
     hardware operation makes no progress for its own budget (one SD command through the host's
     `do_transaction`, which also covers FatFS, app I/O and the USB MSC sectors; one CDC TX flush;
     5 s each): a task **blocked** forever is invisible to the idle-only task watchdog.
     `CONFIG_DUNEOS_LIVENESS_TEST_HOOK` (default n) ships the board-run blocking hook.
     DELIVERED (host gates), board run open (§6).
   - [~] **SD-BUSY-01 — the PC and the board share the SD card through MTP**
     ([spec](specs/SPEC-sd-busy-01-quiet-sd-while-host-owns.md)): MSC hands the PC raw sectors, so
     the board must stop using `/sd` meanwhile (seen 2026-12-14: `sdmmc_read_blocks failed (0x103)`
     every ~2.5 s). Owner decision 2026-12-14: the board must keep using its SD; MTP makes the
     board the only FAT owner, the PC goes through it ([ADR 052](docs/adr/052-usb-file-transfer-is-mtp-not-msc.md)).
     `usb.mtp` is the default on both boards; `usb.msc` stays an explicit, exclusive option.
     The responder (`mtp.c`: handle table, datasets, VFS mapping) is host-tested
     (`tests/host/test_mtp.c`); the TinyUSB transport (`drv_usb_mtp.c`, a class driver) compiles and
     links for the T-Embed but has **never run on a board**, and the CardPuter is not yet built:
     [`docs/dev/usb-mtp.md`](docs/dev/usb-mtp.md) "Not yet verified" lists what the first board run
     has to confirm (RAM cost included). Board run open (§6).
   - [~] **USB-04 — the T-Embed shows its SD card as a USB drive, safely**
     ([spec](specs/SPEC-usb-04-tembed-usb-drive-safe.md)): USB-03 was reverted after a freeze in a
     bulk MSC write. The MSC sector callbacks are now DuneOS's own (`drv_usb_msc_io.c`, linked over
     esp_tinyusb's with `--wrap`): one sector transfer takes the SD command-stream lock with a 1 s
     bound and answers the host with a CHECK CONDITION (NOT READY on a timeout, MEDIUM ERROR on an SD
     error) instead of silence, and a failed write reaches the host on that command; device-side SD
     commands fail (as `EIO`) from the host's first sector transfer until the bus is
     unconfigured (an eject is not seen); the SD command timeout is 2 s so sdspi's busy spin
     cannot trip the task watchdog. **Open item (Q3):** the `-EBUSY` the spec asks of app-facing
     `/sd` calls is not delivered: it needs `api.c`/`symbols.c` to call `duneos_vfs_path_busy()`,
     outside this spec's file scope. The investigation is in
     [`docs/dev/usb-msc-shared-spi.md`](docs/dev/usb-msc-shared-spi.md). OTG is the T-Embed default
     (owner decision 2026-12-14): `usb_shell` on the CDC port in every `t-embed-*` profile, no JTAG
     auto-reset (`reboot download`, or the knob at reset). DELIVERED (host/build gates), board run
     open (§6).
5. **Phase 24.12 moves here** — app-facing contracts must break before a public `.dap` catalogue
   exists, not after.
   - [ ] **SPI → spidev**: `struct spi_ioc_transfer`, `SPI_IOC_MESSAGE(n)`, one node per bus+CS
     instead of `SPI_SET_CS`. Users to migrate: `sdk/display/libst7789.c`, `sdk/radio/libcc1101.c`.
   - [ ] **UART → termios**: the UART driver has no ioctl today, its baud rate is fixed at build.
   - [ ] **evdev / fbdev review** against the Linux models.
6. **Flash minimal, assets on SD.**
   - [~] `.dr` images (splash logo, launcher icons, wallpapers) and non-essential apps move to SD.
     Flash keeps only boot-critical apps: the board's shell, splash, launcher, the input / battery /
     log / wifi daemons, settings, and small `bin/` commands (`reboot`, `usbmode` included).
     ASSETS-01 ([`specs/SPEC-assets-01-flash-minimal-sd-assets.md`](specs/SPEC-assets-01-flash-minimal-sd-assets.md)):
     DELIVERED (host/build gates), **board run open** (both boards, with and without SD). Owner answers: flash
     also keeps `application.dr` at each carousel size (ICONS-02; the category icons moved to the SD cache), the `wifi` app, and `bqinfo`/`bqprov` on the
     BQ27220 boards; wallpapers will live under `/sd/share/`.
   - [x] Flash stays self-sufficient without SD: the launcher lists `/bin`, `/sd/bin` and `/sd/apps`
     together (flash copy wins a name clash), looks every icon up SD-first with a flash / initials
     fallback, and the splash logo is `/sd/etc/splash/logo.dr` with the procedural mark (SPLASH-01)
     as the fallback.
   - [~] `t-embed-gfx` fits its 1 MiB sysbin again (it did not: LittleFS metadata,
     pre-existing). Fixed by ASSETS-01 (assets moved to SD, not a larger `_SYSBIN_SIZE`); CI's
     `dbt system size` step gates every profile. The flash run is in the pending-board-runs list.
7. **T-Embed SD reliability.**
   - [~] Boot logs `sdmmc_send_cmd returned 0x108` with a good card (fix delivered, see SD-01 below). Not the power rail
     (`main/main.c` raises `BOARD_POWERON`, GPIO15, 50 ms before the VFS). Suspect:
     `duneos_vfs_mount_sd()` (`kernel/duneos_kernel/src/vfs.c`) initialises the shared SPI2 bus and
     mounts without first driving the sibling chip-selects high (display CS 41, CC1101 CS 12). Fix:
     bspgen emits the other CS pins of a shared bus, the mount drives them high first. Kernel +
     board change → LEG-37 two-board run.
   - [~] SD-01 ([`specs/SPEC-sd-01-shared-spi-cs.md`](specs/SPEC-sd-01-shared-spi-cs.md)): DELIVERED
     (host/build gates, `DUNEOS_SD_SIBLING_CS_PINS` + deselect before `spi_bus_initialize`); board run
     open — board run 2026-12-14: three warm boots OK on both boards; still open, human only: power-off boots and the `subghz_replay` CC1101 probe.
8. **Release flow.**
   - [~] LEG-23 first: the version source (`DUNEOS_VERSION_STRING`, no separate `VERSION` file) and `CHANGELOG.md` are delivered by RELEASE-01; the first tag (`v0.5.0`) is pushed by the maintainer after RELEASE-02 merges.
   - [~] `dbt release`: one merged flashable `.bin` per board (esptool `merge_bin`, offset 0) and an
     ESP Web Tools `manifest.json` — DELIVERED by RELEASE-01 ([spec](specs/SPEC-release-01-version-and-dbt-release.md)); board run 2026-12-14: the merged `.bin` boots on both boards; open, human only: the launcher catalogue check.
   - [~] A web-flash page on the existing GitHub Pages site (Chromium-only, Web Serial) — DELIVERED by RELEASE-02 ([spec](specs/SPEC-release-02-online-flash.md)): full install and update, online but not announced; board run open.
   - [~] **RELEASE-04 — the release ships the SD tree, image conversion happens on the PC**
     ([spec](specs/SPEC-release-04-sd-tree-in-zip.md)): one staged SD tree (apps, `etc/splash/logo.dr`,
     icons) zipped as `-sd.zip` and copied by `system deploy`; the web-flash user got the procedural
     splash because the logo was not in the zip; a card dropped mid-deploy crashed `_convert_etc_pngs`.
     DELIVERED by RELEASE-04; board run open.
   - [~] A downloadable `.dap` catalogue for SD — written by `dbt release` (RELEASE-01), published as `sd.zip` per board (RELEASE-02 [spec](specs/SPEC-release-02-online-flash.md); RELEASE-04 [spec](specs/SPEC-release-04-sd-tree-in-zip.md) added the icons and the splash logo to it); board run open.
   - [~] RELEASE-03 ([spec](specs/SPEC-release-03-flash-page-selector.md)): the web-flash page becomes one form (board / version / mode) over a generated `flash/index.json`, every release laid out under `flash/<version>/<board>/`; board run open. Pages grows by about one board-set per release; a cap or pruning rule is left for when it nears the Pages limit.
   - [~] A tag-triggered GitHub Actions release workflow — DELIVERED by RELEASE-02 ([spec](specs/SPEC-release-02-online-flash.md)); runs when the maintainer pushes `v0.5.0`, board run open.
   - [~] `docs/user/flashing.md` points at the web flasher instead of saying it is planned — DELIVERED by RELEASE-02 ([spec](specs/SPEC-release-02-online-flash.md)).
9. **Exit criterion — the port inventory.**
   - [x] Every remaining ESP-IDF / Xtensa touchpoint in the kernel, the SDK and dbt: where it is,
     behind which interface, and what the P4 port must rewrite. Phase 28 opens when this list is
     complete; the list becomes Phase 28's plan. DELIVERED by PORT-INV-01
     ([spec](specs/SPEC-port-inv-01-port-inventory.md)): [`docs/dev/port-inventory.md`](docs/dev/port-inventory.md),
     gated by `dbt port-inventory --check`.

### Pending board runs — one grouped hardware session

Owner policy, 2026-12-13: specs merge on green CI and their hardware runs are done together. The
2026-12-14 session (main `fc8c2e7`, CardPuter and T-Embed, headless over serial) closed what it could;
what remains is mostly human-only. A run is recorded in the spec's own row, which then becomes `[x]`.
M = M5Stack CardPuter, T = LilyGo T-Embed CC1101. Each row is a LEG-37 run: no stack-overflow or
end-of-stack watchpoint report, no watchdog reboot.

| Spec | Board | What is still open |
| --- | --- | --- |
| PWR-01 ([spec](specs/SPEC-pwr-01-screen-off-idle.md), ADR 051) | M + T | The idle knob works. Still to see: dark 60-62 s after last input, idle launcher and a drawing app; any key/detent/button wakes it; the waking input is swallowed in the launcher; no garbage after wake. **Also re-check `drv_fb_st7789` on T** (launcher, waves and gfx_demo draw, screen-off/on keeps the content). |
| SAFE-01 criterion 13 / 24.7 | T | Hold the side key at boot: the recovery pin reaches the shell console (`usb_shell` on the T-Embed since USB-04; criterion 16 passed on `jtag_shell`, before it). |
| AUDIO-01 AC17-AC20 ([spec](specs/SPEC-audio-01-i2s-audio.md)) | M + T | AC19 partial. The audible `tone`; T display after cold and warm boot; second `/dev/dsp` open gets `EBUSY`. |
| SD-01 ([spec](specs/SPEC-sd-01-shared-spi-cs.md)) | M + T | Warm boots passed (3 each). Power-off boots; T `subghz_replay` CC1101 probe. |
| RELEASE-01 ([spec](specs/SPEC-release-01-version-and-dbt-release.md)) | M + T | The merged `.bin` boots. Catalogue `.dap` files copied to SD show up in the launcher. |
| RELEASE-02 ([spec](specs/SPEC-release-02-online-flash.md)) | M + T | After the maintainer pushes `v0.5.0`, from Chromium on the live page: full install erases without asking and boots to the launcher with `DuneOS 0.5.0 (ABI v5)` in klog (M enters download mode as the page says); `sd.zip` unzipped at the SD root shows its apps and the DuneOS splash logo in the launcher; an update with "Erase device" unticked keeps the saved WiFi network and a changed setting, with no `/data mount failed` in klog. |
| MAGIC-05 ([spec](specs/SPEC-magic-05-adc-calibrated-mv.md)) | M | `battery` read 4192 mV against 3864 mV earlier: compare with a multimeter, on battery and on USB (+-50 mV). |
| DBT-FLASH-01/02 | Windows | The `COMn` port check on a Windows host. |
| TLSF-01 AC11/AC12 ([spec](specs/SPEC-tlsf-01-pool-ownership.md)) | M (AC11); M + T (AC12) | `test_pthread` spawned with `heap_size`: `heap_used` back to 0, `internal_free` within 64 B. Ten boots and handoffs of launcher/tetris/wifi/radar with no corruption; stack high-water marks recorded. |
| 24.14 criteria 18/19 ([spec](specs/SPEC-input-portability.md)) | T, M | T: rotary direction and one notch per item. Both: the vkbd vs the line editor. |
| ICONS-02 ([spec](specs/SPEC-icons-02-svg-icon-cache.md), ADR 023 addendum) | M + T | After `dbt system deploy`: the launcher shows the style-B icons, 56/36/28 px on M and 64/40/32 px on T, drawn 1:1 with no scaling artefact, crisp on both panels. Delete one `/sd/share/icons/dune/<size>/<name>.dr`: the generic icon shows, `iconcache` runs in the background and the icon appears. Plugged to a PC (USB host owns the card): `iconcache` writes nothing. Check at least one dark and one light theme (`ui_icon_theme_set`). |
| SETTINGS-02 ([spec](specs/SPEC-settings-02-persisted-preferences-theme.md), ADR 054) | M + T | (a) Pick a non-default theme in Settings: Settings re-themes at once. (b) Back in the launcher the bars and carousel use the new palette; icons come from `/sd/share/icons/<theme>/<size>/`, or `iconcache` renders the missing ones and the carousel repaints. (c) After a reboot the theme is still the chosen one. (d) First boot after erasing `userdata`: the theme is `dune`. (e) No `alloc`/`ENOMEM`/stack canary in `klog` across (a)-(c). Also look for unreadable apps that mix literal colours with a light theme, and record the sizes above. |
| ASSETS-01 ([spec](specs/SPEC-assets-01-flash-minimal-sd-assets.md)) | M + T | `cardputer-full` / `t-embed-gfx` with an SD from `dbt system deploy`: splash logo, per-app and category icons read from the SD, SD and flash apps listed together. Card removed: still boots to the launcher, procedural splash, `settings` listed, `reboot` and `usbmode` work. Also confirms `t-embed-gfx` flashes. |
| DUP-02 ([spec](specs/SPEC-dup-02-st7789-shared-layer.md)) | M + T | launcher, waves, gfx_demo: correct colours (red is red), no shifted rows/columns, same orientation as before; CardPuter now also gets `RAMCTRL`. |
| DUP-05 ([spec](specs/SPEC-dup-05-known-yaml-writer.md)) | M | `iw join` adds a network; wifi lists it as known and joins without a psk prompt; add a second and Forget one; after reboot `/data/wifi/known.yaml` is exactly right and wifi_daemon reconnects. Settings' known count matches. |
| DUP-01 criterion 16 | M | The launcher grid before/after the shared ELF reader. |
| BRICK-01 ([spec](specs/SPEC-brick-01-no-unrecoverable-board.md)) | M | `run test_hang` from `usb_shell`: within 10 s the CDC port drops, the board reboots by itself, `usb_shell` answers, `klog` names the task watchdog. The blocking hook (build with `CONFIG_DUNEOS_LIVENESS_TEST_HOOK=y` through menuconfig, create `/sd/.liveness_block`, reboot) reboots within 5 s and `klog` names section `test/hook`; turn the option off afterwards. The CardPuter `flash kernel --build-only` run is a delivery condition (USB drivers do not compile on the T-Embed). `run test_crash` returns to the prompt with no reboot; `test_hardening` step 4 is killed with code 125, no reboot. No spurious reboot: 2 min idle in the launcher, app launches from flash and SD, a 1 MB `cp` on `/sd`, a 20 MB MSC copy. |
| USB-04 ([spec](specs/SPEC-usb-04-tembed-usb-drive-safe.md)) | T | Flash `t-embed-release` over JTAG one last time (`dbt flash kernel` + `dbt system flash`). With the launcher on screen, the PC copies a file of at least 20 MB to the drive and reads it back with an identical checksum; then `reboot download` from the CDC shell and `dbt flash kernel` + `dbt system flash` reflash the board. No button press, no disassembly, no watchdog reboot in `klog`. |
| USB-04 | M | A 20 MB MSC copy and its read-back still work (regression of the shared MSC code: `--wrap` callbacks, SD command-stream lock). No stack-watchdog report. Superseded in the default config by SD-BUSY-01: only meaningful with `usb.msc` set. |
| SD-BUSY-01 ([spec](specs/SPEC-sd-busy-01-quiet-sd-while-host-owns.md)) | T + M | CardPuter build, then enumeration on both boards (the transport has never run: [`docs/dev/usb-mtp.md`](docs/dev/usb-mtp.md) "Not yet verified"). The PC opens the board over MTP and copies a 20 MB file to `/sd` and back with an identical checksum. During the copy the launcher still lists SD apps, an SD app launches, and the board writes a file under `/sd`. No sdmmc error in the CDC console, no watchdog reboot. `reboot download`, then reflash, without touching the board. |
| SETTINGS-03 ([spec](specs/SPEC-settings-03-board-info.md)) | M + T; `kincony-A16` | `cat /board.info`: `version: 0.5.0`, the four keys at 1/1/1/1; About shows the kernel version. M with `battery_daemon` stopped: Battery "service off"; no card: Storage `/sd` "no card". LEG-37: the display-less boot path writes more through the 128 B buffer, the frame to re-measure and run on `kincony-A16` too. The T-Embed kernel build passes with no warning; the CardPuter build is pending. Q9 `.text` bound re-baselined (+504 B over `main`, +2140 B over the spec literal): product-owner sign-off pending. Frame on the T-Embed: 864 B, same as `main`; the display-less frame is to re-measure. |

Closed by the 2026-12-14 run (no longer listed): OSAL-02 board run 1, TLSF-02, TLSF-03, STACK-01,
SHELL-02, TMPFS-01..03, LOADER-01, SUP-03/03b/03c, DBT-FLASH-01/02 (bar Windows), 24.9.5, LEG-35, DUP-07/08.

Further open runs stay with their own entries: the INPUT-02/03a/03b/03c acceptance criteria, ENC-01 and
ENC-02, SETTINGS-01 AC9-AC14, the launcher categories (LAUNCH-01), BQ27220 on the T-Embed, and
the other board-gated items of §6bis and §6ter.

---

### Phase 28 — Espressif RISC-V ports: ESP32-C6 + ESP32-P4

**Depends on the Finished Xtensa product milestone** (above): it opens when that milestone's port inventory is complete, and that inventory ([`docs/dev/port-inventory.md`](docs/dev/port-inventory.md)) is its plan.

**Goal: validate that `arch/*/arch.cmake` really works on a second ISA.** The ESP32-C6 and ESP32-P4 are RISC-V but stay under ESP-IDF — same build system, new arch. If something breaks, it is a gap in the abstraction, not in the tooling.

**Unifying the `arch.cmake` guards** — foundations laid in Phase 24, what remains is the non-ESP-IDF use:

- [x] **`DUNEOS_ARCH` variable introduced**: the triple guard (`CONFIG_IDF_TARGET_ARCH_XTENSA` + `IDF_TARGET_ARCH` + `DUNEOS_ARCH`) is already in place in `arch/xtensa_esp32s3/arch.cmake`. The CLAUDE.md documentation describes the pattern to reproduce for new arches.
- [ ] **Check the guard outside ESP-IDF**: test that a non-ESP-IDF toolchain plugin (Phase 29) can indeed activate an arch by setting only `DUNEOS_ARCH=<value>` before the configure step.

**Prerequisite: modularise the loader AND the exception handler (debt inherited from Phase 24)** — blocking before adding a second arch, otherwise all the ISA-specific code gets duplicated:

- [ ] **`duneos_arch_ops_t` interface**: define in `kernel/duneos_loader/include/duneos/arch_ops.h` a struct `{ int (*apply_reloc)(void *base, const Elf32_Rela *r, ...); const char *arch_name; }` that the arch registers through `duneos_loader_register_arch_ops(&ops)`. loader.c becomes arch-agnostic.
- [ ] **Extract the Xtensa logic from `loader.c`** into `arch/xtensa_esp32s3/reloc/loader_reloc_xtensa.c` (the stub has existed since Phase 24 but was never filled in — around 150 lines to move: R_XTENSA_32, R_XTENSA_SLOT0_OP, R_XTENSA_ASM_EXPAND, R_XTENSA_DIFF8/16/32 + the `apply_slot0_op` helper).
- [ ] **`duneos_arch_exception_t` interface**: define in `kernel/duneos_kernel/include/duneos/arch_exception.h` a struct `{ void (*install_handler)(int core_id, void (*on_crash)(int slot_id, uint32_t cause, uint32_t pc, uint32_t sp)); }`. The supervisor registers its `on_crash` callback once; the arch takes care of installing the real ISA-specific handler that unpicks the XtExcFrame / `mcause` / Cortex-M Fault status.
- [ ] **Extract the Xtensa exception handler from `supervisor.c`** into `arch/xtensa_esp32s3/exception/exc_xtensa.c`: `xt_set_exception_handler`, `xt_exc_handler`, `XtExcFrame`, `EXCCAUSE_*`, `XCHAL_EXCCAUSE_NUM`, the `app_exception_handler` helper and its dispatch through PS.INTLEVEL. supervisor.c keeps only the generic `on_crash` callback, which talks about slots (not CPU frames).
- [ ] **Update `arch/xtensa_esp32s3/arch.cmake`**: add `loader_reloc_xtensa.c` + `exception/exc_xtensa.c` to `DUNEOS_KERNEL_SRCS`. Likewise for `arch/riscv32/arch.cmake` when it is filled in (`reloc/loader_reloc_riscv.c` + `exception/exc_riscv.c`).
- [ ] **Validation**: `dbt flash kernel --build-only` on the CardPuter passes with the reloc + exception code in the arch files, not in loader.c / supervisor.c. Crash test (Phase 20 `test_hardening`): the crashing app is still intercepted and the slot killed cleanly.

**ESP32-C6 (RISC-V, RV32IMC)** — the RISC-V arch is then trivial to add because loader.c has been neutralised:

- [ ] **`arch/riscv32/arch.cmake`**: fill it in — `DUNEOS_KERNEL_SRCS` (HAL + loader_reloc_riscv) + ESP-IDF RISC-V `DUNEOS_KERNEL_REQUIRES`. Guard: `DUNEOS_ARCH STREQUAL "riscv32"`.
- [ ] **`arch/riscv32/hal/hal_*.c`**: 6 ESP32-C6 HAL files through ESP-IDF. APIs often identical to Xtensa except the ADC (different unit/channel on the C6).
- [ ] **`arch/riscv32/reloc/loader_reloc_riscv.c`**: **extract**, do not implement — the RISC-V relocations already work. `apply_riscv_reloc()` lives in `kernel/duneos_loader/src/loader.c:735` and covers `R_RISCV_32`, `CALL`/`CALL_PLT`, `PCREL_HI20`/`PCREL_LO12_I`/`_S`, `HI20`/`LO12_I`/`_S`, with the full constant table at `lib/elf/include/duneos/elf.h:89-108`, plus `NONE`/`RELAX`/`ALIGN` as no-ops.
  (`R_RISCV_BRANCH` and `R_RISCV_JAL` are named in `elf.h` but not in the switch — they are
  intra-section in ET_REL, so `ld -r` resolves them; if one ever reaches the loader it hits the
  `default:` reject, which is the correct outcome.) What this phase owes is the same move as the Xtensa one above: lift them out of `loader.c` into `arch/riscv32/reloc/loader_reloc_riscv.c` behind `duneos_arch_ops_t.apply_reloc`, registered through `duneos_loader_register_arch_ops`. **`arch/riscv32/` today holds only a 24-line comment stub at that path — no `arch.cmake`, no `hal/`** (LEG-24).
- [ ] **`tools/dbt/toolchain/esp_idf.py`**: handle `arch: riscv32` — `riscv32-esp-elf-gcc` compiler prefix, CFLAGS (`-march=rv32imc_zicsr_zifencei`, `-mabi=ilp32`).
- [ ] **`boards/esp32c6-devkitc/board.yaml`** + `bspgen`: the RISC-V reference board.

**ESP32-P4 (RISC-V RV32IMA, dual-core HP + LP)** — added without a new architecture:

- [ ] **`boards/esp32p4-devkitm/board.yaml`**: the board already exists. Validate that `arch: riscv32` + the same toolchain plugin cover the ESP32-P4. Adjust the HAL if ESP-IDF exposes P4 differences (LP core, new peripherals).
- [ ] **Smoke test**: a RISC-V `hello_world.dap` on the C6 and the P4. The loader must reject an Xtensa `.dap` with a clear message.

> **What this phase proves**: an Espressif RISC-V chip = only a new `board.yaml`. `arch/riscv32/` covers the C3, C6, H2 and P4 — no duplication.

---

### Phase 28.5 — ESP-IDF decoupling of the entry point, the build root, and dbt

**Why this phase:** Phase 21 moved `build_kernel`/`flash_kernel`/`monitor` into the toolchain plugin, but five residual ESP-IDF fronts remain on the kernel and dbt side. None of them blocks Phase 28 (which stays fully ESP-IDF, just another ISA). All of them block Phase 29 (the first port outside ESP-IDF). Audit done 2026-05-19.

**Front 1 — Entry point split (`main/` → `kernel/` + `arch/`):**

- [ ] **Extract the SDK-agnostic logic from `main/main.c`** into `kernel/duneos_kernel/src/duneos_main.c`, exposing `void duneos_main(void)` which does: `vfs_init` → `loader_init` → `supervisor_init` → `launch_from_init_yaml` → `wait_all` → `kernel_idle`. No `app_main`, no USB JTAG `console_init`.
- [ ] **`arch/xtensa_esp32s3/entry/entry_esp_idf.c`**: implements `void app_main(void)`, which calls `duneos_main()`. Includes the current USB JTAG `console_init()` (`driver/usb_serial_jtag.h`) — under `#ifndef CONFIG_ESP_CONSOLE_USB_CDC`.
- [ ] **`arch/<arch>/entry/entry_<sdk>.c`** for future ports: pico_sdk → `int main(void) { duneos_main(); return 0; }`; stm32 → likewise.
- [ ] **Remove `main/`**: its `main.c` is empty after the extraction, and its `CMakeLists.txt` (`idf_component_register` + REQUIRES `esp_driver_usb_serial_jtag`) moves to `arch/xtensa_esp32s3/entry/`.

**Front 2 — SDK-agnostic build root:**

- [ ] **Root `CMakeLists.txt`**: today it directly calls `include($ENV{IDF_PATH}/tools/cmake/project.cmake)`. It must dispatch on `board.yaml`'s `sdk:` field. Pattern: read `.duneos_board` → read `boards/<board>/board.yaml` → `include(tools/dbt/toolchain/<sdk>/setup.cmake)`, which takes over the SDK-specific orchestration (project.cmake for ESP-IDF, pico_sdk_init for the pico-sdk, etc.).
- [ ] **Root `sdkconfig.defaults`**: stays, but documented at the top as "ESP-IDF Kconfig fragment — only consumed when sdk: esp-idf in board.yaml". Other SDKs get their equivalent in `tools/dbt/toolchain/<sdk>/defaults.{cmake,h,...}` depending on what they accept.

**Front 3 — dbt audit findings:**

- [ ] **`tools/dbt/setup.py`** (61 ESP-IDF references): it is an IDF install wizard (clone esp-idf, install.sh, export.sh, find_idf_root, build_idf_env, etc.). All the IDF-specific logic moves into `plugin.setup_wizard()`, `plugin.find_toolchain_root()`, `plugin.build_env()` methods. `setup.py` becomes a dispatcher calling the active plugin. The generic logic (`_BOARD_FILE`, `_PORT_FILE`, board/port pickers) stays.
- [ ] **`tools/dbt/tui.py`** (51 references): hardcoded labels `"ESP-IDF v6.0.x"`, `"IDF v6"`, `"echo ~/esp/esp-idf > .duneos_idf"`. Replace with `f"{plugin.SDK} {plugin.version()}"`, `f"echo … > .duneos_{plugin.SDK_SLUG}"`. Every `find_idf_root()` → `plugin.find_toolchain_root()`. The private `_idf_env()` / `_idf_cmd()` functions become `_sdk_env()` / `_sdk_cmd()`, delegating to the plugin.
- [ ] **`tools/dbt/flashimg.py`** (12 references): `_find_esptool()` + a direct esptool call to flash the sysbin partition. On the RP2040 it would be `picotool`; the pattern is identical (binary image → partition offset → flash tool). Delegate: `plugin.flash_partition(image_path, partition_offset, partition_name, port)`. The esp-idf plugin implements it with esptool, the pico-sdk plugin with picotool. `flashimg.py` stays generic: builds the LittleFS image, reads the offset from `partitions.csv`, calls `plugin.flash_partition()`.
- [ ] **`tools/dbt/kernel.py`** (4 references): clean usage through `plugin.find_toolchain_root()` but writes `.duneos_idf` hardcoded (`_IDF_FILE.write_text(...)`). Replace with `plugin.write_toolchain_path_marker(root)`, which knows which per-SDK file to use (`.duneos_idf` for ESP-IDF, `.duneos_pico_sdk` for the pico-sdk).
- [ ] **`tools/dbt/cli.py`** (2 references): just help texts mentioning `idf.py` and `idf_target.txt`. Minor; to be reworded in SDK-agnostic terms.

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

- [ ] **`dbt flash kernel --build-only` stays green** after fronts 1-3 on the 5 current boards (CardPuter, T-Embed, DevKitC, ESP32-C3, ESP32-P4). No regression.
- [ ] **The Phase 29 RP2040 rebuild can start** without touching the kernel core code or dbt — only adding `tools/dbt/toolchain/pico_sdk.py` + `arch/arm_cortex_m/`.

> **Estimated cost**: one week of focused work. Much mechanical refactoring (sed + grep), little design. The real complexity is in the root CMakeLists.txt dispatch (front 2), which mixes two incompatible build systems.

---

### Phase 29 — First non-ESP-IDF port: ARM Cortex-M (RP2040, Pico W)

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
- [ ] **Reroute the display driver off ESP-IDF peripherals (portability debt, found 2026-12-12)**: `kernel/duneos_kernel/src/drivers/display/st7789_hw.c` includes `driver/spi_master.h` + `driver/gpio.h` **directly** instead of going through `hal_spi.h`/`hal_gpio.h`, so it will not compile in standalone (non-ESP) mode even once the RP2040 HAL exists. It is the **only** kernel driver still binding an ESP-IDF *peripheral* API directly — every other driver reaches only `freertos/` (which the OSAL lifts out of the core in Phase 26) or the clean `hal_*.h` seam. Before the first non-ESP build: route its SPI transactions and CS/DC/reset GPIO through the HAL, or give it a per-SOC backend under `arch/*/hal/`. Tracks to [ADR 009](docs/adr/009-driver-boundary.md)'s kernel/arch driver boundary.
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
- [ ] **PCM playback device**: OSS `/dev/dsp` by AUDIO-01 ([ADR 049](docs/adr/049-audio-pcm-device-interface.md)), not an ALSA-lite `/dev/pcm`; code complete, board runs open (AC17-AC20 of [the spec](specs/SPEC-audio-01-i2s-audio.md)); capture is AUDIO-04 (capture).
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

### Phase 33 — Future research

- [ ] **Shared libraries (`.dsl`)**: feasibility study of shared libraries (PIC/GOT) if the need for pooled RAM becomes critical against the simplicity of static linking.
- [ ] **Multi-core support (SMP)**: exploiting the second core on the ESP32-S3 and P4.
- [ ] **Streaming shell pipelines** (threaded model, [ADR 034](docs/adr/034-shell-pipelines-redirection.md)): no scratch file, so a pipe is no longer capped by free RAM on no-PSRAM boards. Until then (TMPFS-02) an oversized pipe fails safely and is reported.
