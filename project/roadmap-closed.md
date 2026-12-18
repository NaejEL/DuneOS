# Roadmap — closed phases

Full text of phases that are closed, moved out of `ROADMAP.md` so it stays under the
tracked-file size bound (`test_repo_dependencies.py`). Open work stays in `ROADMAP.md`.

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
| `vfs.h` (7 fns) | **Phase 27 (N4, delivered)** | `esp_vfs_register`/`esp_vfs_fat_*`/`esp_vfs_littlefs_*` disappear in favour of native `duneos_vfs_*`. |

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

### Phase 18 — libgfx (display portability) ✅

An app that draws must compile and run identically on the CardPuter (ST7789, no PSRAM) and the T-Embed (ST7789, PSRAM, `/dev/fb0`) with no `#ifdef` in the source.

- [x] **`/board.info`** (+ `/sd/board.info`): YAML file written by the kernel at boot from `board_config.h` (fields: `board`, `display`, `width`, `height`, `fb`; REQ-01 adds `psram` and the boot-measured `heap`, and writes it on display-less boards too).
- [x] **`<duneos/gfx.h>`**: public API — `gfx_open/close/fill/pixel/text/flush/get_info`. RGB565 pixel format, host byte order.
- [x] **`sdk/display/gfx.c`**: a single implementation, **runtime** backend selection in `gfx_open()` — Tier B (`/dev/fb0`, kernel PSRAM framebuffer) if available, otherwise Tier A (`/dev/disp0`, SPI streaming). Drawing goes to a userspace back-buffer; `gfx_flush()` pushes it in one shot.
- [x] **Demo app** `gfx_demo.dap` — draws shapes + text, runs on every board with a display without recompiling the source.

> **Note vs the original design**: the roadmap initially mentioned two separate backend files (`gfx_st7789.c` + `gfx_fb.c`) selected at build time through `.duneos_board`. The implementation chosen is simpler: a single library that sniffs `/dev/fb0` at runtime. Same result (source-level portability), less dbt code.

### Phase 17 — Tooling DX (DX First) ✅

Stop writing throwaway tools. Prepare the ground for multiple architectures without touching CMake.

- [x] **Splitting up `dbt.py`**: turned into submodules (`tools/dbt/cli.py`, `builder.py`, `deploy.py`, `toolchain.py`).
- [x] **Application `duneos.yaml`**: replaces `manifest.json`. Fields: `stack`, `heap`, `permissions`, `sources`. `manifest.json` backward compatibility kept for one phase.
- [x] **`init.yaml`**: `/sd/init.json` migrated to `/sd/init.yaml`. YAML parser instead of cJSON in `init.c`.
- [x] **Universal `bspgen.py`**: ESP-IDF dependencies removed; generates pure C `board_config.h` with no `esp_err_t`.
- [x] **dbt TUI**: full-screen btop/ranger-style interface (Textual) — ACTIONS + OUTPUT panels. Flash Kernel, Flash Sysbin, Build All, Build App, Flash SD, BSP Gen, Init Config (`boards/<board>/init.yaml`), board picker, port picker, SD path persistence (`.duneos_sd`).

> **Native simulator** (`dbt.py run --sim`) — deferred past Phase 19, needs a phase of its own.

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

### Phase 24.13 — Reducing the app ELF section count (ADR 022) ✅

**Why**: apps are ET_REL files produced by `ld -r` with `-ffunction-sections`/`-fdata-sections`, hence one section per function/object (+ its `.rela` twin). The relocatable link GCs nothing, and the loader maps **every** `SHF_ALLOC` section (no GC there either). Two costs: (1) the **section count** explodes — the modular `i2cscope` reached 584 and exceeded `MAX_SECTIONS=512` on 2026-06-06; (2) the **dead code of the libs** (uncalled `ui_*`/`gfx_*` functions) is loaded into the 64 KB IRAM exec pool — the scarcest resource on the CardPuter without PSRAM. `-ffunction-sections` only makes sense with `--gc-sections`, which the app link does not do → today the flag only inflates the count without returning anything. Decision recorded in [ADR 022](docs/adr/022-app-elf-section-optimization.md).

**Status**: ✅ closed. The stopgap raised the cap; lever (A) then removed the cause. The measurement, the decision and the implementation all landed.

- [x] **Stopgap 2026-06-06**: `MAX_SECTIONS` 512→1024 in `loader.c` (the `section_bases[]` array is `calloc`ed per app and freed on unload — ~4 B/entry, transient). Unblocks multi-file apps; does not address the cause.
- [x] **Measure**: done on the launcher — **528 sections** with per-function/per-data sections, **18** without (`sdkconfig.defaults:106`). The section-header table the loader reads dropped from ~28 K to <1 K, which is what unblocked the app arena.
- [x] **Choose the lever** (ADR 022): **(A) chosen** — drop `-ffunction-sections`/`-fdata-sections` from the app CFLAGS (free, kills the inflation, loses the granularity of a future GC); (B) real function-level GC (partial link with an entry root — pays the most, riskier); (C) merge the sections through a linker script (`*(.text .text.*)` — fixes the count, keeps all the code).
- [x] **Implement** in `tools/dbt/constants.py` — `CFLAGS_COMMON` (`constants.py:45-46`) carries neither flag, and the comment there records why (`ld -r` does no `--gc-sections`, so per-function sections eliminate nothing and only inflate the loader's per-load transient). No app source changed, no linker script needed. Outcome in `sdkconfig.defaults:100-107`. **Superseded 2026-12-17 (RAM-GC-01):** the `ld -r` no-gc claim was false; Xtensa apps are now garbage-collected from `app_main` (ADR 022 addendum).

---
