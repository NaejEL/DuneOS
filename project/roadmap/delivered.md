# Roadmap — delivered phases and closed workstreams

Sections 4 to 4sexies of the former single-file `ROADMAP.md`, moved verbatim by ROADMAP-SPLIT-01. The text of the closed phases, which sat in `project/roadmap-closed.md` until 2026-12-20, is merged back in place. The front page [`ROADMAP.md`](../../ROADMAP.md) links here.

## 4. Phases — delivered and in progress

Phases 17 to 25.6. Everything below this heading is either shipped or actively being built.
The audit debt that sits across it is in [`project/legacy-audit.md`](../legacy-audit.md); the phases still to come are on the front page [`ROADMAP.md`](../../ROADMAP.md) under "Later".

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

- [x] **LittleFS `sysbin` partition** in `partitions.csv` (~1 MB); mounted as the **root** in `vfs.c` (`FLASH_MOUNT_POINT ""`, `vfs.c:42`) — not under a `/flash` prefix.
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
- [x] **Per-app heap**: a spawned app that declares `heap_size` gets a pool carved from the boot-reserved app arena and run by ESP-IDF's `multi_heap`, which is TLSF (`multi_heap.c` calls `tlsf_create_with_pool`). [detail](../roadmap-archive.md#r-001)
- [x] **Syscall validation**: `duneos_supervisor_check_user_ptr` (permissive, source buffers) + `duneos_supervisor_check_app_writable_ptr` (strict, target buffers). [detail](../roadmap-archive.md#r-002)
- [x] **Stack canary** per application task — `sdkconfig.defaults:30`
  `CONFIG_FREERTOS_CHECK_STACKOVERFLOW_CANARY=y` (bottom of every task stack filled with
  `0xa5a5a5a5`, checked at each context switch) and `osal_freertos.c`
  `vApplicationStackOverflowHook()`, which gives the supervisor its chance to kill the app instead
  of rebooting the kernel. LEG-37 later added the hardware watchpoint
  (`CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK`) alongside it, because the canary is only *checked* at
  a context switch and an overflow that reaches the adjacent heap between two switches is already
  gone.
- [~] **TLSF-01 — pool ownership** (spec — **Status: DELIVERED**, i.e. the code is merged; `[~]` until the two **hardware runs AC11/AC12** on T-Embed + CardPuter, after which it is `[x]`): every task of a pooled app, its pthreads and theirs included, allocates from the app's pool; `realloc(NULL, n)` too; a free classifies its pointer (`app_heap.c`, host-tested) and never hands pool or arena memory to `heap_caps_free`; a thread that outlives its app gets `NULL`/`ENOMEM` and no-op frees, by generation. The allocator stays in the kernel ([ADR 008](../../docs/adr/008-memory-fragmentation.md) Pillar 3): there is no userspace allocator to write.
- [x] **TLSF-02 — a pool for captured runs**: **DONE — board run 2026-12-14 (main `fc8c2e7`)**: the pool reclaims a leaking captured bin on the CardPuter (8 KiB) and the T-Embed, `run test_crash` returns to the prompt (spec). [detail](../roadmap-archive.md#r-003)
- [x] **TLSF-03 — the captured pool on PSRAM boards**: **DONE — board run 2026-12-14 (main `fc8c2e7`)**: T-Embed 32 KiB pool in PSRAM, CardPuter 8 KiB unchanged, leaks reclaimed on both (spec). [detail](../roadmap-archive.md#r-004)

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
- [x] **USB CDC (console)**: `drv_usb_cdc.c` — mutex-serialised TX (a single non-blocking `write_flush`, no collision), RX through a ring buffer + semaphore → `/dev/ttyUSB0`. [detail](../roadmap-archive.md#r-005)
- [x] **`console: none`**: `bspgen.py` emits `CONFIG_ESP_CONSOLE_NONE=y` for OTG boards — UART0 stays free for apps. klog is redirected to CDC at runtime through `esp_log_set_vprintf`.

---

### Phase 24 — DHI (DuneOS Hardware Interface) ✅

Isolate the kernel to begin the exit from the Espressif framework. **The scope of this phase is the hardware HAL only**: 6 pure HAL headers (UART/GPIO/I2C/SPI/ADC/time), Xtensa implementation, HW driver migration, multi-arch infrastructure. The complete purge of the other ESP-IDF types (`esp_err_t` in the core headers, FreeRTOS handles, `esp_*` networking) happens *incrementally* in the phases that actually touch those files (26, 27).
- [x] **Hardware DHI headers**: `hal_uart.h`, `hal_gpio.h`, `hal_i2c.h`, `hal_spi.h`, `hal_adc.h`, `hal_time.h` — pure types (`uint32_t`, `int`, standard C callbacks). Zero ESP-IDF dependency.
- [x] **ESP-IDF implementations**: `arch/xtensa_esp32s3/hal/hal_*.c` — ESP-IDF types **internally only**. Conditional compilation through the `arch.cmake` triple guard.
- [x] **HW backend migration**: `drv_uart.c`, `drv_gpio.c`, `drv_i2c.c`, `drv_spi.c`, `i2c_bus.c`, `drv_battery_adc_simple.c` delegate to the HAL. Input drivers (`btn_gpio.c`, `enc_quadrature.c`, `kb_iomatrix.c`) migrated. `dev_driver.h` and `i2c_bus.h` return `int`.
- [x] **Interrupt abstraction**: `duneos_hal_gpio_set_intr()` (kernel-internal use). **Userspace delivery implemented 2026-06-06** (2026 sprint, i2cscope app): `GPIOCHIP_SET_IRQ` arms a line for edge detection, `read()` on `/dev/gpiochip0` returns timestamped `gpio_event_t` — Linux's GPIO chardev line-events model ([ADR 019](../../docs/adr/019-linux-device-interface-semantics.md)). No signal/`poll` required any more for the edge-stream case.
- [x] **Arch in the manifest**: `arch[32]` field in `duneos_app_manifest_t`. The loader rejects cross-ISA `.dap` files. `dbt builder.py` injects `arch` from the toolchain plugin.
- [x] **Numeric IDs in the BSP**: `bspgen.py` emits the SPI host and ADC unit as integers.
- [x] **`arch.cmake` self-selection**: `file(GLOB arch/*/arch.cmake)` + triple guard. Adding an arch = creating a single file, zero changes to the kernel core.

**`esp_err_t` debt in the core headers — spread by target phase (not by a separate "Phase 24b")**:

| Public header | Planned migration | Rationale |
|---|---|---|
| `init.h` (1 fn) | **Pre-25, micro-task** | Calls no ESP-IDF API internally, just POSIX. Trivial isolated migration. |
| `task.h`, `supervisor.h` (4 fns + 2 typedefs) | **Phase 26 (OSAL)** | `xTaskCreate`/`xTaskNotify`/etc. disappear in favour of `osal_*` — the return type changes naturally. |
| `vfs.h` (7 fns) | **Phase 27 (N4, delivered)** | `esp_vfs_register`/`esp_vfs_fat_*`/`esp_vfs_littlefs_*` disappear in favour of native `duneos_vfs_*`. |

**Decided return convention (ADR — see Phase 24.5)**: `int` returning **0** on success, **-errno** on failure (`-ENOENT`, `-EIO`, `-ENOMEM`, `-EINVAL`, …). No dedicated `duneos_status_t` enum. A private `esp_to_errno()` helper during the transition, removed when its calling `.c` migrates.

**Documentation micro-fix to include in the init.h micro-task**:

- Stale comment at `input_ioctl.h:47` (mentions `xTaskGetTickCount() * portTICK_PERIOD_MS` whereas the field is now filled through `duneos_hal_monotonic_us() / 1000`).
- Comment at `task.h:8-10` "FreeRTOS abstraction" — to be reworded as "OSAL abstraction" at Phase 26.

**Driver placement debt** — stemming from [ADR 009](../../docs/adr/009-driver-boundary.md) (kernel/userspace boundary) and [ADR 010](../../docs/adr/010-arch-accelerators.md). Six items. This list reflects the **honest state** (revision 2026-05-20): an item is only marked `[x]` when it is *completely* closed (clean kernel + apps migrated + tests passing).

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

**`docs/adr/` holds 63 ADRs today** (`docs/adr/*.md` minus `README.md`), not 13: ADR 013 to ADR 062 were written after this phase, by the phases and sprints that needed them.

> **Recorded gap, not closed here.** ADRs 025-038 describe work that is delivered and that **no phase in this roadmap accounts for** (see their titles in the ADR index). Redistributing them into the phase structure is a design decision the owner has not taken, so it is not taken here. The gap is the record.

- [x] **ADR 000** — ADR process
- [x] **ADR 001** — `int`/-errno error model (consumed by 26-27)
- [x] **ADR 002** — OSAL API, static-storage handles only (consumed by 26)
- [x] **ADR 003** — memory caps, silent fallback to DRAM (consumed by 26)
- [x] **ADR 004** — task priorities, 5 symbolic levels (consumed by 26)
- [x] **ADR 005** — path conventions, a mandatory flash filesystem (consumed by 25, kernel boot). The kernel mounts it at the root (`vfs.c:42`); the ADR body was corrected to match on 2026-12-13.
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

- [x] **Circuit breaker in the supervisor**: by default a 4th counted exit within 30 s → `breaker_tripped`, restart skipped, klog "circuit breaker tripped, restart disabled". [detail](../roadmap-archive.md#r-006)
- [~] **Hold-key-at-boot fallback**: **implemented, never run on hardware.** `init.c:31-48` `recovery_pin_held()` sets the pin to input with the matching pull, settles it, reads the level; `init.c:181-201` swaps the normal `/init.yaml` + `/sd/init.yaml` chain for `/init.yaml.safe` when it is held. `boards/lilygo-t-embed-cc1101/board.yaml:250` declares `recovery_pin:`, `duneos-bspgen.py:592` translates it (both the shorthand `recovery_pin: 6` and the `{pin, active_low}` form), and `flashimg.py:482` stages the safe image. **`[~]`, not `[x]`**: the whole point of this item is that a button rescues a bricked board, and nothing but a board can prove that. Requires hardware testing — SAFE-01 criterion 13 below.
- [ ] **SAFE-01 — the recovery image reaches a usable console**. Board run 2026-12-14: criterion 16 passes; 13 (side-key hold) needs a human. Found on the T-Embed 2026-12-07: the pin worked, then `cannot open '/bin/usb_shell.dap'` — the safe init was a constant naming `usb_shell`, a CDC shell on a board with no CDC. Code delivered: `flashimg.py:300` `safe_init_app()` derives the shell from `board.yaml` (`usb.cdc.enabled` → `usb_shell`, `console: usb_jtag` → the new `apps/system/jtag_shell` over `/dev/usbserjtag`, explicit `console: uart` → `uart_shell`), adds it to `/bin` when the profile omits it, refuses a `recovery_pin` board with no transport; `usb_shell`/`jtag_shell` declare `usb_cdc`/`usb_serial_jtag` capabilities, so `dbt system check` and staging refuse either on a board that cannot run it, regular `init_flash` entries included. `t-embed-default` and `t-embed-recovery` started `jtag_shell` until USB-04 moved the T-Embed to OTG, since when they start `usb_shell`. Open, board-only: criteria 13 (hold the side key on the T-Embed, `help` + two `ls` on `/dev/ttyACM0` — the first proof that `/dev/usbserjtag` opens through the DuneOS `/dev` mount), 14 (CardPuter regression) and 16 (t-embed-default reaches its shell). The hold-key bullet above becomes `[x]` only when 13 passes.
- [ ] **SHELL-01 — every shell survives the loader's fd-1 rebind across a restart**. Closes SAFE-01's open follow-up (after a restart `open()` could hand a shell fd 1, which the next captured run closed as "stdout", taking the console with it). Code delivered (the loader half, `hold_stdout()` and its per-run `/dev/null` placeholder, was replaced by SHELL-02 and no longer exists): `apps/system/shell_core/shell_fd_guard.c` `shell_open_above_stdio()` is the one copy of the fd 0..2 park, called by `open_target()` and by `usb_shell`, `uart_shell` and `jtag_shell` (SAFE-01's `open_console()` moved there), host-tested by `tests/host/test_shell_fd_guard.c`. Open, board-only (LEG-37 — the loader change sits on the shell's stack): criteria 6 (CardPuter usb_shell `exit`/`ls` rounds), 7 (the same on t-embed-default over `/dev/ttyACM0`) and 8 (CardPuter `test_crash` then `ls`).
- [x] **SHELL-02 — captured stdout keeps working, run after run and restart after restart**. [detail](../roadmap-archive.md#r-007)
- [x] **SHELL-BG-01 — background `run -b` / trailing `&`, and `run` output routed to the shell** (ADR 032 addendum). Delivered on the host and build gates (`test_shell_bg`, `test_shellpipe`); ABI unchanged. Open, board-only (LEG-37, the owner check is on the captured write path): runs B1-B8 passed on both boards 2026-12-18 (§6).
- [x] **SHELL-SPAWN-01 — every shell command is a foreground child in its own task; pipelines stream** ([ADR 059](../../docs/adr/059-shell-spawn-and-wait.md), ABI 7). [detail](../roadmap-archive.md#r-008)
- [x] **SHELL-ARGS-01** (spec): no bin runs without its args [detail](../roadmap-archive.md#r-009)
- [x] **TEMBED-UI-01**: T-Embed UI defects. Apps that stream to fb0 flush each finished update (`tone`, `nfc_read`, `infrared`, `tvbgone`, `subghz_scan`; `test_gfx_apps_flush.py`); the launcher coalesces queued input (`lm_drain`), caches icon resolution (`ui_icon_path_cached`) and logs the true frame cost. Board run open: `launcher.log` frame figures and `tone` on the panel.
- [~] **TEMBED-UI-02** (spec): the T-Embed launcher with `wallpaper:` on no longer reads the card per frame. The wallpaper is decoded once into a screen-sized buffer and the icons into an LRU pixel cache (`ui_icon_cache`), both from a PSRAM pool (`heap_size_psram`, dbt-only manifest field, 765,184 B: wallpaper, a back-buffer the frame is composed in, icons for every app and category; the launcher warms the icon cache while the input is idle and caches "no icon" too, so no frame opens a file; the CardPuter keeps 6,144 B and streams, only the repainted rows). A selection move repaints and presents three rectangles (`ui_carousel_redraw`, `ui_carousel_dirty`, new `gfx_region` / `FB_FLUSH_RECT`), the status-bar repaint is presented on fb0, and the launcher's lines use `dlog_sd()` so a board with no card writes no flash (ADR 038 audit; `wifi_daemon`'s retry line stops at the 60 s backoff cap). `rambudget.py` charges a PSRAM-routed pool to PSRAM. Per-screen `frame:` log with `flush_px` and `sd_opens`. Board runs open: T-Embed first frame and `sd_opens` flat, CardPuter regression, 5 relaunches with no `alloc failed`.
- [~] **UI-ALPHA-01**: the launcher shows the wallpaper through its widgets where it can read the screen back (the T-Embed's back-buffer): translucent bars in a theme role (`bar`, `bar_pct`, `shadow` on every row of `ui_themes_table.h`), labels with no box and a one-pixel shadow, icons with transparent corners. `.dr` format 1 (RGB565 + 4-bit alpha, every format 0 file loads as before), `gfx_blit_alpha` / `gfx_rect_alpha` / `gfx_text_over` (`gfx_alpha.c`, compiled out of the CardPuter launcher), `ui_set_blend` / `ui_set_over`, `dbt img convert --alpha keep`; the SD icon cache is rendered with alpha (a quarter larger; `dbt system deploy` refreshes it) and the launcher's PSRAM pool grows by 134,400 B (ADR 054 and 058 addenda). The CardPuter streams its wallpaper and keeps the solid look. Board runs open: T-Embed look and frame cost (`bg_us`, `bar_us`, `icon_us`, `flush_us` against TEMBED-UI-02's), CardPuter unchanged, owner's look.
- [x] **FULL-01**: `*-full` profiles ship every app that runs on their board (`cardputer-full` gained `tone`, `audio_player`, `radar`, samples, `execbench`; new `t-embed-full`), enforced by `test_full_profiles_ship_every_app.py`. Board run open: `tone` on the CardPuter speaker (AUDIO-01).
- [x] **TWDT-01 — a killed app no longer leaks its select slot** ([ADR 060](../../docs/adr/060-stop-is-a-request.md)). [detail](../roadmap-archive.md#r-010)
- [~] **SHOTS-01** (spec). Board-only. Follow-up: a forced stop waits out an SD I/O section (ADR 060 addendum, 2026-12-16); path operations (`unlink`, `rename`, `mkdir`, `rmdir`, `readdir`, `stat`) on `/sd` still take no section, so a delete inside one can still leave the FAT mutex held: open, board run of the CardPuter kill-while-armed sequence pending.
- [x] **LOADER-01 — an app with an unresolved symbol is refused**. [detail](../roadmap-archive.md#r-011)
- [x] **Guaranteed USB MSC ordering before init**: verified in the `main.c` flow [detail](../roadmap-archive.md#r-012)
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

- [x] **Design: a pool of shared devices keyed by CS pin** — each `spi_bus_slot_t` has a `pool[MAX_DEVICES_PER_BUS]` [detail](../roadmap-archive.md#r-013)
- [x] **First attempt `c74f234` broke the boot** (root cause not identified) → reverted in `ed95012`.
- [x] **Second attempt `b19496b`**: lazy mutex (created on first use instead of in `register_one_bus`) + klog tracing at each step. [detail](../roadmap-archive.md#r-014)
- [x] **Final device test**: g_shell + gfx_demo concurrently OK 2026-05-20.

---

### Phase 24.12 — Aligning the device interfaces on Linux (ADR 019) 🟡 IN PROGRESS

**The three open items moved to the Finished Xtensa product milestone (§6, 2026-12-13).** Spec for the SPI, UART and drift-review items: `specs/SPEC-24-12-spidev-termios.md` (proposed).
**Why**: the `/dev` interfaces (app-facing) must follow Linux semantics, not ESP-IDF vocabulary — so that Linux userspace knowledge and code transpose directly, and to hold to the "partial POSIX layer" goal. ESP-IDF stops at the HAL ([ADR 009](../../docs/adr/009-driver-boundary.md)); the layer above speaks Linux. Decision recorded in [ADR 019](../../docs/adr/019-linux-device-interface-semantics.md). Started during the 2026 sprint (i2cscope app, sniffer).

- [x] **I²C → i2c-dev**: `struct i2c_msg {addr, flags, len, buf}` + `I2C_M_RD`, `I2C_SLAVE`/`I2C_RDWR` ioctls (array of msgs), kernel primitive `i2c_transfer()`. [detail](../roadmap-archive.md#r-015)
- [x] **GPIO events → gpio chardev line-events**: `GPIOCHIP_SET_IRQ` arms an edge, `read()` returns timestamped `gpio_event_t`.
- [x] **`select()` on `/dev`**: `esp_vfs` bridge (`start_select`/`end_select` in `vfs_dev.c`) + a per-driver `readable()` callback; gpio/input wake the waiting selectors. The exported `select` is esp_vfs's `select` (VFS + sockets), no longer the NET-only `lwip_select`. **`poll()` on `/dev` delivered by N4 (2026-12, ABI 8)** as a translation onto this `select()` (`vfs_poll.c`), exported on every board with no permission; a stop request leaves it at the same safe point as `select()`. Board run pending.
- [x] **I²C reinit**: `ioctl(I2C_RESET)` (a DuneOS extension) re-initialises the controller to restore the SCL/SDA mux after a sniffer has taken the pins back as GPIO — changes use without a reboot.
- [~] **SPI → spidev**: `struct spi_ioc_transfer`, `SPI_IOC_MESSAGE(n)`, `SPI_IOC_WR_MODE`/`WR_MAX_SPEED_HZ`/`WR_BITS_PER_WORD`, one node per chip-select (`/dev/spidev<B>.<C>`). Replaced the homemade SPI ioctl and `/dev/spi-N` with no compatibility period; `libst7789` and `libcc1101` migrated. Delivered on the host and build gates (`test_spidev_abi`, `test_spidev_msg`, `test_spidev_nodes.py`); board run open (§6 "Pending board runs"). No ABI bump.
- [~] **UART → termios**: Linux `TCGETS`/`TCSETS` family on `/dev/uart*` and `/dev/ttyGS0` (was `/dev/ttyUSB0`), `<termios.h>` through libdune (`tcgetattr`, `tcsetattr`, `cfsetspeed`, `cfmakeraw`, `tcflush`, `tcdrain`), Linux values, custom rates through `BOTHER`. `libld2450` sets 256000 8N1 itself. Delivered on the host and build gates (`test_termios`); board run open (§6). No ABI bump.
- [x] **input (evdev) / fb (fbdev) review**: every gap is recorded in ADR 019's drift table and in the "Deviations from Linux" blocks of `input_ioctl.h` and `fb_ioctl.h`, each with a now/later decision. Nothing was changed.

---

### Phase 24.13 — Reducing the app ELF section count (ADR 022) ✅

**Why**: apps are ET_REL files produced by `ld -r` with `-ffunction-sections`/`-fdata-sections`, hence one section per function/object (+ its `.rela` twin). The relocatable link GCs nothing, and the loader maps **every** `SHF_ALLOC` section (no GC there either). Two costs: (1) the **section count** explodes — the modular `i2cscope` reached 584 and exceeded `MAX_SECTIONS=512` on 2026-06-06; (2) the **dead code of the libs** (uncalled `ui_*`/`gfx_*` functions) is loaded into the 64 KB IRAM exec pool — the scarcest resource on the CardPuter without PSRAM. `-ffunction-sections` only makes sense with `--gc-sections`, which the app link does not do → today the flag only inflates the count without returning anything. Decision recorded in [ADR 022](../../docs/adr/022-app-elf-section-optimization.md).

**Status**: ✅ closed. The stopgap raised the cap; lever (A) then removed the cause. The measurement, the decision and the implementation all landed.

- [x] **Stopgap 2026-06-06**: `MAX_SECTIONS` 512→1024 in `loader.c` (the `section_bases[]` array is `calloc`ed per app and freed on unload — ~4 B/entry, transient). Unblocks multi-file apps; does not address the cause.
- [x] **Measure**: done on the launcher — **528 sections** with per-function/per-data sections, **18** without (`sdkconfig.defaults:106`). The section-header table the loader reads dropped from ~28 K to <1 K, which is what unblocked the app arena.
- [x] **Choose the lever** (ADR 022): **(A) chosen** — drop `-ffunction-sections`/`-fdata-sections` from the app CFLAGS (free, kills the inflation, loses the granularity of a future GC); (B) real function-level GC (partial link with an entry root — pays the most, riskier); (C) merge the sections through a linker script (`*(.text .text.*)` — fixes the count, keeps all the code).
- [x] **Implement** in `tools/dbt/constants.py` — `CFLAGS_COMMON` (`constants.py:45-46`) carries neither flag, and the comment there records why (`ld -r` does no `--gc-sections`, so per-function sections eliminate nothing and only inflate the loader's per-load transient). No app source changed, no linker script needed. Outcome in `sdkconfig.defaults:100-107`. **Superseded 2026-12-17 (RAM-GC-01):** the `ld -r` no-gc claim was false; Xtensa apps are now garbage-collected from `app_main` (ADR 022 addendum).

### Phase 24.14 — Input portability: intents, not key codes 🟡 CODE COMPLETE, hardware validation open

The launcher dropped every non-`INPUT_EV_KEY` event, so the T-Embed rendered a carousel its rotary could not move. Apps now dispatch on ten intents translated in `sdk/input/libinput.c` from the board's own `ioctl(INPUT_GET_TOPOLOGY)` answer — [ADR 042](../../docs/adr/042-input-intents-in-the-sdk.md). A button declares `intent:` (not `code:`), long-press ships so vocabulary reachability is a board-declaration property, and the on-screen keyboard costs nothing in an app that does not list it. Migrated: launcher, waves, wifi's prompt (then all of wifi, INPUT-02), files, drview and radar (INPUT-03a), snake and tetris through `sdk/game` (INPUT-03c), which stay in the t-embed profile with no keyboard marker.

Flash/RAM cost (criterion 15): launcher +1118 B, waves +1070 B, wifi +2397 B total; `.bss` flat for the two apps that keep their state on the stack. Table and reasoning: the spec's Measurements.

- [~] **INPUT-02 — every wifi action reachable through intents** (ADR 042 amendment 2026-12-08). Tenth intent `INPUT_INTENT_MENU`, long-press only and unreached by the keyboard; the T-Embed knob declares `intent_long: MENU`, `long_ms: 600` — the first `intent_long:` on any board, so VALIDATE there is now release-timed in every app. A short click on a long-capable key still drives the double-click ALT latch (press-to-press gap); a long press neither completes nor anchors one. New pure helpers: `duneos_input_intent_label()` (hint words from the topology) and `sdk/ui/ui_action_menu.c` (wifi's Rescan / Disconnect / Forget on MENU). CardPuter keeps `r`/`d`/`f` and Enter, no menu. Code and host tests done; board runs open.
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
  - [ ] **Follow-up — fire MENU at the `long_ms` threshold, not on release.** Needs `btn_irq.c` (was the `btn_gpio` daemon) to emit REPEAT while a button is held (`libinput` already resolves on the first REPEAT past the threshold); without it nothing marks the 600 ms and the menu appears only when the knob is let go. Deferred by the PO on 2026-12-07.
- [~] **INPUT-03 — the remaining raw readers, ruled app by app** (ADR 042 amendment 2026-12-11). Split in three cycles, in this order.
  - [~] **INPUT-03a — files, drview and radar read intents**. The wheel moves files' list and scrolls its viewer, moves drview's carousel and steps radar's zoom; a press opens (files, drview) or toggles radar's demo mode (Enter does too on the CardPuter, the one addition); BACK returns or quits, and in files without a keyboard it goes to the parent directory and quits from `/`. A latched wheel (double-click) keeps its primary function. Hints come from `duneos_input_intent_label()`. g_shell declares `requires: {keyboard: true}`; bin/input stays a raw diagnostic with no marker. No change under `sdk/input/`, `sdk/ui/`, the kernel or the boards. Code done; board runs open.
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
  - [~] **INPUT-03b — i2cscope reads intents** (ADR 042 INPUT-03b amendment). Every screen reads `<duneos/input.h>`; scan's `reg:` and xfer's `tx:` hex prompts go through `ui_text_entry` (the vkbd below the entry on a board without keys, cleared and kept open after each submit), and the letter commands become MENU action-menu entries on a board without a keyboard: Rescan (scan and scenario lists), Save VCD (sniff), Run again (scenario result). The keyboard keeps its letters; on it the app drops Up/Down in the prompts and Left/Right on the lists, so the only CardPuter difference is the loss of Fn+Backspace forward-delete in the prompts (as in wifi). No change under `sdk/`, the kernel or the boards. Code done; board runs open.
    Size delta vs `86d0b12` (bytes, T-Embed build, `xtensa-esp32s3-elf-size -A`; i2cscope and the SDK files it linked are identical at `1b62114`):

    | app | `.text` | `.rodata` | `.rodata.str1.1` | `.data` | `.bss` |
    | --- | --- | --- | --- | --- | --- |
    | i2cscope | +3836 (under the +4 KiB flag) | +228 | +134 | −4 | +280 |

    `.text` is libinput + libinput_fd, `ui_text_entry`, the vkbd and the action menu, plus the hint builders; `.bss` is the file-scope `duneos_input_t`, two `ui_text_entry_t` and the shared `ui_action_menu_t` (legal: `heap_size: 4096`, so it runs spawned); `.data` −4 is the gone `g_input = -1`. The computed app stack goes from 5312 B to 5504 B.
    - [ ] **AC10** — T-Embed (LEG-37), deployed with `dbt deploy` including `/sd/i2cscope/*.scn`: main menu one notch = one row, press opens, BACK quits; scan lists 0x55 and 0x6B, Hold → Rescan (also after an empty result), a press opens the `reg:` vkbd, `0 4` + OK pushes a hexdump and a second command works, BACK returns twice; xfer `55 r2` logs one green `+`; sniff press captures, BACK stops, Hold → Save VCD writes `/sd/i2csniff-NNN.vcd`, Scan works afterwards; scenario `bq27220.scn` runs, Hold → Run again and Hold → Rescan work. After a double-click the wheel still moves lists by one row; no hint truncated; no reboot, watchdog or stack-watchpoint report. Not run.
    - [ ] **AC11** — CardPuter: (a) tracked `board.yaml`, the no-I2C screen quits on any key that yields an intent; (b) with the local, uncommitted I2C swap of `boards/m5stack-cardputer/board.yaml`, every key behaves as on `1b62114` (except Fn+Backspace in the prompts), hints still say Enter/Esc/R/S, no action menu ever appears. Not run.
    - [ ] **AC12** — both boards: one knob press / Enter opens exactly one screen (main menu, scan address). Not run.
    - Follow-ups: a hex-only vkbd layout (an SDK change, Q3); i2cscope in a T-Embed profile (Q6).
  - [~] **INPUT-03c — snake, tetris and `sdk/game` read intents** (ADR 042 INPUT-03c amendment). `sdk/game` reads `<duneos/input.h>` and hands out one intent per call of its tick-or-input wait, the rest of a fast-spin batch on the next calls; what each intent means is pure code in `sdk/game/game_intents.c`, host-tested by `test_game_intents`. Behaviour per board, the `alt_latch_off` mechanism and the REQ-02 pins are in the spec's Acceptance record. Code done; board runs open.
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
- [x] **PO call — settled 2026-11-13**: the spec's criterion 1 and the first `ui_wave` pan/zoom assignment together inverted waves' arrows on the CardPuter, against criterion 18's "unchanged". [detail](../roadmap-archive.md#r-016)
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
> model ([ADR 023](../../docs/adr/023-app-icon-assets.md) — `icon:` is a name, the `.dr` lives in
> `/share/icons`, not in the `.dap`) came from. **Phase 25.6 is that work**, and it is the only place
> the sprint still matters.

### Phase 25 — dbt system (image recipes & verification) ✅

Profiles (YAML image recipes) under `profiles/`, `dbt system list/use/check/build/flash/deploy/size/diff`, the recovery-path gate and the host-side `dbt shell` runner are delivered (25.1-25.5). The central concept, the sub-phase list and every delivery note are in [the archive](../roadmap-archive.md#s-p25); 25.6 onward stays below.


---

### Phase 25.6 — Demo apps + launcher icons 🟡 IN PROGRESS

**Why**: the demo needs a visual identity (launcher icons) and apps showing that DuneOS is a real OS. `i2cscope` is delivered (✅, 2026-06-06 — scan/xfer/sniff/scenarios, `/dev/logic0`, libsmbus). What remains is the identity + the remaining apps.

**Recommended order** (from the strongest lever to the weakest): **icons → file explorer → games**. Icons are a multiplier (every app added afterwards inherits them, and the launcher is the demo's front door) and they freeze an architectural decision; the explorer is the best "real OS" showcase (VFS, the flash root + /sd, side-loading); the games are the fun cherry on top, the weakest lever.

- [x] **i2cscope** — the I²C Swiss army knife (scan / xfer / Pulseable VCD sniff / SD scenarios). Modular structure (1 file per screen) = the reference layout for multi-screen apps.
- [x] **Per-app icons (ADR 023, freedesktop model)** — standard size **32×32 RGB565**. Delivered. **The shared theme dir is `/share/icons`, not `/flash/share/icons`** — the flash filesystem is the root (`vfs.c:42`):
  - [x] `dbt build`: build-time conversion of `icon.png` → `build/icon.dr` (`build_app_icon`, non-fatal if Pillow is absent). The developer drops in a PNG, that's all. (2026-06-06)
  - [x] `dbt`: icon install — prefers a hand-authored `apps/<app>/icon.dr`, falls back to the build-time `build/icon.dr`, under the manifest's `icon:` name. [detail](../roadmap-archive.md#r-017)
  - [x] launcher: name→file resolution in `sdk/ui/ui_carousel.c` [detail](../roadmap-archive.md#r-018)
  - [x] a generic fallback shipped in the image [detail](../roadmap-archive.md#r-019)
- [ ] **Responsive views (ADR 024)** — the demo runs on the CardPuter **and** the T-Embed without changing the apps. The layout derives from `ui_size()` / `board.info` (`width`/`height`), never from hardcoded pixels. Launcher: icon size derived (48 px focus, scaled previews). ✅; audit/fix of the rest (the `i2cscope` value column at `x=150`, review of `g_shell`/`gfx_demo`/`splash`). ⏳
- [ ] **Graphical file explorer**: tree navigation of the flash root + `/sd` (`opendir`/`readdir`/`stat`), libui `list` + `textview`, hexview for binaries / textview for text, `.dap` launching (loader/launcher tie-in). Reuses the i2cscope modular pattern.
- [ ] **Games**: `snake` + `tetris` (libgfx STREAM + input), `lua` REPL. The weakest architectural lever — demo fun, doable at any time.

#### Salvaged from the 2026 sprint note (deleted 2026-09-06)

That file's only content not recorded elsewhere was its **"In-flight polish (2026-06)" queue** — an
ordered work list whose sequencing rationale existed nowhere else: *each item reuses the foundation
laid by the ones above, and **no item adds an always-on daemon**, because RAM is the binding
constraint on the CardPuter* ([ADR 025](../../docs/adr/025-app-concurrency-ram-limited.md)). That rule
outlives the sprint and is why the WiFi app is on-demand rather than a boot service. Checked
against the tree today:

- [x] **Boot OOM / frugal WiFi buffers** — `sdkconfig.defaults`, [ADR 030](../../docs/adr/030-wifi-frugal-memory.md).
- [x] **Ambient state** — `/tmp/state/*`, `kernel/duneos_kernel/include/duneos/ambient.h`, [ADR 027](../../docs/adr/027-ambient-system-state.md).
- [x] **Status bar widget** — `sdk/ui/ui_statusbar.c`.
- [x] **Modifier lock (Fn/Shift/Opt)** — latched in `apps/system/kb_iomatrix/kb_iomatrix.c`, published to `/tmp/state/kbd`.
- [x] **`wifi` config app** — `apps/user/wifi/`, on-demand join, credentials in `/data/wifi/known.yaml` seeded from `/etc/wifi/known.yaml`. (The sprint note said `/flash/etc/wifi/known.yaml`; both halves of that path were wrong.)
- [~] **`edit` — a minimalist text editor** — EDIT-01 (spec): `apps/system/bin/edit`, `edit <file>` from any shell and from `files` (Enter on a text file); a gap buffer of 16 KiB for files up to 12 KiB, written through `<file>.tmp` and a rename; typing on a keyboard board, line by line through the on-screen keyboard on the T-Embed. Delivered on the host and build gates; board runs open (§6 "Pending board runs"). No ABI bump.
- [x] **`waves` partial rendering** — `gfx_canvas_new`/`_present` in `sdk/display/include/duneos/gfx.h`, [ADR 028](../../docs/adr/028-offscreen-canvas-partial-rendering.md).

Nothing else from that file survived scrutiny. Its icon design (a `.duneos_icon` ELF section plus
`iconconv.py`) is **superseded** by [ADR 023](../../docs/adr/023-app-icon-assets.md), which put the `.dr`
in `/share/icons` and kept it out of the `.dap`; its Lua choice is superseded by
[ADR 035](../../docs/adr/035-micropython-app.md); its two risk rows (the 64 KiB gfx back-buffer, the
captured-app exit killing the shell) became Phases 24.10 and 24.9.5 and CLAUDE.md lessons; the rest
was submission logistics — pitch text, video arc, prize targets — with no engineering content.

> **These last three checkboxes are stale and were not re-scored here, deliberately.** `apps/user/`
> contains `files`, `launcher`, `snake` and `tetris` today, so the explorer and the games clearly
> exist in some form — but "the directory exists" is not the same claim as "the item is closed", and
> this roadmap's own rule (§4, Phase 24 debt) forbids marking `[x]` on anything short of closure.
> Whoever built them should say so. The scripting item drifted too: no `lua` app exists, while
> [ADR 035](../../docs/adr/035-micropython-app.md) picks MicroPython.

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

## 4ter. Semantic duplication — all nine pairs closed (2026-11-11)

The same hardware, wire format or algorithm implemented twice by different code (ST7789, ELF parse, `known.yaml` writer, bspgen/boardgen macros, ...). DUP-01 to DUP-09 are delivered; the survey, the table of pairs, the DUP-01 acceptance figures and the list of areas **not** checked are in [the archive](../roadmap-archive.md#s-4ter). Open: DUP-01 criterion 16 (CardPuter launcher-grid before/after on hardware), DUP-02 board runs, DUP-05 board run.

## 4quater. No magic value in kernel or arch code — HIGH PRIORITY (2026-11-11)

The rule (ADR 015, ADR 018) was written twice and not enforced; a check enforces it. Opened 2026-11-11 after three violations found in one hardware session (a display geometry matching no panel, a declared pin nothing drove, `DETENT_COUNTS 4` in arch code). The full argument, the MAGIC-01 gate design (`tools/dbt/magic.py`, four-clause guard rule, declared blind spots a-g) are in [the archive](../roadmap-archive.md#s-4quater-a).

Owed, each its own cycle:
- **MAGIC-01** — DONE. `tools/dbt/magic.py` + `tools/dbt/tests/test_magic_literals.py`, carried by the pytest gate. A hardware-named `#define` with a constant value passes only under a `DUNEOS_*` guard that repeats the quantity and names every generator-known subsystem the literal names and is not a presence flag; the blind spots (a) to (g) are declared and tested. [detail](../roadmap-archive.md#s-4quater-a)
- **MAGIC-05** — **DELIVERED (host and build gates), board run open** (2026-12-14: battery reading 4192 mV vs 3864 mV earlier, needs a multimeter to judge) (spec), raised by MAGIC-01's first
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
- **MAGIC-02** — DONE (wired 2026-11-13, PR #21; confirmed on hardware 2026-12-07): `encoder.counts_per_detent` → `DUNEOS_ENCODER_COUNTS_PER_DETENT`; the T-Embed declares 2. [detail](../roadmap-archive.md#s-4quater-b)
- **MAGIC-03** — DONE (confirmed on hardware 2026-12-07): `encoder.glitch_filter_ns` → `DUNEOS_ENCODER_GLITCH_FILTER_NS`, T-Embed 5000 ns. [detail](../roadmap-archive.md#s-4quater-b)
- **MAGIC-04** — DONE: the carousel cap (`MAX_APPS 32`) is now visible (`DLOGW` once, trailing `+` on the count). [detail](../roadmap-archive.md#s-4quater-b)
- [~] **ENC-01** — **code and host suite done, hardware runs open**
  (spec). Fast rotation on the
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
  (spec). Not the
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
  Sizes (`.text`+`.literal` 14202 B T-Embed / 14694 B CardPuter, `.bss` 60 B) and the 8 B `.text`
  headroom rationale are in the spec's Measurements.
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
  (spec,
  [ADR 054](../../docs/adr/054-persisted-system-preferences.md)). `duneos_pref_get/set` in libdune
  over `duneos_data_path()` (DATA-01), a `/data/settings/` prefs file, and a fallback when
  `/data` is absent; the `theme` key is the system-wide theme. Prerequisite of 04, 07, 08.
  Code and host gates done; board runs open (§6 "Pending board runs").
  Sizes (Settings `.text`+`.literal` 17990 B T-Embed / 18734 B CardPuter, `.bss` 64 B) and the
  build method are in the spec's Measurements.

- [~] **SETTINGS-03 — `board.info` grows up.** `/board.info` gains `version:` and
  `sd_slot`, `battery`, `wifi`, `backlight` on every board (kernel writes, bspgen emits
  `DUNEOS_HAS_*`, pure formatter `board_info.h`). Settings 0.2.0 tells "no hardware" from
  "service off" / "no card". Code and host tests done; the `.text` bound is now "growth
  <= 1024 B over SETTINGS-01, `.bss` <= 1024 B".
  Sizes (T-Embed `.text`+`.literal` 15838 B on `main` to 16342 B, +504 B; `.bss` 60 B) and the
  LEG-37 `write_board_info` frame (864 B, same as `main`; display-less frame not re-measured)
  are in the spec's Measurements.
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
- [~] **SETTINGS-04 — backlight brightness**
  (spec,
  [ADR 056](../../docs/adr/056-backlight-brightness.md)). `/dev/backlight0` (FB bit, percent 0-100)
  owns the BL line on every board with a `bl_pin`; `board.yaml` `display.backlight` selects
  `pwm` (LEDC behind `hal_pwm`, CardPuter), `pulse` (AW9364, T-Embed) or `switch`; wake restores
  the level. Settings → Brightness saves the `brightness` pref, splash re-applies it before the
  panel lights. Code, host and build gates done on the T-Embed; the CardPuter
  `flash kernel --build-only` and its app figures are a delivery condition, and the board runs
  are open (§6 "Pending board runs"). No ABI bump.
  Sizes, bytes, same convention as SETTINGS-02 (`.bss` stays at most 1024 B). `dbt buildall`
  (symcheck included) passed on the T-Embed with no warning.

  | board | app | `.text`+`.literal` | `.rodata` | `.data` | `.bss` |
  | --- | --- | --- | --- | --- | --- |
  | lilygo-t-embed-cc1101 | settings | 18814 | 3205 | 0 | 64 |
  | lilygo-t-embed-cc1101 | splash | 7772 | 911 | 0 | 8 |
- [~] **SETTINGS-05 — SD eject / format / card info / remount**
  (spec, [ADR 055](../../docs/adr/055-sd-card-administration.md)),
  refusing while fds are open and never freeing a shared SPI bus (the T-Embed's SD owns SPI2's
  init). A `/dev/sdctl` node with four ioctls (no export, ABI unchanged); a pure decision and a
  kernel-wide `/sd` handle ledger in `sd_admin.c`; MTP answers `Device_Busy` while an action runs;
  the Settings "SD card" panel (Settings 0.3.0). Code and host tests done
  (`test_sd_admin`, `test_mtp`, `test_fs_perm`, `test_settings_model`, `test_sd_admin_source.py`);
  board run open (§6).
  - [x] **Follow-up (Q4) — format a card that cannot be mounted**: SDTOOL-01 below.
- [~] **SDTOOL-01 — `sd`, a diskpart-like shell command, and FORMAT on an unmountable card**
  (spec, [ADR 055 addendum](../../docs/adr/055-sd-card-administration.md)):
  `sd info|eject|remount|format|check` in `apps_flash` of every CardPuter and T-Embed profile
  (recovery included), `SDCTL_STATE_UNMOUNTABLE`, `cluster_bytes`, an optional FORMAT label, and a
  FORMAT that brings up, formats and mounts a card that is present but not mounted. Code and host tests
  done (`test_sd_cli`, `test_sd_admin`, `test_settings_model`, `test_sd_admin_source.py`,
  `test_sd_bin_in_profiles.py`); board runs open (§6).
- [~] **PSRAM-EXEC-01 — app code in PSRAM on the T-Embed** (spec,
  [ADR 057](../../docs/adr/057-app-code-in-psram.md)): `psram_app_exec: true`, the default on the T-Embed. Default-on board run passed 2026-12-16. Open (§6): a launcher median of 5 restarts, a like-for-like load-time table, and the LEG-37 run of the load path on `main_task`.
- [~] **PROC-01 — `kill`, and the process tools in every image**
  (spec): `kill <name>...` stops running apps through
  `duneos_supervisor_stop_by_name` (same semantics as `stop`; no kernel change, ABI unchanged), and
  every profile that ships a shell lists `ps`, `kill`, `stop`, `services` and `start`
  (recovery profiles included). `dbt system check` refuses a shell profile without them
  (`system.process_tools_error()`). Code and host tests done (`test_kill_cli`,
  `test_process_tools.py`); board run open (§6). Follow-up: add `ps`, `kill`, `stop`, `start` to the shell's
  `help` list once SHELL-BG-01 has landed.
- [~] **SETTINGS-06 — time.** `settimeofday` export (`DUNEOS_PERM_TIME`, ABI 6), SNTP in
  `wifi_daemon` (`sdk/net/sntp.c`, [ADR 053](../../docs/adr/053-wall-clock-sntp-in-userspace.md)):
  delivered, board runs open on both boards (LEG-37).
  - [ ] timezone pref read by `ui_statusbar` + Settings → Time picker — needs SETTINGS-02.
- [~] **SETTINGS-07 — input prefs** (spec,
  [ADR 042](../../docs/adr/042-input-intents-in-the-sdk.md) amendment). `input.encoder_invert` (`1`
  flips the wheel, relative to `reversed`) and `input.long_ms` (300-2000 ms, keys that already
  have `intent_long`), read by `duneos_input_open()` and applied by the pure
  `duneos_input_apply_prefs()`; any bad value falls back to the board. Settings → Input is
  editable where the board has a wheel or a long key. Every `libinput_fd.c` app declares FS_READ
  (`tvbgone` gained it), gated by pytest. Code and host gates done; board runs open (§6).
  Sizes, bytes, from the ELF section headers of the built `app.elf`, same convention as
  SETTINGS-02 (Settings `.bss` stays at most 1024 B). `dbt buildall` passed on the T-Embed with
  no warning; the CardPuter figures come from `build_single()` driven in-process with that
  board's `board.yaml` (no warning; `tvbgone` skipped there by its `ir` capability).

  | board | app | `.text`+`.literal` | `.rodata` | `.data` | `.bss` |
  | --- | --- | --- | --- | --- | --- |
  | lilygo-t-embed-cc1101 | settings | 19342 | 3309 | 0 | 64 |
  | lilygo-t-embed-cc1101 | launcher | 20000 | 3395 | 0 | 11872 |
  | m5stack-cardputer | settings | 20086 | 3348 | 0 | 64 |
  | m5stack-cardputer | launcher | 20744 | 3434 | 0 | 11872 |
- [~] **SETTINGS-08 — launcher wallpaper**
  (spec, [ADR 054](../../docs/adr/054-persisted-system-preferences.md)
  addendum). The `wallpaper` pref (a bare file name under `/sd/share/wallpapers/`), `sdk/ui/ui_wallpaper.c`
  (resolve once, save, a streamed clipped draw: one row buffer on the stack, no `malloc`), an optional
  `bg_fn` hook on `ui_carousel_t`, the launcher drawing it behind the carousel on both screens (plain
  fallback latched after the first error), a Settings → Wallpaper panel (SD only), and `dbt system
  deploy`/`release` converting `assets/wallpapers/*.png` to panel-sized `.dr` (one sample). Code and
  host gates done; board runs open (§6 "Pending board runs"). No ABI change.
  Sizes, same convention as SETTINGS-02 (summed from the ELF section headers of `app.elf`). Only the
  T-Embed was built: `.duneos_board` names it and the cycle does not switch boards, so the CardPuter
  figures are **not measured**. The launcher's auto-sized stack is 5728 B (own-code worst-case 1696 B,
  the same `draw_at` -> `duneos_image_blit_dr` path as before, wallpaper path 1584 B; `stack_size` stays 5552 as a floor,
  `heap_size` 8192). The launcher's `.bss` grows by 76 B (limit 128), Settings' is 132 B (limit 1024).

  | board | app | `.text`+`.literal` | `.rodata` | `.data` | `.bss` |
  | --- | --- | --- | --- | --- | --- |
  | lilygo-t-embed-cc1101 | settings | 19914 | 3221 | 0 | 132 |
  | lilygo-t-embed-cc1101 | launcher | 20768 | 3440 | 0 | 11948 |
  | m5stack-cardputer | settings | not measured | | | |
  | m5stack-cardputer | launcher | not measured | | | |

- Sleep / screen timeout is PWR-01..03 in the Finished Xtensa product milestone (§6). Not before a phase that does not exist yet: audio
  volume (6bis.3), status LED (a driver phase).

## Moved from the front page, 2026-12-27

Board runs: [board-runs-passed.md](board-runs-passed.md).

- [x] **IDF-611-01**, priority 1: DuneOS moves from ESP-IDF v6.0.1 to v6.1.1 (ABI unchanged). Code and host gates delivered on `factory/idf-611-01`: dbt takes 6.1.x only and activates it without `export.sh`, a full flash, the log off stdout (fd 1 is the bound stdout in 6.1), the DSI VSYNC callback, no SDMMC wrapper, the Kconfig defaults, the pins of `third_party/DEPENDENCIES.yaml`, the companion built with its own 6.0.1. Build proofs done on 2026-12-24: every board builds without a new warning, one `esp_wifi_remote` on the Guition, all `.dap` files identical to 6.0.1. The owner accepted the static RAM cost on 2026-12-24 (M5Stack Core 2576 B of heap and 1360 B of exec pool, CardPuter 176 B, [ledger](../net-ram-ledger.md)). Open: the headless board campaign AC19-AC25 ([row](board-runs-pending.md)).
- [x] **BENCH-FIX-01** (merged with `train/2026-12-24`, board runs passed), priority 1: the Settings menu highlight redraws, a handoff never leaves a dead screen, one network daemon at a time on a no-PSRAM board (ABI unchanged). Code and host gates delivered on `factory/bench-fix-01`: `sm_menu_feed`, a recovery ladder in the supervisor (caller, home app, `recover`, board restart), a two-zone exec pool, a per-daemon stage in `dbt system size`, `net_exclusive` in the wifi, wifiscan and Settings apps, the access point asking its name first. Open: the board runs and the owner's check ([row](board-runs-pending.md)).
- [x] **STOP-FORCE-01** (merged with `train/2026-12-24`, board runs passed), priority 1: the kernel never force-deletes a task inside a kernel section (ABI unchanged). Code and host gates delivered on `factory/stop-force-01`: sections around every export, `duneos_recv` woken by a stop, `getaddrinfo` and the association waits end at a stop, the bound is 15 s without progress then a liveness reboot naming the app, an abort report in the ring (ADR 060 addendum). Board runs AC14-AC17 pending.
- [x] **NET-SEND-01** (merged with `train/2026-12-24`, board runs passed), priority 1: small-block TCP senders run at link speed (ABI unchanged). Code and host gates delivered on `factory/net-send-01`: lwIP is built with `TCP_SNDLOWAT=0` through a compile definition on the lwIP component under `platform/esp_idf/`, so a TCP socket is writable as soon as one byte is free; `test_netmem source` takes a sender mode (`fill`, `block`, `one`). Open: the board runs ([row](board-runs-pending.md)).
- [x] **MAIN-FIX-02**, priority 1: defects of the 2026-12-22 board runs (ABI unchanged). Delivered on `factory/main-fix-02`: `free` writes only what it formatted, the USB CDC console queues every byte and waits for the host within a bounded no-progress window, the shell writes a line and its CRLF at once, the `test_netmem` source fills the send buffer on each wake, a stop ending a thread at a cond wait releases the cond's mutex, the three flaky host tests made deterministic, no `SD_HOST` error line on a Guition remount. Open: the board runs ([row](board-runs-pending.md)).
- [x] **RAM-05** (merged with `train/2026-12-24`, board runs passed), priority 1: the ESP32-S3's idle 48 KB serves the heap and `/tmp` instead of sitting empty. Code and host gates delivered on `factory/ram-05`: the 32 KB bank at `0x3FCF0000` returns to the allocator and is served first, the 16 KB half of a 16 KB data cache stays out of the allocator as a fixed pool of 8 `/tmp` chunks, build and boot checks fail loudly when ESP-IDF changes. Open: the headless board runs (CardPuter largest block, `/tmp`, flash and SD load, T-Embed, Core, Guition, LEG-37) ([row](board-runs-pending.md)).
- [x] **RAM-04**, priority 1: ISR-side code out of IRAM on every ESP-IDF board, plus typed `flash_driver` and `dcache_kb` keys. Code and host gates delivered on `factory/ram-04` (CardPuter -6368 B, T-Embed -6324 B, Core `_iram_end` -5496 B); the CardPuter declares `dcache_kb: 16` (+15924 B, load time unchanged), `flash_driver: rom` is rejected (apps load ~60 % slower). Board runs passed on the CardPuter, T-Embed, Core and Guition; open: the owner's responsiveness check AC16 ([row](board-runs-pending.md)).
- [x] **MAIN-FIX-01**, priority 1: defects of the 2026-12-21/22 headless board runs (ABI unchanged). Delivered on `factory/main-fix-01`: one esptool session on a ROM port for `system flash` with a failure message, a `poll()` stop that completes at a safe point, the `ledring` and `posix-suite` board-script fixes, the tracked run logs and host binaries removed with ignore rules and a gate. Open: the board runs and the AC24 cause ([row](board-runs-pending.md)).
- [x] **PROFILE-GROUPS-02**, priority 2: every profile that ships a shell takes its commands from the `cli-core` group, members declare the capability they need (ABI unchanged). Delivered on `factory/profile-groups-02`: `sh`, `edit`, `companion` and `usbmode` join the group, the Guition gains `sh`, `grep`, `sed`, `head`, `tail`, `find`, `dbt system check` refuses a PSRAM shell with no `sh`, a gate fails on a member named by hand, the T-Embed sysbin is 2 MiB. Open: the board run of `tests/board/profile-groups-02.yaml` on the four default profiles, three boots each ([row](board-runs-pending.md)).
- [x] **WDT-LS-01**, priority 1: a shell loop of spawned bins reset the T-Embed on the task watchdog (ABI unchanged). Delivered on `factory/wdt-ls-01`: the kernel's file and device I/O boundary blocks two ticks when IDLE0 has not run for 1000 ms (`idle_guard`, ADR 060 addendum), the host suite `test_idle_guard`, `tests/board/wdt-ls-01.yaml` (T-Embed) and `wdt-ls-01-cardputer.yaml` (CardPuter); the watchdog is as strict as before. The board runs passed on 2026-12-23 ([row](board-runs-passed.md)): the unfixed reproduction, the fixed run on both boards and the LEG-37 boots (`reboot`s).
- [x] **PROFILE-GROUPS-01**, priority 2: named app groups for image profiles, `{ group: cli-core }` in `apps_flash`/`apps_sd` (ABI unchanged). Delivered on `factory/profile-groups-01`: the one expansion every `dbt system` verb, `dbt release`, the RAM budget, the CI matrix and the profile editor read, the `cli-core` group of the shell's bins, adopted by the M5Stack Core trio (which gains `cp`, `mkdir`, `wc`, `rm`...) and by the four full and release profiles with their sets unchanged. Open: the M5 board run (`tests/board/profile-groups-m5.yaml`) and the owner's OK on any sysbin growth ([row](board-runs-pending.md)).
- [x] **NET-CORE-02a**: one lwIP start for every link, the network layer and sockets on any link (`CONFIG_DUNEOS_NET`), `eth0` on the registry (host only), `SIOCETHTOOL`, `ifconfig` on the Linux faces (**ABI 17**, spec). Code and host gates delivered; board runs on the CardPuter and the T-Embed open (LEG-37, WiFi regression: [row](board-runs-pending.md)).
- [x] **NET-CORE-02b**: `eth0` on the interface registry and DuneOS's own Ethernet driver for the plain ESP32 (EMAC, DMA and PHY without `esp_eth`, [ADR 085](../../docs/adr/085-hardware-layer-on-ll-headers.md)). Runs on the `kincony-A16` since 2026-12-26; the cable and WiFi-beside runs are open ([row](board-runs-pending.md)).
- [x] **SCHED-01**: DuneOS's own scheduler core on the PC, no image change (spec, [ADR 086](../../docs/adr/086-own-scheduler-core.md)). S1-S3 (core, objects and OSAL backend, classes and placement) and S4 (the explorer, 122 mutations, the page-guard build, the figures in [`project/sched-figures.md`](../sched-figures.md)) delivered on the host; CI runs `sched-explore-fast` (bounded explorer, 2 and 3 cores) and `sched-guard`; `sched-explore` (complete up to 2 preemptions, never called exhaustive) and `sched-mutants` run on demand and before any change of `lib/sched` merges. No board runs it.
