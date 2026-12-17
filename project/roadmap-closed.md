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

### Phase 17 — Tooling DX (DX First) ✅

Stop writing throwaway tools. Prepare the ground for multiple architectures without touching CMake.

- [x] **Splitting up `dbt.py`**: turned into submodules (`tools/dbt/cli.py`, `builder.py`, `deploy.py`, `toolchain.py`).
- [x] **Application `duneos.yaml`**: replaces `manifest.json`. Fields: `stack`, `heap`, `permissions`, `sources`. `manifest.json` backward compatibility kept for one phase.
- [x] **`init.yaml`**: `/sd/init.json` migrated to `/sd/init.yaml`. YAML parser instead of cJSON in `init.c`.
- [x] **Universal `bspgen.py`**: ESP-IDF dependencies removed; generates pure C `board_config.h` with no `esp_err_t`.
- [x] **dbt TUI**: full-screen btop/ranger-style interface (Textual) — ACTIONS + OUTPUT panels. Flash Kernel, Flash Sysbin, Build All, Build App, Flash SD, BSP Gen, Init Config (`boards/<board>/init.yaml`), board picker, port picker, SD path persistence (`.duneos_sd`).

> **Native simulator** (`dbt.py run --sim`) — deferred past Phase 19, needs a phase of its own.

---
