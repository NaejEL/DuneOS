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
  root, `vfs.c:42` `FLASH_MOUNT_POINT ""`; there is no `/flash` prefix), `/sd` (optional FatFS),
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

The full text moved to [`project/roadmap-closed.md`](project/roadmap-closed.md) on 2026-12-18 to keep this file under the tracked-file size bound.

---

### Phase 18 — libgfx (display portability) ✅

Delivered; the full text moved to [`project/roadmap-closed.md`](project/roadmap-closed.md) on 2026-12-18 to keep this file under its size bound.

---

### Phase 19 — Flash storage (boot without SD) ✅

The full text moved to [`project/roadmap-closed.md`](project/roadmap-closed.md) on 2026-12-18 to keep this file under the tracked-file size bound.

---

### Phase 20 — Memory hardening + technical debt 🟡 OPEN (TLSF-01 board runs)

Guarantee that an application cannot crash the system. Purge the accumulated technical debt.

- [x] **Per-app exception handler**: intercept the crash → log to `/dev/klog` → clean unload without a kernel reboot. (`supervisor.c` → `app_exception_handler`).
- [x] **Task WDT**: the supervisor feeds the WDT for the app; kicks the app on timeout.
- [x] **Per-app heap**: a spawned app that declares `heap_size` gets a pool carved from the boot-reserved app arena and run by ESP-IDF's `multi_heap`, which is TLSF (`multi_heap.c` calls `tlsf_create_with_pool`). [detail](project/roadmap-archive.md#r-001)
- [x] **Syscall validation**: `duneos_supervisor_check_user_ptr` (permissive, source buffers) + `duneos_supervisor_check_app_writable_ptr` (strict, target buffers). [detail](project/roadmap-archive.md#r-002)
- [x] **Stack canary** per application task — `sdkconfig.defaults:30`
  `CONFIG_FREERTOS_CHECK_STACKOVERFLOW_CANARY=y` (bottom of every task stack filled with
  `0xa5a5a5a5`, checked at each context switch) and `osal_freertos.c`
  `vApplicationStackOverflowHook()`, which gives the supervisor its chance to kill the app instead
  of rebooting the kernel. LEG-37 later added the hardware watchpoint
  (`CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK`) alongside it, because the canary is only *checked* at
  a context switch and an overflow that reaches the adjacent heap between two switches is already
  gone.
- [~] **TLSF-01 — pool ownership** ([spec](specs/SPEC-tlsf-01-pool-ownership.md) — **Status: DELIVERED**, i.e. the code is merged; `[~]` until the two **hardware runs AC11/AC12** on T-Embed + CardPuter, after which it is `[x]`): every task of a pooled app, its pthreads and theirs included, allocates from the app's pool; `realloc(NULL, n)` too; a free classifies its pointer (`app_heap.c`, host-tested) and never hands pool or arena memory to `heap_caps_free`; a thread that outlives its app gets `NULL`/`ENOMEM` and no-op frees, by generation. The allocator stays in the kernel ([ADR 008](docs/adr/008-memory-fragmentation.md) Pillar 3): there is no userspace allocator to write.
- [x] **TLSF-02 — a pool for captured runs**: **DONE — board run 2026-12-14 (main `fc8c2e7`)**: the pool reclaims a leaking captured bin on the CardPuter (8 KiB) and the T-Embed, `run test_crash` returns to the prompt ([spec](specs/SPEC-tlsf-02-captured-pool.md)). [detail](project/roadmap-archive.md#r-003)
- [x] **TLSF-03 — the captured pool on PSRAM boards**: **DONE — board run 2026-12-14 (main `fc8c2e7`)**: T-Embed 32 KiB pool in PSRAM, CardPuter 8 KiB unchanged, leaks reclaimed on both ([spec](specs/SPEC-tlsf-03-captured-pool-psram.md)). [detail](project/roadmap-archive.md#r-004)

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

Delivered; the full text moved to [`project/roadmap-closed.md`](project/roadmap-closed.md) on 2026-12-18 to keep this file under its size bound.

---

### Phase 23 — The Flipper DX (USB device subsystem) ✅

The ultimate plug-and-play experience.

- [x] **TinyUSB**: composite MSC+CDC on `espressif/esp_tinyusb ^2.0.1~1`. `drv_usb.c` initialises the device stack.
- [x] **USB MSC (mass storage)**: `/sd` exposed for drag-and-drop. `duneos_vfs_get_sd_card()` passes the sdmmc handle to the MSC backend.
- [x] **USB CDC (console)**: `drv_usb_cdc.c` — mutex-serialised TX (a single non-blocking `write_flush`, no collision), RX through a ring buffer + semaphore → `/dev/ttyUSB0`. [detail](project/roadmap-archive.md#r-005)
- [x] **`console: none`**: `bspgen.py` emits `CONFIG_ESP_CONSOLE_NONE=y` for OTG boards — UART0 stays free for apps. klog is redirected to CDC at runtime through `esp_log_set_vprintf`.

---

### Phase 24 — DHI (DuneOS Hardware Interface) ✅

The delivered part (HAL headers, ESP-IDF backends, driver migration, `esp_err_t` debt plan, items #2, #4, #6) moved to [`project/roadmap-closed.md`](project/roadmap-closed.md) on 2026-12-17 to keep this file under the tracked-file size bound. Open items:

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

- [x] **Circuit breaker in the supervisor**: by default a 4th counted exit within 30 s → `breaker_tripped`, restart skipped, klog "circuit breaker tripped, restart disabled". [detail](project/roadmap-archive.md#r-006)
- [~] **Hold-key-at-boot fallback**: **implemented, never run on hardware.** `init.c:31-48` `recovery_pin_held()` sets the pin to input with the matching pull, settles it, reads the level; `init.c:181-201` swaps the normal `/init.yaml` + `/sd/init.yaml` chain for `/init.yaml.safe` when it is held. `boards/lilygo-t-embed-cc1101/board.yaml:250` declares `recovery_pin:`, `duneos-bspgen.py:592` translates it (both the shorthand `recovery_pin: 6` and the `{pin, active_low}` form), and `flashimg.py:482` stages the safe image. **`[~]`, not `[x]`**: the whole point of this item is that a button rescues a bricked board, and nothing but a board can prove that. Requires hardware testing — SAFE-01 criterion 13 below.
- [ ] **SAFE-01 — the recovery image reaches a usable console** (`specs/SPEC-safe-01-recovery-console.md`). Board run 2026-12-14: criterion 16 passes; 13 (side-key hold) needs a human. Found on the T-Embed 2026-12-07: the pin worked, then `cannot open '/bin/usb_shell.dap'` — the safe init was a constant naming `usb_shell`, a CDC shell on a board with no CDC. Code delivered: `flashimg.py:300` `safe_init_app()` derives the shell from `board.yaml` (`usb.cdc.enabled` → `usb_shell`, `console: usb_jtag` → the new `apps/system/jtag_shell` over `/dev/usbserjtag`, explicit `console: uart` → `uart_shell`), adds it to `/bin` when the profile omits it, refuses a `recovery_pin` board with no transport; `usb_shell`/`jtag_shell` declare `usb_cdc`/`usb_serial_jtag` capabilities, so `dbt system check` and staging refuse either on a board that cannot run it, regular `init_flash` entries included. `t-embed-default` and `t-embed-recovery` started `jtag_shell` until USB-04 moved the T-Embed to OTG, since when they start `usb_shell`. Open, board-only: criteria 13 (hold the side key on the T-Embed, `help` + two `ls` on `/dev/ttyACM0` — the first proof that `/dev/usbserjtag` opens through the DuneOS `/dev` mount), 14 (CardPuter regression) and 16 (t-embed-default reaches its shell). The hold-key bullet above becomes `[x]` only when 13 passes.
- [ ] **SHELL-01 — every shell survives the loader's fd-1 rebind across a restart** (`specs/SPEC-shell-01-stdio-fd-guard.md`). Closes SAFE-01's open follow-up (after a restart `open()` could hand a shell fd 1, which the next captured run closed as "stdout", taking the console with it). Code delivered (the loader half, `hold_stdout()` and its per-run `/dev/null` placeholder, was replaced by SHELL-02 and no longer exists): `apps/system/shell_core/shell_fd_guard.c` `shell_open_above_stdio()` is the one copy of the fd 0..2 park, called by `open_target()` and by `usb_shell`, `uart_shell` and `jtag_shell` (SAFE-01's `open_console()` moved there), host-tested by `tests/host/test_shell_fd_guard.c`. Open, board-only (LEG-37 — the loader change sits on the shell's stack): criteria 6 (CardPuter usb_shell `exit`/`ls` rounds), 7 (the same on t-embed-default over `/dev/ttyACM0`) and 8 (CardPuter `test_crash` then `ls`).
- [x] **SHELL-02 — captured stdout keeps working, run after run and restart after restart** (`specs/SPEC-shell-02-captured-stdout-fd.md`). [detail](project/roadmap-archive.md#r-007)
- [x] **SHELL-BG-01 — background `run -b` / trailing `&`, and `run` output routed to the shell** (`specs/SPEC-shell-bg-01.md`, ADR 032 addendum). Delivered on the host and build gates (`test_shell_bg`, `test_shellpipe`); ABI unchanged. Open, board-only (LEG-37, the owner check is on the captured write path): runs B1-B8 passed on both boards 2026-12-18 (§6).
- [x] **SHELL-SPAWN-01 — every shell command is a foreground child in its own task; pipelines stream** (`specs/SPEC-shell-spawn-01.md`, [ADR 059](docs/adr/059-shell-spawn-and-wait.md), ABI 7). [detail](project/roadmap-archive.md#r-008)
- [x] **SHELL-ARGS-01** ([spec](specs/SPEC-shell-args-01.md)): no bin runs without its args [detail](project/roadmap-archive.md#r-009)
- [x] **TEMBED-UI-01**: T-Embed UI defects. Apps that stream to fb0 flush each finished update (`tone`, `nfc_read`, `infrared`, `tvbgone`, `subghz_scan`; `test_gfx_apps_flush.py`); the launcher coalesces queued input (`lm_drain`), caches icon resolution (`ui_icon_path_cached`) and logs the true frame cost. Board run open: `launcher.log` frame figures and `tone` on the panel.
- [~] **TEMBED-UI-02** ([spec](specs/SPEC-tembed-ui-02-launcher-smooth-wallpaper.md)): the T-Embed launcher with `wallpaper:` on no longer reads the card per frame. The wallpaper is decoded once into a screen-sized buffer and the icons into an LRU pixel cache (`ui_icon_cache`), both from a PSRAM pool (`heap_size_psram`, dbt-only manifest field, 765,184 B: wallpaper, a back-buffer the frame is composed in, icons for every app and category; the launcher warms the icon cache while the input is idle and caches "no icon" too, so no frame opens a file; the CardPuter keeps 6,144 B and streams, only the repainted rows). A selection move repaints and presents three rectangles (`ui_carousel_redraw`, `ui_carousel_dirty`, new `gfx_region` / `FB_FLUSH_RECT`), the status-bar repaint is presented on fb0, and the launcher's lines use `dlog_sd()` so a board with no card writes no flash (ADR 038 audit; `wifi_daemon`'s retry line stops at the 60 s backoff cap). `rambudget.py` charges a PSRAM-routed pool to PSRAM. Per-screen `frame:` log with `flush_px` and `sd_opens`. Board runs open: T-Embed first frame and `sd_opens` flat, CardPuter regression, 5 relaunches with no `alloc failed`.
- [~] **UI-ALPHA-01**: the launcher shows the wallpaper through its widgets where it can read the screen back (the T-Embed's back-buffer): translucent bars in a theme role (`bar`, `bar_pct`, `shadow` on every row of `ui_themes_table.h`), labels with no box and a one-pixel shadow, icons with transparent corners. `.dr` format 1 (RGB565 + 4-bit alpha, every format 0 file loads as before), `gfx_blit_alpha` / `gfx_rect_alpha` / `gfx_text_over` (`gfx_alpha.c`, compiled out of the CardPuter launcher), `ui_set_blend` / `ui_set_over`, `dbt img convert --alpha keep`; the SD icon cache is rendered with alpha (a quarter larger; `dbt system deploy` refreshes it) and the launcher's PSRAM pool grows by 134,400 B (ADR 054 and 058 addenda). The CardPuter streams its wallpaper and keeps the solid look. Board runs open: T-Embed look and frame cost (`bg_us`, `bar_us`, `icon_us`, `flush_us` against TEMBED-UI-02's), CardPuter unchanged, owner's look.
- [x] **FULL-01**: `*-full` profiles ship every app that runs on their board (`cardputer-full` gained `tone`, `audio_player`, `radar`, samples, `execbench`; new `t-embed-full`), enforced by `test_full_profiles_ship_every_app.py`. Board run open: `tone` on the CardPuter speaker (AUDIO-01).
- [x] **TWDT-01 — a killed app no longer leaks its select slot** (`specs/SPEC-twdt-01-kill-watchdog.md`, [ADR 060](docs/adr/060-stop-is-a-request.md)). [detail](project/roadmap-archive.md#r-010)
- [~] **SHOTS-01** ([spec](specs/SPEC-shots-01.md)). Board-only. Follow-up: a forced stop waits out an SD I/O section (ADR 060 addendum, 2026-12-16); path operations (`unlink`, `rename`, `mkdir`, `rmdir`, `readdir`, `stat`) on `/sd` still take no section, so a delete inside one can still leave the FAT mutex held: open, board run of the CardPuter kill-while-armed sequence pending.
- [x] **LOADER-01 — an app with an unresolved symbol is refused** (`specs/SPEC-loader-01-unresolved-symbols.md`). [detail](project/roadmap-archive.md#r-011)
- [x] **Guaranteed USB MSC ordering before init**: verified in the `main.c` flow [detail](project/roadmap-archive.md#r-012)
- [x] **`dbt flash sysbin --safe`**: option implemented. Generates a minimal init.yaml (`usb_shell.dap` only, restart: always) and flashes the sysbin. Touches neither the factory partition (kernel) nor anything else.
- [x] **README.md doc**: a "Recovering from a bad init.yaml" section added, describing the circuit breaker + `--safe` flash + the USB guarantee. Hold-key will be documented when the item above is delivered.

> This is NOT an OTA system, nor A/B partitions, nor a custom bootloader. Just the safety nets needed not to brick a board during development. Full OTA is a separate future phase.

---

### Phase 24.8 — `<duneos/board.h>` auto-generated by dbt (ADR 015 Pattern 2) ✅

Closed; the full record is in [`project/roadmap-closed.md`](project/roadmap-closed.md).

---

### Phase 24.9.5 — Captured-app exit semantics (ADR 016) ✅

Closed; the full record is in [`project/roadmap-closed.md`](project/roadmap-closed.md).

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

- [x] **Design: a pool of shared devices keyed by CS pin** — each `spi_bus_slot_t` has a `pool[MAX_DEVICES_PER_BUS]` [detail](project/roadmap-archive.md#r-013)
- [x] **First attempt `c74f234` broke the boot** (root cause not identified) → reverted in `ed95012`.
- [x] **Second attempt `b19496b`**: lazy mutex (created on first use instead of in `register_one_bus`) + klog tracing at each step. [detail](project/roadmap-archive.md#r-014)
- [x] **Final device test**: g_shell + gfx_demo concurrently OK 2026-05-20.

---

### Phase 24.12 — Aligning the device interfaces on Linux (ADR 019) 🟡 IN PROGRESS

**The three open items moved to the Finished Xtensa product milestone (§6, 2026-12-13).** Spec for the SPI, UART and drift-review items: [`specs/SPEC-24-12-spidev-termios.md`](specs/SPEC-24-12-spidev-termios.md) (proposed).
**Why**: the `/dev` interfaces (app-facing) must follow Linux semantics, not ESP-IDF vocabulary — so that Linux userspace knowledge and code transpose directly, and to hold to the "partial POSIX layer" goal. ESP-IDF stops at the HAL ([ADR 009](docs/adr/009-driver-boundary.md)); the layer above speaks Linux. Decision recorded in [ADR 019](docs/adr/019-linux-device-interface-semantics.md). Started during the 2026 sprint (i2cscope app, sniffer).

- [x] **I²C → i2c-dev**: `struct i2c_msg {addr, flags, len, buf}` + `I2C_M_RD`, `I2C_SLAVE`/`I2C_RDWR` ioctls (array of msgs), kernel primitive `i2c_transfer()`. [detail](project/roadmap-archive.md#r-015)
- [x] **GPIO events → gpio chardev line-events**: `GPIOCHIP_SET_IRQ` arms an edge, `read()` returns timestamped `gpio_event_t`.
- [x] **`select()` on `/dev`**: `esp_vfs` bridge (`start_select`/`end_select` in `vfs_dev.c`) + a per-driver `readable()` callback; gpio/input wake the waiting selectors. The exported `select` is esp_vfs's `select` (VFS + sockets), no longer the NET-only `lwip_select`. **`poll()` on `/dev` delivered by N4 (2026-12, ABI 8)** as a translation onto this `select()` (`vfs_poll.c`), exported on every board with no permission; a stop request leaves it at the same safe point as `select()`. Board run pending.
- [x] **I²C reinit**: `ioctl(I2C_RESET)` (a DuneOS extension) re-initialises the controller to restore the SCL/SDA mux after a sniffer has taken the pins back as GPIO — changes use without a reboot.
- [~] **SPI → spidev**: `struct spi_ioc_transfer`, `SPI_IOC_MESSAGE(n)`, `SPI_IOC_WR_MODE`/`WR_MAX_SPEED_HZ`/`WR_BITS_PER_WORD`, one node per chip-select (`/dev/spidev<B>.<C>`). Replaced the homemade SPI ioctl and `/dev/spi-N` with no compatibility period; `libst7789` and `libcc1101` migrated. Delivered on the host and build gates (`test_spidev_abi`, `test_spidev_msg`, `test_spidev_nodes.py`); board run open (§6 "Pending board runs"). No ABI bump.
- [~] **UART → termios**: Linux `TCGETS`/`TCSETS` family on `/dev/uart*` and `/dev/ttyUSB0`, `<termios.h>` through libdune (`tcgetattr`, `tcsetattr`, `cfsetspeed`, `cfmakeraw`, `tcflush`, `tcdrain`), Linux values, custom rates through `BOTHER`. `libld2450` sets 256000 8N1 itself. Delivered on the host and build gates (`test_termios`); board run open (§6). No ABI bump.
- [x] **input (evdev) / fb (fbdev) review**: every gap is recorded in ADR 019's drift table and in the "Deviations from Linux" blocks of `input_ioctl.h` and `fb_ioctl.h`, each with a now/later decision. Nothing was changed.

---

### Phase 24.13 — Reducing the app ELF section count (ADR 022) ✅

Delivered; the full text moved to [`project/roadmap-closed.md`](project/roadmap-closed.md) on 2026-12-18 to keep this file under its size bound.

### Phase 24.14 — Input portability: intents, not key codes 🟡 CODE COMPLETE, hardware validation open

The launcher dropped every non-`INPUT_EV_KEY` event, so the T-Embed rendered a carousel its rotary could not move. Apps now dispatch on ten intents translated in `sdk/input/libinput.c` from the board's own `ioctl(INPUT_GET_TOPOLOGY)` answer — [ADR 042](docs/adr/042-input-intents-in-the-sdk.md). A button declares `intent:` (not `code:`), long-press ships so vocabulary reachability is a board-declaration property, and the on-screen keyboard costs nothing in an app that does not list it. Migrated: launcher, waves, wifi's prompt (then all of wifi, INPUT-02), files, drview and radar (INPUT-03a), snake and tetris through `sdk/game` (INPUT-03c), which stay in the t-embed profile with no keyboard marker.

Flash/RAM cost (criterion 15): launcher +1118 B, waves +1070 B, wifi +2397 B total; `.bss` flat for the two apps that keep their state on the stack. Table and reasoning: [the spec's Measurements](specs/SPEC-input-portability.md#measurements).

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
  - [~] **INPUT-03c — snake, tetris and `sdk/game` read intents** (`specs/SPEC-input-03c-games-wheel.md`, ADR 042 INPUT-03c amendment). `sdk/game` reads `<duneos/input.h>` and hands out one intent per call of its tick-or-input wait, the rest of a fast-spin batch on the next calls; what each intent means is pure code in `sdk/game/game_intents.c`, host-tested by `test_game_intents`. Behaviour per board, the `alt_latch_off` mechanism and the REQ-02 pins are in [the spec's Acceptance record](specs/SPEC-input-03c-games-wheel.md#acceptance-record). Code done; board runs open.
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
- [x] **PO call — settled 2026-11-13**: the spec's criterion 1 and the first `ui_wave` pan/zoom assignment together inverted waves' arrows on the CardPuter, against criterion 18's "unchanged". [detail](project/roadmap-archive.md#r-016)
- [ ] **Follow-up — one place should own the detent ratio.** `hal_encoder.c:28` `#define DETENT_COUNTS 4` sits in arch code no board can override, upstream of and multiplicative with the SDK's `counts_per_step`, so the YAML parameter can only ever divide further: a board whose detent is genuinely 2 raw counts **cannot be expressed at all**. The two backends (PCNT and the GPIO fallback) agree at 4 by coincidence of two independently hardcoded constants, not by design — which defeats this cycle's own goal of one declaration per hardware fact. Make it board-declared (`board.yaml` → bspgen → arch HAL) so one place owns the whole ratio. Spec under-specification, found in verification round 1; deliberately not fixed here.

---

### Phase 24.9 — Kernel-side driver self-registration (ADR 015 Pattern 1) ✅

Closed; the full record is in [`project/roadmap-closed.md`](project/roadmap-closed.md).

### Phase 25 — dbt system (image recipes & verification) ✅

Profiles (YAML image recipes) under `profiles/`, `dbt system list/use/check/build/flash/deploy/size/diff`, the recovery-path gate and the host-side `dbt shell` runner are delivered (25.1-25.5). The central concept, the sub-phase list and every delivery note are in [the archive](project/roadmap-archive.md#s-p25); 25.6 onward stays below.


---

### Phase 25.6 — Demo apps + launcher icons 🟡 IN PROGRESS

**Why**: the demo needs a visual identity (launcher icons) and apps showing that DuneOS is a real OS. `i2cscope` is delivered (✅, 2026-06-06 — scan/xfer/sniff/scenarios, `/dev/logic0`, libsmbus). What remains is the identity + the remaining apps.

**Recommended order** (from the strongest lever to the weakest): **icons → file explorer → games**. Icons are a multiplier (every app added afterwards inherits them, and the launcher is the demo's front door) and they freeze an architectural decision; the explorer is the best "real OS" showcase (VFS, the flash root + /sd, side-loading); the games are the fun cherry on top, the weakest lever.

- [x] **i2cscope** — the I²C Swiss army knife (scan / xfer / Pulseable VCD sniff / SD scenarios). Modular structure (1 file per screen) = the reference layout for multi-screen apps.
- [x] **Per-app icons (ADR 023, freedesktop model)** — standard size **32×32 RGB565**. Delivered. **The shared theme dir is `/share/icons`, not `/flash/share/icons`** — the flash filesystem is the root (`vfs.c:42`):
  - [x] `dbt build`: build-time conversion of `icon.png` → `build/icon.dr` (`build_app_icon`, non-fatal if Pillow is absent). The developer drops in a PNG, that's all. (2026-06-06)
  - [x] `dbt`: icon install — prefers a hand-authored `apps/<app>/icon.dr`, falls back to the build-time `build/icon.dr`, under the manifest's `icon:` name. [detail](project/roadmap-archive.md#r-017)
  - [x] launcher: name→file resolution in `sdk/ui/ui_carousel.c` [detail](project/roadmap-archive.md#r-018)
  - [x] a generic fallback shipped in the image [detail](project/roadmap-archive.md#r-019)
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
- [~] **`edit` — a minimalist nano-style text editor** — EDIT-01 ([spec](specs/SPEC-edit-01.md)): `apps/system/bin/edit`, `edit <file>` from any shell and from `files` (Enter on a text file); a gap buffer of 16 KiB for files up to 12 KiB, written through `<file>.tmp` and a rename; typing on a keyboard board, line by line through the on-screen keyboard on the T-Embed. Delivered on the host and build gates; board runs open (§6 "Pending board runs"). No ABI bump.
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

## 4ter. Semantic duplication — all nine pairs closed (2026-11-11)

The same hardware, wire format or algorithm implemented twice by different code (ST7789, ELF parse, `known.yaml` writer, bspgen/boardgen macros, ...). DUP-01 to DUP-09 are delivered; the survey, the table of pairs, the DUP-01 acceptance figures and the list of areas **not** checked are in [the archive](project/roadmap-archive.md#s-4ter). Open: DUP-01 criterion 16 (CardPuter launcher-grid before/after on hardware), DUP-02 board runs, DUP-05 board run.

## 4quater. No magic value in kernel or arch code — HIGH PRIORITY (2026-11-11)

The rule (ADR 015, ADR 018) was written twice and not enforced; a check enforces it. Opened 2026-11-11 after three violations found in one hardware session (a display geometry matching no panel, a declared pin nothing drove, `DETENT_COUNTS 4` in arch code). The full argument, the MAGIC-01 gate design (`tools/dbt/magic.py`, four-clause guard rule, declared blind spots a-g) are in [the archive](project/roadmap-archive.md#s-4quater-a).

Owed, each its own cycle:
- **MAGIC-01** — DONE. `tools/dbt/magic.py` + `tools/dbt/tests/test_magic_literals.py`, carried by the pytest gate. A hardware-named `#define` with a constant value passes only under a `DUNEOS_*` guard that repeats the quantity and names every generator-known subsystem the literal names and is not a presence flag; the blind spots (a) to (g) are declared and tested. [detail](project/roadmap-archive.md#s-4quater-a)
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
- **MAGIC-02** — DONE (wired 2026-11-13, PR #21; confirmed on hardware 2026-12-07): `encoder.counts_per_detent` → `DUNEOS_ENCODER_COUNTS_PER_DETENT`; the T-Embed declares 2. [detail](project/roadmap-archive.md#s-4quater-b)
- **MAGIC-03** — DONE (confirmed on hardware 2026-12-07): `encoder.glitch_filter_ns` → `DUNEOS_ENCODER_GLITCH_FILTER_NS`, T-Embed 5000 ns. [detail](project/roadmap-archive.md#s-4quater-b)
- **MAGIC-04** — DONE: the carousel cap (`MAX_APPS 32`) is now visible (`DLOGW` once, trailing `+` on the count). [detail](project/roadmap-archive.md#s-4quater-b)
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
  Sizes (`.text`+`.literal` 14202 B T-Embed / 14694 B CardPuter, `.bss` 60 B) and the 8 B `.text`
  headroom rationale are in [the spec's Measurements](specs/SPEC-settings-01-settings-app.md#measurements).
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
  Sizes (Settings `.text`+`.literal` 17990 B T-Embed / 18734 B CardPuter, `.bss` 64 B) and the
  build method are in [the spec's Measurements](specs/SPEC-settings-02-persisted-preferences-theme.md#measurements).

- [~] **SETTINGS-03 — `board.info` grows up.** `/board.info` gains `version:` and
  `sd_slot`, `battery`, `wifi`, `backlight` on every board (kernel writes, bspgen emits
  `DUNEOS_HAS_*`, pure formatter `board_info.h`). Settings 0.2.0 tells "no hardware" from
  "service off" / "no card". Code and host tests done; the `.text` bound is now "growth
  <= 1024 B over SETTINGS-01, `.bss` <= 1024 B".
  Sizes (T-Embed `.text`+`.literal` 15838 B on `main` to 16342 B, +504 B; `.bss` 60 B) and the
  LEG-37 `write_board_info` frame (864 B, same as `main`; display-less frame not re-measured)
  are in [the spec's Measurements](specs/SPEC-settings-03-board-info.md#measurements).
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
  ([spec](specs/SPEC-settings-04-backlight.md),
  [ADR 056](docs/adr/056-backlight-brightness.md)). `/dev/backlight0` (FB bit, percent 0-100)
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
  ([spec](specs/SPEC-settings-05-sd-card-panel.md), [ADR 055](docs/adr/055-sd-card-administration.md)),
  refusing while fds are open and never freeing a shared SPI bus (the T-Embed's SD owns SPI2's
  init). A `/dev/sdctl` node with four ioctls (no export, ABI unchanged); a pure decision and a
  kernel-wide `/sd` handle ledger in `sd_admin.c`; MTP answers `Device_Busy` while an action runs;
  the Settings "SD card" panel (Settings 0.3.0). Code and host tests done
  (`test_sd_admin`, `test_mtp`, `test_fs_perm`, `test_settings_model`, `test_sd_admin_source.py`);
  board run open (§6).
  - [x] **Follow-up (Q4) — format a card that cannot be mounted**: SDTOOL-01 below.
- [~] **SDTOOL-01 — `sd`, a diskpart-like shell command, and FORMAT on an unmountable card**
  ([spec](specs/SPEC-sdtool-01-sd-shell-command.md), [ADR 055 addendum](docs/adr/055-sd-card-administration.md)):
  `sd info|eject|remount|format|check` in `apps_flash` of every CardPuter and T-Embed profile
  (recovery included), `SDCTL_STATE_UNMOUNTABLE`, `cluster_bytes`, an optional FORMAT label, and a
  FORMAT that brings up, formats and mounts a card that is present but not mounted. Code and host tests
  done (`test_sd_cli`, `test_sd_admin`, `test_settings_model`, `test_sd_admin_source.py`,
  `test_sd_bin_in_profiles.py`); board runs open (§6).
- [~] **PSRAM-EXEC-01 — app code in PSRAM on the T-Embed** ([spec](specs/SPEC-psram-exec-01-study.md),
  [ADR 057](docs/adr/057-app-code-in-psram.md)): `psram_app_exec: true`, the default on the T-Embed. Default-on board run passed 2026-12-16. Open (§6): a launcher median of 5 restarts, a like-for-like load-time table, and the LEG-37 run of the load path on `main_task`.
- [~] **PROC-01 — `kill`, and the process tools in every image**
  ([spec](specs/SPEC-proc-01-kill-ps.md)): `kill <name>...` stops running apps through
  `duneos_supervisor_stop_by_name` (same semantics as `stop`; no kernel change, ABI unchanged), and
  every profile that ships a shell lists `ps`, `kill`, `stop`, `services` and `start`
  (recovery profiles included). `dbt system check` refuses a shell profile without them
  (`system.process_tools_error()`). Code and host tests done (`test_kill_cli`,
  `test_process_tools.py`); board run open (§6). Follow-up: add `ps`, `kill`, `stop`, `start` to the shell's
  `help` list once SHELL-BG-01 has landed.
- [~] **SETTINGS-06 — time.** `settimeofday` export (`DUNEOS_PERM_TIME`, ABI 6), SNTP in
  `wifi_daemon` (`sdk/net/sntp.c`, [ADR 053](docs/adr/053-wall-clock-sntp-in-userspace.md)):
  delivered, board runs open on both boards (LEG-37).
  - [ ] timezone pref read by `ui_statusbar` + Settings → Time picker — needs SETTINGS-02.
- [~] **SETTINGS-07 — input prefs** ([spec](specs/SPEC-settings-07-input-prefs.md),
  [ADR 042](docs/adr/042-input-intents-in-the-sdk.md) amendment). `input.encoder_invert` (`1`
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
  ([spec](specs/SPEC-settings-08-wallpaper.md), [ADR 054](docs/adr/054-persisted-system-preferences.md)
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

## 5. Technical debt — the 2026-09 legacy audit

The full record of the 2026-09 legacy audit (LEG-01 to LEG-41, STACK-01, TLSF-ARENA, with the
milestones, the bench write-up and the rejected findings) lives in the wiki page
[`project/legacy-audit.md`](project/legacy-audit.md). It moved out of this file to keep it under
the tracked-file size bound.

A LEG finding is an observation about what the repository already is. It is never merged into a
phase. Every row is DONE or FIXED except the three below, whose live status is tracked here.

### Open rows

| ID | Finding | Severity | Size | Depends on | Spec | Status |
|---|---|---|---|---|---|---|
| LEG-23 | No git tag across 213 commits, no VERSION and no CHANGELOG | minor | S | — | [specs/SPEC-release-01-version-and-dbt-release.md](specs/SPEC-release-01-version-and-dbt-release.md) | DONE — version source (`DUNEOS_VERSION_STRING`) and `CHANGELOG.md`; tag `v0.5.0` pushed 2026-12-14, GitHub pre-release with both boards' images |
| NET-STACK-01 | The socket layer hands lwIP its `api_msg` on the **calling task's stack** (`tcpip_api_call` from `vfs_socket.c` and lwIP's socket calls): a caller killed or timed out inside a socket call leaves the TCP/IP thread pointing at a dead stack, the same defect NET-CORE-01 removed from the netdev layer and the DHCP-server seam. | major | M | NET-CORE-01 | — | OPEN: recorded by NET-CORE-01 (`netdev_call` and `hal_lwip_dhcps.c` now use a driver-owned block and a sequence number); the socket layer keeps its own. |

| ID | Finding | Reason |
|---|---|---|
| TLSF-ARENA | The app arena's own `multi_heap` (`s_app_arena_heap`, `supervisor.c`) is registered with no lock, like the per-app pools were before TLSF-01. `duneos_supervisor_arena_alloc`/`_free` run from whichever task launches (init, a shell, a handoff) and from the supervisor's reap, so two launches, or a launch and a reap, can interleave on it | Confirmed by TLSF-01, out of its scope. Needs its own lock decision: the reap must never wait on a lock a killed task held |
| LEG-24 | `arch/riscv32/` had no `arch.cmake` and no `hal/` | Closed by PORT-P4-01: `arch.cmake` and `reloc/` exist; the portable HAL files are shared, no `hal/` needed (ADR 074). |

---

## 6. Phases — what comes next

### SCRIPT — scripting on the board 🔵 OPEN (owner, 2026-12-14)

The shell already interprets a useful subset of `sh` ([ADR 037](docs/adr/037-shell-scripting.md)), in all three shells (`shell_core`). It has variables, quoting, `;` `&&` `||`, `if`/`elif`/`else`, `for`, `while`, `break`/`continue`, `$(cmd)`, `$((expr))`, `test`/`[ ]`, and `source FILE`; `boards/m5stack-cardputer/etc/selftest.sh` is an example. A full `bash` or `ash` is out of reach: both assume `fork()`, and there is no MMU. What follows makes the existing interpreter a real script language, then adds a light general-purpose language for what `sh` does badly.

- [~] **SCRIPT-01 — Finish the `sh` subset** (`specs/SPEC-script-01.md`, [ADR 037](docs/adr/037-shell-scripting.md) addendum). Delivered on the host and build gates (`test_shell_complete`, `test_shell_script`, `test_shell_script01.py`):
  - positional parameters (`$1`…`$9`, `$#`, `$@`, `shift`);
  - functions (`name() { …; }`, `local`, `return`);
  - `case … esac`;
  - line continuation `\<newline>`;
  - interactive multi-line blocks (the `> ` prompt), in the four `shell_core` shells and `g_shell`;
  - a script runnable by name: `script.sh args`, found on the same `/bin` → `/sd/bin` → `/sd/apps` path as `run`.

  This lives in `shell_core`, which is already resident, but app text is RAM on the CardPuter: `usb_shell` exec grew by 4.8 KB, its data by 656 B, and its 11264 B stack did not change (the frame sum of the deepest path is 10656 B, [ADR 037](docs/adr/037-shell-scripting.md)). Open, board-only (LEG-37): the checklist of `specs/SPEC-script-01.md` AC22 (§6 "Pending board runs").
- [~] **SCRIPT-04 - Concurrency without `fork()`: `&`, `jobs`, `wait`, subshells, and the interpreter as `/bin/sh`** (`specs/SPEC-script-04.md` revision 4, [ADR 074](docs/adr/074-script-interpreter-is-a-bin.md), [037](docs/adr/037-shell-scripting.md) and [059](docs/adr/059-shell-spawn-and-wait.md) addenda). Delivered on the host and build gates, a PSRAM-board capability (owner, 2026-12-18): the interpreter is `/bin/sh` and a board with PSRAM runs a thin line runner that hands it every scripting line (`usb_shell` 19508 to 15032 B, stack 6656 B on the T-Embed); a board without PSRAM keeps the SCRIPT-01 shell byte-for-byte (the CardPuter `.dap` are identical to `main`'s) and ships no `sh`. Command words with a `/` run an app by path; `cmd | cmd &` runs children as jobs. **Open:** the T-Embed board run (§6).
- [ ] **SCRIPT-02 — A light embeddable language as a `.dap`, sized for the no-PSRAM CardPuter.** Candidates to measure, not chosen yet:
  - **Berry**, designed for MCUs and shipped on ESP32 by Tasmota; its authors claim a ROM footprint in the tens of KiB and a few KiB of RAM at start;
  - **Lua 5.4**, whose minimal heap is several tens of KiB and probably too much at the shell's ~55 KB free.

  The decision is an ADR after a measurement on the CardPuter: interpreter `.dap` size, RAM at start, and RAM for a 50-line script. The language talks to DuneOS through `/dev` and libdune ([ADR 019](docs/adr/019-linux-device-interface-semantics.md)).
- [ ] **SCRIPT-03 — MicroPython on PSRAM boards** ([ADR 035](docs/adr/035-micropython-app.md), proposed). This is the heavyweight option, with the T-Embed as its first board. It stays gated by `requires: {psram: true}` ([ADR 045](docs/adr/045-manifest-requires.md)).
### POSIX — a measured, wider POSIX surface 🟣 MAJOR (owner, 2026-12-14)

DuneOS promises "standard POSIX C" for apps (§1, §2). That promise is unmeasured today. The kernel export table (`symbols.c`) holds about 100 names. The rest of an app's libc comes from what libdune defines inside the app (ADR 046). LOADER-01 showed the cost of that gap: `strpbrk`, `strcasecmp`, `memchr`, `fprintf`/`stderr` were all missing, and three in-tree apps had been loading with calls to address 0. Missing as well: `pthread_cond_*`, `getenv`/`setenv`, signals, `time()`/`localtime`/`strftime`, `qsort`/`bsearch`, `strtok_r`, ctype, `opendir` family coverage, and processes.

The target is a **named profile, not "POSIX" in general**. IEEE 1003.13 defines realtime profiles for exactly this class of system: **PSE51** (minimal: one process, threads, no filesystem), **PSE52** (adds a filesystem) and PSE53 (adds networking and multiple processes). NuttX and Zephyr measure themselves against them. The owner decided on 2026-12-15 that the target is **PSE52, extended with BSD sockets and `posix_spawn`, and extended by need**. PSE53 is not the target: its process model needs `fork()` and `exec`, which a system without an MMU cannot have. DuneOS answers them with `posix_spawn` (POSIX-05, which shares its design with SCRIPT-04) and the inventory measures coverage of that target without claiming conformance.

- [x] **POSIX-01 — Conformance inventory, generated** ([`docs/dev/posix-conformance.md`](docs/dev/posix-conformance.md), `dbt posix`). Check every PSE52 + sockets + spawn interface against what an app can actually link and call: _(detail: the spec's "Roadmap record")_
- [x] **POSIX-02 — Pure libc in the app, not in the ABI.** Pure functions (`string.h`, `ctype.h`, `stdlib` `qsort`/`bsearch`/`strto*`, `strtok_r`, `snprintf` family) compile into each app from the toolchain's libc or a vendored subset, instead of being exported one by one. [detail](project/roadmap-archive.md#r-020)
- [x] **POSIX-03 — Threads and time, complete.**
  - The `pthread_cond_*` family, `pthread_once`, `pthread_key_*` (TLS), `pthread_attr_*` (stack size), and `sem_timedwait`.
  - `time`, `localtime_r`, `gmtime_r`, `strftime`, `mktime`, and `clock_nanosleep`.
  - App threading stays on ESP-IDF's pthreads through the export table, not on the OSAL ([ADR 050](docs/adr/050-osal-boundary.md) addendum); the DuneOS logic is host-tested (`test_posix_time`, `test_posix_keys`, `test_api_layout`).
  - Slice A (`specs/SPEC-posix-03-threads-and-time.md`) is delivered on the host and build gates, ABI 10: cond vars with a monotonic clock, rwlocks, once, app-side keys, attributes, `sem_timedwait`, `clock_nanosleep`, `clock_settime`, `time`/`gmtime_r`/`difftime`, safe points in every blocking wait, `pthread_exit` on the main task. Open: its board run (§6, AC14-AC17), the Q4 follow-up (sync objects an instance leaves behind), 
  - Slice B is delivered on the host and build gates, no export: `localtime(_r)`, `mktime`, `timegm`, `strftime`, `tzset`, `asctime(_r)`, `ctime(_r)` link into the app; TZ from `getenv`, UTC by default. Open: its board checks (§6, AC14 check 15 and the calendar lines).
- [x] **POSIX-04 — Environment and signals, minimal.** Delivered on the host and build gates (`specs/SPEC-posix-04-env-and-signals.md`, ADR 064), ABI 10: app-owned environment inherited at spawn, `signal`/`sigaction`/`raise`/`abort`/`kill`/`pause`, delivery at safe points, `libdune` `__retarget_lock_*` layer (reused by POSIX-03 slice B). Open: its board run (§6, AC12-AC14).
- [x] **POSIX-05 — Processes the nommu way.** Delivered on the host and build gates (`specs/SPEC-posix-05-spawn-and-wait.md`, ADR 066), ABI 10: one pid space, `posix_spawn(p)` on the foreground-child primitive, file actions as per-child routes for fds 0 to 2, `waitpid`/`wait` with the status decided by how the child ended, `getpid`/`getppid`, `exit`/`_exit`/`_Exit`. Shares its design with SCRIPT-04. Open: its board run (§6, AC13).
- [x] **POSIX-06 — Sockets.** Delivered on the host and build gates (`specs/SPEC-posix-06-sockets.md`, ADR 013 addendum), ABI 10: standard header names for apps, `getsockname`, `getpeername`, `sendmsg`, `recvmsg`, `gai_strerror`, `inet_ntoa`, blocking socket calls as safe points, buffer checks, `getaddrinfo` lists freed at reap. Open: its board run (§6, AC12).
- [~] **WIFI-AP-01 — A soft access point, a DHCP server and an SDK HTTP server** ([spec](specs/SPEC-wifi-ap-01-soft-ap.md), [ADR 013](docs/adr/013-network-architecture.md) addendum). Delivered on the host and build gates, **ABI 12**: `duneos_wifi_ap_start/stop/status/clients` (`NET`), the HAL soft-AP calls and the `hal_lwip_dhcps_*` seam, a new AP netif (192.168.4.1/24, pool .2 to .9, no router or DNS, never the default route), the owner reap in the supervisor, a RAM pre-flight, credentials kept in RAM, `sdk/net/httpd.c`, `psk_file.c` and `apps/user/ap_smoke`. The ESP32-C6 companion answers `ENOTSUP`. Board runs open (§6 "Pending board runs"): LEG-37 on both boards, a phone joining `ap_smoke` and loading `/` (AC25), the PSK never in a log (AC26), and the measured RAM floor of the pre-flight (AC23, 16 KiB is a placeholder).
- [~] **POSIX-07 — A conformance suite that runs.** Delivered on the host and build gates ([spec](specs/SPEC-posix-07-conformance-suite.md)), ABI unchanged: an in-house suite (`apps/user/posix_suite/`, 26 apps, no code from the Open POSIX Test Suite, which is GPL-2.0-only) for the inventory's PSE52 + sockets + spawn interfaces; every kernel and libdune row is named by a case and every libc header by one, the same sources run on the host as an oracle (`make -C tests/host test`), `tests/board/posix-suite.yaml` runs them on a board, and `dbt posix --record` feeds the per-board outcomes into the POSIX-01 table (a failing case turns `provided` into `partial`, a result never upgrades). Board runs on the CardPuter and the T-Embed open (§6 "Pending board runs"); `[x]` when `tools/dbt/posix_results.json` holds both.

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
**Delivered by RELEASE-02** ([spec](specs/SPEC-release-02-online-flash.md)): the tag-triggered workflow, the GitHub Release and the web flasher page. First tag `v0.5.0` pushed 2026-12-14 (pre-release). The next tag follows the ABI at tag time (`main` is ABI 7, `0.7.0`, on 2026-12-16).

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
| WS2812 ×8 | DATA 14 | `leds:` declared; kernel `/dev/ledstrip0` (RMT, ADR 077, LED-01) + `sdk/led`. Pin and count still to verify on the strip (owner's visual checks) |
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

**LED-01 (code landed; AC27 and AC28 open, see "Pending board runs").** The strip row above is
served by a kernel node, `/dev/ledstrip<N>` ([ADR 077](docs/adr/077-addressable-led-strip-node.md)), and
the colour-maths SDK `sdk/led` (`docs/dev/sdk/led.md`), with the `leds` demo and the `ledbench` measurements
on the `*-full` profiles. **LED-02 (open, after M5CORE-01 is on `main`):** the M5Bala's SK6812 bars on the
M5Stack Core and the plain-ESP32 benchmark numbers; the balancing app's use of the LEDs stays out of LED-01.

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
  **RX capture-to-file is code-complete** (SUBGHZ-03, ADR 071,
  `specs/SPEC-subghz-03-raw-capture.md`): RMT on GDO2 read as `/dev/lirc1`; `subghz_replay`
  records `raw_NNN.sub`; headless `selftest`. Its AC12/AC13 board runs gate merge; AC14 (own
  remote recorded, replayed) is pending.
  **Recording and replay at Flipper level, slices 1 and 2 are code-complete** (SUBGHZ-04,
  `specs/SPEC-subghz-04-flipper-parity.md`, ADR 071 amendment): `/dev/lirc1` wakes its reader mid-frame
  and resumes after an overflow, the app gates on RSSI, captures hold 16384 samples, `.sub` reads and
  writes in chunks (Key files, `Custom` presets), transmit is `write()` on `/dev/lirc1` through a
  carrier-less RMT channel on GDO0, the four presets load their full register sets, a KeeLoq-shaped
  capture is flagged and sent only after a warning. No region lock (owner decision). **Slices 3 and 4
  are code-complete** (host and build gates; no kernel change): the unified `apps/user/subghz` app (Read
  with hopping, Read RAW, Saved with Send/Info/Rename/Delete, Frequency Analyzer with "use in Read /
  Read RAW", Spectrum over a selectable span, Add Manually, Settings with TX power and default preset;
  names typed with `ui_text_entry`), and the static-protocol decoders and encoders of `sdk/radio`
  (Princeton, CAME, Nice FLO, Linear, GateTX, Holtek; KeeLoq recognition only, its encoder is `-EPERM`).
  The old `subghz_replay` and `subghz_scan` are removed (2026-12-19), with their profile lines and
  `tools/iconproto/NOTICE` rows.
  **Open:** the hardware runs. CC1101-01 AC12 (PARTNUM `0x00` / VERSION `0x14` read on the T-Embed) and
  AC13 (a 433.92 MHz remote peaks the `subghz_scan` sweep; rotary cursor; BACK exits), and
  SUBGHZ-02 AC11 (replaying an operator-captured RAW triggers the original receiver, once per
  activation, on the frequency shown) have not been run on a board.
- [ ] **6bis.2 — PN532 NFC over I2C.** The I2C bus and the `rfid` declaration exist;
  `irq_pin`/`reset_pin` are declared. `sdk/nfc/libpn532.c` + an `nfc` capability: read a
  tag's UID and blocks, then emulate. Reuses the I2C groundwork the gauge and charger laid.
  Status: **UID read by status-byte polling is code-complete** (NFC-01,
  `specs/SPEC-nfc-01-pn532-reader.md`): `sdk/nfc/libpn532.c` over `/dev/i2c-0`, the `nfc`
  capability (`rfid:` in `board.yaml`), and the side-loaded `nfc_read` app (UID, ATQA, SAK,
  card-type guess), host-tested by `tests/host/test_pn532`. **Open:** the IRQ path; and the
  hardware run — AC13 (`PN532 v1.6` on the T-Embed with `battery_daemon` still reporting) and
  AC14 (NTAG and MIFARE Classic 1K read; BACK within 1 s; second launch without a reboot) have
  not been run on a board.
  **NFC-02** ([spec](specs/SPEC-nfc-02-flipper-level-nfc.md)) takes it to Flipper level in
  five slices. Delivered on the host and build gates (PR1 + PR2: AC1-AC14 and AC18, plus the
  saved list and NDEF view of AC15-AC16): the pure `sdk/nfc` core (`.nfc` Version 4, key
  dictionary, card model, NDEF parser, names, the read state machine), `libpn532` widened to
  the data-exchange, register, release and target-mode commands behind a tag-opcode guard, and
  the side-loaded `apps/user/nfc` (Read, Save, Saved with info, rename, delete and the NDEF
  view). Host suites `test_nfc_file`, `test_nfc_dict`, `test_nfc_card`, `test_nfc_ndef`,
  `test_nfc_names`, `test_nfc_read`. PR4 and PR5 (AC17, AC19, AC20, delivered on the host and
  build gates): `nfc_write` (clone a saved Classic dump to a Gen1a card by its 7-bit backdoor
  or to a Gen2/CUID card, behind the block 0 and access-bit validators and a confirmation
  screen), `nfc_emulate` (an NDEF message served as a Type 4 tag, until BACK), the headless
  `run nfc probe`, and `pn532.h` no longer read-only; host suites `test_nfc_write`,
  `test_nfc_emulate`, `test_nfc_probe`. The retirement of `nfc_read` is done (2026-12-19, AC20).
  **Open:** the owner's password entry for a locked NTAG (Q4), and the board
  runs AC21-AC25 (§6 "Pending board runs"). PN532 limits
  stated in the user page: no ISO15693, no 125 kHz, no Classic or NTAG emulation, `08 xx xx xx`
  UIDs only.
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
  receive app (since replaced by `infrared`). **Transmit is code-complete too** (IR-02,
  `specs/SPEC-ir-02-infrared-transmit.md`): `/dev/lirc0` gains a `.write` of mode2 words plus
  `LIRC_SET_SEND_CARRIER`/`DUTY_CYCLE` over a new RMT-TX HAL entry
  (`duneos_hal_ir_tx_claim`/`_release`/`_send`, carrier default 38 kHz), `ir: { tx_pin: 2 }` on
  the T-Embed (GPIO2, bspgen `DUNEOS_IR_TX_PIN`), the pure userspace encoder `sdk/ir/ir_encode.c`
  round-trip host-tested through the shipped decoder (`tests/host/test_ir_encode`) and the Flipper
  `.ir` parser `sdk/ir/ir_file.c` (`tests/host/test_ir_file`), and the side-loaded remote
  app (since replaced by `infrared`). **Open:** carrier learning and capture storage (6bis.6), and the hardware runs — IR-01
  AC16/AC17 (receive) and IR-02 AC12/AC13 (transmit: a reference receiver confirms a sent NEC
  button, the TX RMT channel claims/releases across ≥20 cycles with no leak) have not been run on
  a board. The CardPuter's emitter is declared on GPIO44 (IR-03, M5Stack's pinout, unverified
  until the first run); it has no receiver.
  **tvbgone** (TV-B-Gone) is **code complete, hardware validation open** (`specs/SPEC-tvbgone.md`):
  a T-Embed-only side-loaded app that sweeps a built-in ~40-entry const table of NEC/RC5/SIRC
  consumer power-toggle codes out `/dev/lirc0` (no SD file, unlike `infrared`), its table and
  sweep cursor host-tested in `tests/host/test_tvbgone` (AC4/AC5/AC6); AC8 — a nearby TV powering
  off on the T-Embed — is the open hardware run.
  **IR-03** (`specs/SPEC-ir-03-flipper-parity.md`) is **delivered on the host and build gates**: fourteen
  Flipper protocols, the streaming `.ir` reader, exact serializer and crash-safe edits
  (`tests/host/test_ir_decode`, `test_ir_encode`, `test_ir_file`, opt-in `irdb-corpus`), and the
  `infrared` app (learn, name, save to `/sd/infrared`, browse, send, edit) which supersedes the two earlier IR apps
  (receive and replay; removed 2026-12-19, AC35). S3 and S5 are code-complete on the host and build gates: `/dev/lirc0` delivers a 1024-run frame (mid-frame wake, 256-word ring), a space over 32 767 us is split not clamped, `ir:` takes `tx_pin` only, the CardPuter declares `ir: { tx_pin: 44 }` (M5Stack's published pinout; the first board run confirms it emits), the capabilities `ir_rx`/`ir_tx` tell the sides apart, `infrared` has Universal Remotes (k/N sweep, BACK stops) and `run infrared send|learn`, and `dbt ir library fetch [--with-flipper-universal]` puts Flipper-IRDB (CC0) and, opt-in, Flipper's GPL-3.0 universal files on the SD card. Board run open (§6 "Pending board runs").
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
  - Per-tool capture storage on SD: open (infrared remotes are stored under `/sd/infrared`, IR-03; the sub-GHz captures under SUBGHZ-04).
  - The capture browse/replay UI: open (`infrared` browses and sends its remotes; the generic multitool browser is not built).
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

- [x] **CTRL-01 — Daemon control-plane ADR** ([ADR 044](docs/adr/044-daemon-control-plane.md)). [detail](project/roadmap-archive.md#r-021)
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
- [x] **SUP-03 — A clean exit no longer trips the restart circuit breaker** ([spec](specs/SPEC-sup-03-breaker-clean-exit.md)). [detail](project/roadmap-archive.md#r-022)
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
- [x] **SUP-03c — ~2.1 KB of internal RAM lost after a series of SD app runs** ([spec](specs/SPEC-sup-03-restart-keeps-arena.md)). [detail](project/roadmap-archive.md#r-023)
- [ ] **Board-run follow-ups (2026-12-14, main `fc8c2e7`)**, all small:
  - `splash`'s 16 KiB heap pool and 6 KiB stack do not fit the CardPuter app arena at boot, so the
    SUP-03 fallback warning fires on every boot (transient app, harmless, noisy).
  - The loader's exec pool reclaims only from its top (`loader.c` ~453-462): a restarted service
    leaves a ~13 KB hole once (22.6 -> 35.8 KB used of 64 KB on the CardPuter), stable afterwards.
  - klog keeps D-level lines out of the ring (`klog.c:95`), so the SUP-03 launch-allocation debug
    logs cannot be read on the board.
  - After a Kconfig default change, existing build trees kept the old value until `sdkconfig` was
    regenerated; DBT-SDKCONFIG-02 addresses it (`specs/`).
- [x] **TMPFS-03 — `ls /tmp` lists every file, `run` finds `/bin` commands** ([spec](specs/SPEC-tmpfs-03-readdir-and-run-path.md)). [detail](project/roadmap-archive.md#r-024)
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
  (`tools/dbt/serial_ports.py`) now serves both commands, the staleness read included. Board run 2026-12-14: ROM-mode flash 6/6, the T-Embed flashes normally.
- [~] **DBT-FLASH-02 — never flash the wrong board, survive ROM re-enumeration**
  ([spec](specs/SPEC-dbt-flash-02-port-safety.md)). A listed running-DuneOS configured port is
  refused instead of swapped for a JTAG board; `system flash` waits for the ROM port to return
  between the read and the write. Board run 2026-12-14: a running DuneOS board is refused when another is attached.
- [~] **DBT-BUILDDIR-01 — one kernel build directory per board** ([spec](specs/SPEC-dbt-builddir-01.md)). `dbt` builds in `build-<board>/` with its own sdkconfig, so switching boards needs no clean. Open: the four-run check on real ESP-IDF.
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
| IR receive (delivered, IR-01) / transmit and replay own devices (code-complete, IR-02, IR-03) | `lilygo-t-embed-cc1101` (receive and transmit); `m5stack-cardputer` (transmit only, `tx_pin: 44`, to confirm on the board) | `ir` (`rx_pin`, `tx_pin`; capabilities `ir_rx`, `ir_tx`) | 6bis.4 receive delivered (IR-01); transmit code-complete (IR-02), hardware run open |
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

**Status: IN PROGRESS — the OSAL seam and the staged ABI migration (S1–S4) are all merged and board-validated ([ADR 050](docs/adr/050-osal-boundary.md); OSAL-01, `specs/SPEC-osal-s1-seam.md`). The core purge of `freertos/*.h` and `esp_heap_caps.h` (OSAL-02) is landed in code and waits on its two-board hardware run; the app libc (OSAL-03) is delivered on the host gates and waits on its board run; WiFi-blob confinement (OSAL-04) passed its two-board run (2026-12-17) — see "Associated migrations".** Delivered as 4 independently-mergeable stages, risk rising last:
- **S1 — Introduce the seam (merged).** `duneos/osal.h` + `osal_freertos.c` as thin pass-throughs, wired into the kernel build; nothing calls them yet (dead-but-compiled). No ABI bump. Proves AC1 (header parses standalone), AC2 (cardputer `idf.py build` clean), AC8 (`pytest` green).
- **S2 — Route the core through OSAL (merged).** task.c, supervisor.c, init.c, klog.c, vfs_dev.c, vfs_tmp.c and loader.c's mutex call OSAL; direct primitives removed from those files (AC3 grep empty). Signatures still `esp_err_t`. No ABI bump (still 3). osal.h gained ISR critical-section wrappers (`osal_critical_enter_isr`/`_exit_isr`) for vfs_dev's select-notify ISR. CI builds all 4 boards + qemu-smoke were the S2 gate; host-side AC3 grep and AC8 pytest passed.
- **S3 — Migrate the 6 public signatures + ABI bump (merged; both boards validated).** `task.h` (1: `duneos_task_create`) and `supervisor.h` (5: `duneos_load_fn_t`, `duneos_run_fn_t`, `duneos_supervisor_init`, `_launch`, `_launch_policy`) → `int`/-errno, `esp_err.h` dropped from both headers, loader's `duneos_loader_load`/`duneos_loader_run` and every core caller (supervisor.c, init.c, api.c, symbols.c) converted, api.c dispatch-table casts removed, `DUNEOS_ABI_VERSION` 3→4 (`0.4.0`). _(detail: the spec's "Roadmap record")_
- **S4 — Host backend + host tests (merged).** `osal_pthread.c` (the POSIX-pthread backend, `#ifndef ESP_PLATFORM`, excluded from the ESP-IDF kernel build) + `tests/host/test_osal_{sem,queue,mutex}.c` wired into the host Makefile `TESTS` and picked up by `dbt test` (which runs `make -C tests/host test`). No ABI bump. Proves AC7 (`make -C tests/host` passes on gcc) and AC8 (`pytest` green).

Abstract FreeRTOS behind a clean interface. **DuneOS does not reimplement a scheduler** — FreeRTOS stays the scheduler on every target that supports it. The OSAL lets targets without native FreeRTOS (the Linux simulator, future architectures) use an alternative implementation. **API frozen by ADR 002, 003, 004 — do not deviate without a new ADR.**

- [x] **`duneos_osal.h`** (shipped as `kernel/duneos_kernel/include/duneos/osal.h`, S1/S2, OSAL-02): task (plus `osal_task_current`/`_name`/`_stack_high_water`, `osal_core_id`, `osal_yield_from_isr`), mutex, sem, queue, time, critical-section (incl. _(detail: the spec's "Roadmap record")_
- [x] **`freertos_osal.c`** (shipped as `osal_freertos.c`, S1): the FreeRTOS backend, built into the ESP-IDF kernel. Re-used across Xtensa + Espressif RISC-V; RP2040 SMP is Phase 29.
- [x] **`pthread_osal.c`** (shipped as `osal_pthread.c`, S4): POSIX-pthread backend (`#ifndef ESP_PLATFORM`), host-tested (`test_osal_{sem,queue,mutex}.c`). Wiring it into a real `dbt sim` target is Phase 29, with the first non-ESP-IDF target.
- [x] **WiFi blob confinement (OSAL-04, code landed; board run open)**: the WiFi driver (`drv_wifi.c`, `wifi_netif.c`, `drv_raw80211.c`) reaches the Espressif blob only through `hal_wifi.h`, `hal_lwip.h` and `osal.h`; every ESP-IDF WiFi, NVS, event, random and lwIP-hook call is under `arch/xtensa_esp32s3/hal/`. The blob's own OS adapter stays ESP-IDF's (`specs/SPEC-osal-04-wifi-blob-behind-hal.md`). Host suites `test_drv_wifi`, `test_raw80211`; board run on both boards (LEG-37) pending.

**Associated migrations — purging `freertos/*.h` and `esp_heap_caps.h` from the kernel core**:

> **Status (OSAL-02, code landed; board gate AC7 still open).** `freertos/*.h` is gone from
> `supervisor.c`, `task.c`, `symbols.c`, `vfs_dev.c`, and `heap_caps_*`/`esp_heap_caps.h` from
> `supervisor.c`, `symbols.c`, `vfs.c`, `loader.c`, `drv_fb_st7789.c`. Remaining, each its own slice:
> PicoLibc not yet vendored (OSAL-03; the WiFi driver's `esp_heap_caps.h` went with OSAL-04), `loader.c` still includes `freertos/*.h` for `xTaskGetStackStart`/`portSTACK_GROWTH`.
> Phase 26 is "code-core complete" once the LEG-37 two-board run of OSAL-02 passes.

- [x] **`task.h`, `supervisor.h`**: public `esp_err_t` signatures migrated → `int` (-errno) in S3; `esp_err.h` dropped from both headers.
- [x] **`supervisor.c`, `task.c`, `symbols.c`, `klog.c`, `api.c`** — done in OSAL-02. `vApplicationStackOverflowHook` now lives in `osal_freertos.c` and calls the supervisor's handler through `osal_set_stack_overflow_handler` [detail](project/roadmap-archive.md#r-025)
- [x] **`esp_rom_printf` → `osal_panic_print()`**: done — `supervisor.c` and `loader.c` no longer call `esp_rom_printf` [detail](project/roadmap-archive.md#r-026)
- [x] **`vfs_dev.c`, `vfs_tmp.c`** — done in OSAL-02. Note: `esp_vfs.h` stays, Phase 27 removes it.
- [x] **`drv_fb_st7789.c`**: PSRAM framebuffer through `osal_mem_alloc(size, OSAL_MEM_EXTERNAL)`, its lock an `osal_mutex_t`. [detail](project/roadmap-archive.md#r-027)
- [x] **`duneos_loader/src/loader.c`** — heap part done: app data pool → `OSAL_MEM_EXTERNAL` then `OSAL_MEM_INTERNAL`, ESP32 staging scratch → internal, exec pool → `osal_mem_aligned_alloc(…, OSAL_MEM_EXEC)`.
- [ ] **`loader.c` — `soc/soc.h`**: memory map constants (used by the internal range checks). Decision: (a) expose the ranges through a new `duneos_memmap_t` struct provided by arch.cmake (preferred), or (b) an arch-specific mini-header `hal_memmap.h`. To be settled at the start of the phase. Concerns only `loader.c` today.
- [x] **Reword the `task.h:8-10` comment** "FreeRTOS abstraction" → "OSAL abstraction".
- [x] **OSAL-02 board gate (LEG-37)** — board run 1, 2026-12-14 (main `fc8c2e7`): CardPuter and T-Embed, no leak, no canary/WDT.

**Libc prerequisite — PicoLibc in `third_party/`** ([ADR 063](docs/adr/063-app-libc-vendored-picolibc.md), OSAL-03, `specs/SPEC-osal-03-picolibc.md`):

The kernel's libc stays `esp_libc`'s PicoLibc on ESP-IDF targets. Bundling PicoLibc for the kernel is the trigger point for the first target with no SDK libc (the Linux simulator, Phase 29); the apps' libc does not wait for it.

- [x] **`third_party/picolibc`**: git submodule at the tag `1.8.10`, unpatched upstream (the same strategy as cJSON/LittleFS). [detail](project/roadmap-archive.md#r-028)
- [x] **`tools/dbt/toolchain/esp_idf.py`**: the app include path is the vendored tree, not the toolchain's.
- [x] **Layout and TLS gates**: `dbt libc-layout` keeps every libc type and value that crosses `duneos_api_t` equal between the app and kernel headers; `dbt build` refuses an app that carries TLS.
- [ ] **Kernel libc from `third_party/picolibc`** on targets whose SDK ships none (Phase 28.5/29).
- [ ] **Multi-SDK coherence**: the pico-sdk provides newlib (not PicoLibc) — slightly different `stdio`/`errno` behaviours. Use the bundled PicoLibc for **every app on every target**, and for the kernel wherever the SDK provides no libc (decision recorded by this phase, validated by Phase 29).

---

### Phase 27 — VFS rework and network stabilisation

**Status: IN PROGRESS.** Merged 2026-12-16/17, board runs passed on both boards: **N4** (#204, `poll()` on `/dev`, `vfs.h` → `int`/-errno, ABI 8) and the native VFS stages S0 (#208), S1 (#210), S2 (#211) and S4 (#214). Delivered on host and build gates, board run pending (§6): VFS stage S3 (sockets are native fds) with the lwIP seam of the decision below. S5 (purge of `esp_vfs`) is delivered on host and build gates too. **N3** (#202, the kernel owns the WiFi `struct netif`) is done, board run passed 2026-12-17. The lwIP decision was taken 2026-12-17 ([spec](specs/SPEC-net-lwip-01-stack-decision.md), option A, [ADR 013](docs/adr/013-network-architecture.md) addendum): `third_party/lwip` is vendored at the first non-ESP-IDF target, not in this phase.

**Swapped with the former Phase 27 (OSAL).** Reason: see Phase 26. The native VFS needs the OSAL primitives (a mutex for the VFS global structures, a sem for the `poll`/`select` wait queues), so it cannot be written before.

Prepare the network stack before facing the WiFi decoupling. **API frozen by ADR 001 and 005 — -errno codes, documented path conventions.**

**Remaining hardware DHI migrations** (the only ones still on `driver/spi_master.h` after Phase 24a):

- [ ] **`vfs.c` SD init**: replace `driver/spi_master.h` + `driver/gpio.h` (the SD card's SPI bus init) with `hal_spi.h` + `hal_gpio.h` — the implementations already exist, migration only.
- [ ] **`display/st7789_hw.c/.h`**: replace `driver/spi_master.h` with `hal_spi.h` — `spi_device_handle_t` types encapsulated in the implementation, the public header purged of `esp_err.h`.

**Network architecture** — frozen by [ADR 013](docs/adr/013-network-architecture.md): POSIX sockets + lwIP (ESP-IDF's on ESP-IDF targets, vendored at the first non-ESP-IDF target, addendum 2026-12-17) + a per-medium HAL (`hal_wifi.h` ≠ `hal_eth.h`) + lwIP's `struct netif` directly as the registry. No `duneos_netif_t` wrapper. No `esp_netif`.

**lwIP** — decided 2026-12-17 (owner, option A of [`specs/SPEC-net-lwip-01-stack-decision.md`](specs/SPEC-net-lwip-01-stack-decision.md), ADR 013 addendum): ESP-IDF's lwIP on ESP-IDF targets behind a narrow seam; upstream lwIP vendored when the first non-ESP-IDF target arrives.

- [x] **The decision and the seam it needs under every option** (P1-P5), delivered on host and build gates with S3: the ADR 013 addendum (options, the retained one, the trigger, the options record) [detail](project/roadmap-archive.md#r-029)
- [ ] NET-ETH-01 (P6): plain-ESP32 Ethernet off `esp_netif` onto a kernel-owned `struct netif`. A separate slice, with its own board run on the kincony-A16.
- [ ] **Moved to the first non-ESP-IDF phase (Phase 29 or the host simulator)**: the `third_party/lwip` git submodule (the 2.2.x line matching ESP-IDF's base, a DuneOS `sys_arch` on the OSAL, the options record as its configuration), and `tools/dbt/toolchain/esp_idf.py` linking it explicitly instead of the `lwip` component.

**Network HAL (split per medium, ADR 013)**:

- [x] **`kernel/duneos_kernel/include/duneos/hal_wifi.h`**: pure C interface — `hal_wifi_init/scan/connect_sta/disconnect/start_ap/get_rssi/set_event_cb` + `hal_wifi_tx_packet` + an RX callback. _(detail: the spec's "Roadmap record")_
- [x] **`kernel/duneos_kernel/include/duneos/hal_eth.h`**: MAC control — `hal_eth_init/tx/set_rx_cb/get_stats`. **Exists**, implemented in `arch/xtensa_esp32/hal/hal_eth.c` by the kincony-A16 board work — see the RMII bullet below, which already said so. Its backend is still `esp_netif` + esp_eth; **what remains in this phase is the rewrite onto vendored lwIP + `struct netif`, not the header.**
- [x] **`kernel/duneos_kernel/include/duneos/hal_phy.h`**: MDIO abstraction — `hal_phy_read/write/get_link`. [detail](project/roadmap-archive.md#r-030)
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
  - [x] **S0, S1** (`specs/SPEC-vfs-native-01.md`, ADR 062): the pure core, then one dispatch point over an `esp_vfs` passthrough. S1 board run 2026-12-17 (main after #210, both boards): R1 boot (`VFS ready` with `/data /sd /tmp /dev`; boot stack peak CardPuter 4436/5632 B, T-Embed 4440/5632 B; internal free CardPuter 134748 B, T-Embed 233891 B), R2 files (`ls`, `/tmp` and `/sd` write/read/rm, 3-stage pipeline, `df`), R3 `poll_smoke` killed while blocked stops cleanly, R4 10 kill/relaunch cycles of launcher/settings/wifiscan, R6 `sd` eject/remount and an MTP 300 KB round trip with an identical md5: all passed, 0 alerts in klog.
  - [x] **S2** (`/dev` and `/tmp` native; `select`/`poll` on the native wait queues): merged (#211), board run passed 2026-12-17 (§6). [detail](project/roadmap-archive.md#r-031)
  - [x] **S4** (LittleFS and FatFS native; `joltwallet/littlefs` removed): merged (#214), board runs passed 2026-12-17 (§6). [detail](project/roadmap-archive.md#r-032)
  - [x] **S5** (purge; [ADR 062](docs/adr/062-native-vfs.md) S5): nothing under `kernel/`, `arch/` or `main/` registers with or includes `esp_vfs` (`test_esp_vfs_allowlist.py`), `CONFIG_VFS_MAX_COUNT` 12 to 4 (measured: 3 on every bench board), `struct dirent`/`stat`/`fd_set` pinned (`vfs_abi_freeze.c`); ABI unchanged. The console passthrough stays (Phase 28.5). Board run passed on both boards 2026-12-18 (§6).
  - [~] **S3** (sockets as native fds, [ADR 062](docs/adr/062-native-vfs.md) S3): `socket()`/`accept()` return native fds, socket I/O reaches lwIP from one file (`vfs/vfs_socket.c`), and one `select()`/`poll()` waits on devices and sockets together (read and write readiness) on the native wait queues, woken by lwIP's netconn callback, never by a poll loop. lwIP's `esp_vfs` registration is wrapped to nothing in `arch/`. Host and build gates (`test_vfs_socket`, `test_lwip_confinement.py`, `test_socket_abi_freeze.py`, `test_lwip_options.py`); no ABI change. Board runs R1, R3, R4, R5 and AC19 passed on both boards 2026-12-18; AC17 (a client killed mid-connection) still open (§6).
- [~] **VFS sockets**: delivered as VFS-NATIVE-01 S3 (sockets are native fds, one `select()`/`poll()` over devices and sockets, board run pending, §6); `hal_net.h` and the other network items below are separate.
- [x] **Userspace GPIO IRQ**: `GPIOCHIP_SET_IRQ` **delivered 2026-06-06** (2026 sprint) [detail](project/roadmap-archive.md#r-033)

**RMII Ethernet** (optional, depends on the availability of a target board):

- [x] **ESP32 MAC (not the S3)**: the **kincony-A16** reference board delivered (`feature/kincony-a16`). [detail](project/roadmap-archive.md#r-034)
- [ ] **Gap: `duneos_netif_wait_ip()` does not cover Ethernet.** The current implementation (`drv_wifi.c`) only listens to the WiFi event group; an `IP_EVENT_ETH_GOT_IP` does not wake the waiters. An app blocking on "network up" through that API therefore does not see the eth (workaround: query `/dev/eth0` / `duneos_eth_get_info`). The clean fix is the `wait_ip` reimplementation on top of the `struct netif` flags above; in the interim, have `hal_eth.c`'s `IP_EVENT` handler signal the same event group.

---

### Milestone — Finished Xtensa product 🟣 GATES PHASE 28 AND THE PUBLIC RELEASE

**Owner decision, 2026-12-12/13.** No non-Xtensa port (Phase 28 onward), no first public release
and no launch posts (Reddit, Discord, later Hacker News) until this milestone is closed. Reason:
know what the HAL really is, and what a port must rewrite, before attacking another architecture.
**Owner decision, 2026-12-17: the milestone also holds everything that fixes an abstraction the
port would otherwise rewrite.** A port is only worth doing on finished abstractions; otherwise
every remaining decoupling is done twice, once for Xtensa and once for the new architecture. So
before any new architecture the milestone includes the POSIX section (POSIX-02..07), the end of
Phase 26 (OSAL-03 PicoLibc, OSAL-04 WiFi blob, code landed), Phase 27 completely (N3, N4, the native
`duneos_vfs` replacing `esp_vfs`, and the lwIP vendoring decision, taken before the port: done 2026-12-17), and
Phase 28.5 (ESP-IDF decoupling of the entry point: it fixes the core/SDK boundary the port must
respect).

1. **Finish Phases 20, 26 and 27.**
   - [x] TLSF-02 — a pool for captured runs (`specs/SPEC-tlsf-02-captured-pool.md`): board run 2026-12-14.
   - [ ] TLSF-01 board runs AC12 (Phase 20): launcher handoff path and the CardPuter radar re-run still open (AC11 CardPuter and AC12 from-shell runs on both boards done 2026-12-17).
   - [x] OSAL-02 — `freertos/*.h` and `esp_heap_caps.h` out of the last core files
     (`specs/SPEC-osal-02-core-purge.md`): board run 1, 2026-12-14.
   - [x] OSAL-03 (PicoLibc vendored for apps, [ADR 063](docs/adr/063-app-libc-vendored-picolibc.md)):
     board run passed on both boards 2026-12-18 (`test_posix_libc` 32 checks, 0 failed).
   - [x] OSAL-04 (WiFi driver reaches the blob only through the WiFi HAL, #219): board run passed on both boards 2026-12-17.
   - [x] N4 (`poll()` + `vfs.h` → `int`/-errno, ABI 8; #204): board run passed 2026-12-17 on both boards (poll windows, five kills while blocked in `poll()` stop at a safe point in 1-3 ms, no alert).
   - [x] N3 (kernel owns the WiFi `struct netif`, #202): board run passed 2026-12-17 on both boards (association, DHCP, ping to the internet, reconnect after a drop, 0 alerts).
   - [~] The rest of Phase 27: the native `duneos_vfs` stages S0-S2 and S4 are merged; S3 (sockets) is delivered on host and build gates, its board run is pending (§6); S5 (purge) is delivered on host and build gates, board run pending (§6); `hal_net.h`, BSD sockets remain.
   - [x] **lwIP decision (owner, 2026-12-17)**: ESP-IDF's lwIP behind a narrow seam on ESP-IDF targets, upstream lwIP vendored at the first non-ESP-IDF target (ADR 013 addendum, `specs/SPEC-net-lwip-01-stack-decision.md` option A). [detail](project/roadmap-archive.md#r-035)
   - [~] **PWR-01 — screen off on inactivity**: backlight off + ST7789 `SLPIN`, wake on any input.
     DELIVERED (host/pytest gates); board run 2026-12-14: the idle knob works, darkness and wake need a human; board run open ([spec](specs/SPEC-pwr-01-screen-off-idle.md),
     [ADR 051](docs/adr/051-screen-idle-policy.md)); two-board run (CardPuter, T-Embed, 60 s) pending.
   - [ ] **PWR-02 — automatic light sleep** (`CONFIG_PM_ENABLE` + tickless idle). Blocked by the
     polled keyboard/encoder and by USB-Serial-JTAG/CDC dropping in light sleep: needs Phase 31's
     input ISR first.
   - [ ] **PWR-03 — "sleep" menu entry / button** ([spec](specs/SPEC-pwr-03-sleep-and-wake-locks.md), proposed) = deep sleep, wake on an RTC GPIO; wake is a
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
   - [~] SETTINGS-08 — wallpaper: DELIVERED (code and host gates; board runs in §6).
   - [~] **ICONS-04 — a distinct glyph for every app**
     ([spec](specs/SPEC-icons-04-app-glyphs.md)): ICONS-02 copied the category glyphs into each
     app's `icon.svg`; each app now has its own MDI glyph, and `test_app_icon_glyphs.py` refuses an
     app icon equal to a category or to another app. Code delivered; board run pending (§6).
   - [~] **ICONS-03 — prototype of the on-device SVG icon renderer, judged on host**
     ([spec](specs/SPEC-icons-03-svg-render-prototype.md)): nanosvg's rasterizer (11 KB measured on
     xtensa `-Os`; full nanosvg is 33 KB plus unexported libm and soft double, rejected) + a path-only
     parser, single precision. Host PNGs of style B (dark tile, category-colour border and Material
     glyph) at the carousel's exact sizes, 2 themes, both panels. Owner decision 2026-12-14.
   - [~] **ICONS-02 — SVG icons rendered once per size and theme, cached on the SD**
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
   - [~] **LAUNCHER-03 — the launcher is a neutral core and swappable fronts** ([spec](specs/SPEC-launcher-03-core-and-fronts.md), [ADR 068](docs/adr/068-launcher-core-and-fronts.md)). `apps/user/launcher_core/` (catalogue, selection, verdict, launch, iconcache trigger, by app index) is compiled into the carousel front `launcher`, as `shell_core` is into the shells; the grid front is a separate spec. The launcher takes no more RAM than before on either board. **Board run pending (§6).**
   - [x] **LAUNCHER-SPEED-01** ([spec](specs/SPEC-launcher-speed-01.md)): glyph runs in `gfx_text` and a field-only status bar repaint; delivered, both boards run.
   - [x] **SD-FAST-01**: the kernel skips the status command ESP-IDF sends after a good SD read (0.5 ms of about 2.5 ms per single-sector read); delivered, both boards run.
   - [x] **SMALL-FIXES-01** ([spec](specs/SPEC-small-fixes-01.md)): `true`/`false` builtins, a `PSRAM` row in `free` (`duneos_meminfo_t` +3 fields, ABI 11), `iconcache` heap for 128 px on PSRAM boards, `DUNEOS_SD_FREQ_KHZ` applied (20 MHz kept everywhere); run 2026-12-19 on CardPuter, T-Embed and Guition (3 boots each, no panic or watchdog; Guition `iconcache` rendered 15 icons at 128 px, pool 131072 B in PSRAM, no ENOMEM). Open: a faster SD clock, if any board ever declares one.
   - [x] **ICONS-PACK-01** ([spec](specs/SPEC-icons-pack-01.md)): one `icons.pack` per theme written by dbt and read first by the launcher, with an offset cache; on the CardPuter a move takes 255 to 159 ms (categories) and 194 to 122 ms (apps); delivered.
   - [x] **SDK-SLIM-01 — smaller SDK code in every app** ([spec](specs/SPEC-sdk-slim-01.md), ADR 022 addendum). [detail](project/roadmap-archive.md#r-036)
   - [~] **SDK-SLIM-02 — font stored once, palettes out of the apps** ([spec](specs/SPEC-sdk-slim-02.md), ADR 022 and 054 addenda). `cardputer-full` exec + data 481296 -> 470396 B, `t-embed-full` 540996 -> 529324 B; F-B measured -8 B and rejected. **Board run pending (§6).**
   - [x] **RAM-GC-01 — every Xtensa `.dap` is garbage-collected from `app_main`** ([spec](specs/SPEC-ram-gc-01-dap-section-gc.md), ADR 022 addendum). Per-function sections, `ld -r --gc-sections` and a merge script (`tools/dbt/toolchain/app_gc_xtensa.ld`): the CardPuter boot set 77088 -> 65704 B resident (-14.8%), the launcher 34128 -> 27524 B, the T-Embed boot set 78784 -> 66048 B; the CardPuter S2a background no longer short (exec pool 69976 -> 58624 B). RISC-V keeps its link; LTO rejected. Loader and ABI unchanged. **Board run pending (§6).**
   - [~] **MEM-01 — the launcher starts, and iconcache renders, on both boards**
     ([spec](specs/SPEC-mem-01-launch-memory.md), ADR 008 and 023 addenda). D1-D7 delivered. **Board checks B0-B9 pending (§6).** HEAP-PSRAM-01: heap pools >8 KiB use PSRAM (T-Embed run passed 2026-12-18). **RAM-02**: heap code in flash (passed). **RAM-03** ([spec](specs/SPEC-ram-03-internal-ram-levers.md)): klog ring in RTC SLOW (7680 B), `main_task` freed, supervisor stack measured, MTP payload per SendObject, wifi_daemon survey on demand. Board run 2026-12-16 (CardPuter `cardputer-full`): idle free 119080 B (RAM-02 alone 90880), WiFi up free 60684 B, 2-min stress low-water 45224 B (target > 30000 met, AC-B1); supervisor stack default 24576 -> 7168 B (peak 3676 B); `ram_budget.yaml` re-measured. Left: re-run after the resize (AC-B7), cold-boot half of AC-B2, forced-exhaustion half of AC-B3, launcher to settings keyboard path.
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
   - [~] **RESET-01 — recover a hung TinyUSB board from the PC**
     ([spec](specs/SPEC-reset-01-usb-touch-recovery.md)): a DTR drop at exactly 1200 baud on the CDC
     port reboots into ROM download mode, at 2400 baud into a plain reboot, decided by the pure
     `usb_touch.c` in the TinyUSB task (no lock, ROM software reset), so a blocked `usb_shell` no
     longer needs a battery pull. `dbt reboot [--download]`, and `dbt flash kernel` / `system flash`
     on a running CDC board: shell command first, the touch after 3 s. `apps/user/test_block`
     blocks the shell. ABI unchanged. DELIVERED (host gates), board run open (§6).
   - [~] **SD-BUSY-01 — the PC and the board share the SD card through MTP**
     ([spec](specs/SPEC-sd-busy-01-quiet-sd-while-host-owns.md)): MSC hands the PC raw sectors, so
     the board must stop using `/sd` meanwhile (seen 2026-12-14: `sdmmc_read_blocks failed (0x103)`
     every ~2.5 s). Owner decision 2026-12-14: the board must keep using its SD; MTP makes the
     board the only FAT owner, the PC goes through it ([ADR 052](docs/adr/052-usb-file-transfer-is-mtp-not-msc.md)).
     `usb.mtp` is the default on both boards; `usb.msc` stays an explicit, exclusive option.
     The responder (`mtp.c`: handle table, datasets, VFS mapping) is host-tested
     (`tests/host/test_mtp.c`); the TinyUSB transport (`drv_usb_mtp.c`, a class driver) compiles and
     links for the T-Embed but has **never run on a board**, and the CardPuter is not yet built:
     [`docs/dev/usb-mtp.md`](docs/dev/usb-mtp.md) "Limits and untested areas" lists what the first board run
     has to confirm (RAM cost included). Board run open (§6).
   - [~] **GFX-AUTO-01 — libgfx chooses its drawing model from the board, banded draw**
     ([spec](specs/SPEC-gfx-auto-01-banded-draw.md), [ADR 058](docs/adr/058-gfx-drawing-models.md)):
     `GFX_MODE_AUTO` (kernel framebuffer on fb0, else BANDED), `GFX_MODE_BANDED`, `gfx_frame`,
     `gfx_frame_region`, `gfx_set_band_height`, `gfx_effective_mode`; settings, radar and snake
     migrated, launcher and the rest stay STREAM. Host test `test_gfx_band`. Run 2026-12-16 passed (spec "Board run results"); owner visual check passed 2026-12-16 (settings and snake, both boards); open: radar on the T-Embed, at the next board run (§6).
   - [~] **MTP-02 — stable MTP object handles, faster SendObject, MTP device identity**
     ([spec](specs/SPEC-mtp-02-stable-handles.md)): the SD-BUSY-01 board run (2026-12-15) found a
     handle answering 0x2009 once the 64-slot table evicted it (libmtp `mtp-getfile` after a full
     enumeration, gvfs EIO), SendObject at 61 KB/s, and a device libmtp took for plain PTP. The
     handle table is now an index (`mtp_index.c`) over `/data/.mtp/index`, written once per
     record, with no eviction and no handle ever reused in a boot; SendObject payload is
     coalesced into 8 KiB aligned writes (`CONFIG_DUNEOS_MTP_WRITE_BUF`, one SD command each,
     inside the existing `sd/xfer` section); DeviceInfo carries VendorExtensionID 6 and the USB
     strings. Host tests in `tests/host/test_mtp.c`; board run open (§6).
   - [~] **DEPLOY-01 — `dbt` writes the SD card over MTP, MSC or a mounted directory**
     ([spec](specs/SPEC-deploy-01-mtp-msc.md)): `dbt system deploy <gvfs path>` stopped at the first
     file (gvfs-mtp takes only whole-file pushes). `tools/dbt/sdtarget.py` is one SD-root interface
     (a directory, or the board through libmtp loaded by ctypes in `tools/dbt/mtp_libmtp.py`);
     `deploy`, `flash sd`, `buildall` and `system deploy` take `--to`, `--mtp [bus:devnum|serial]` and
     `--force`, and with no target auto-detect (board, MSC drive, a volume holding
     `.dbt-deploy.json`, `.duneos_sd`). A file is replaced by delete then send and skipped when the
     manifest on the card matches; counts are printed and a failure exits non-zero. Host tests use
     a fake backend. Board run open (§6). Follow-up: a WPD backend so `--mtp` works on Windows.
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
   - [~] **SPI → spidev**: `struct spi_ioc_transfer`, `SPI_IOC_MESSAGE(n)`, one node per bus+CS
     instead of `SPI_SET_CS`; `libst7789` and `libcc1101` migrated. Host and build gates done; board
     run open (§6).
   - [~] **UART → termios**: `TCGETS`/`TCSETS` on the UART nodes and `<termios.h>` through libdune;
     the board's `default_baud` is the boot value. Host and build gates done; board run open (§6).
   - [x] **evdev / fbdev review** against the Linux models: recorded in ADR 019, nothing changed.
6. **Flash minimal, assets on SD.**
   - [~] `.dr` images (splash logo, launcher icons, wallpapers) and non-essential apps move to SD.
     Flash keeps only boot-critical apps: the board's shell, splash, launcher, the input / battery /
     log / wifi daemons, settings, and small `bin/` commands (`reboot`, `usbmode` included).
     ASSETS-01 ([`specs/SPEC-assets-01-flash-minimal-sd-assets.md`](specs/SPEC-assets-01-flash-minimal-sd-assets.md)):
     DELIVERED (host/build gates), **board run open** (both boards, with and without SD). Owner answers: flash
     also keeps `application.dr` at each carousel size (ICONS-02; the category icons moved to the SD cache), the `wifi` app, and `bqinfo`/`bqprov` on the
     BQ27220 boards; wallpapers live under `/sd/share/wallpapers/` (SETTINGS-08: `dbt` converts `assets/wallpapers/*.png` to panel-sized `.dr` onto the SD tree, never into flash).
   - [x] Flash stays self-sufficient without SD: the launcher lists `/bin`, `/sd/bin` and `/sd/apps`
     together (flash copy wins a name clash), looks every icon up SD-first with a flash / initials
     fallback, and the splash logo is `/sd/etc/splash/logo.dr` with the procedural mark (SPLASH-01)
     as the fallback.
   - [~] `t-embed-gfx` fits its 1 MiB sysbin again (it did not: LittleFS metadata,
     pre-existing). Fixed by ASSETS-01 (assets moved to SD, not a larger `_SYSBIN_SIZE`); CI's
     `dbt system size` step gates every profile. The flash run is in the pending-board-runs list.
7. **T-Embed SD reliability.**
   - [~] Boot logs `sdmmc_send_cmd returned 0x108` with a good card (fix delivered, see SD-01 below). Not the power rail
     (the boot core raises `BOARD_POWERON`, GPIO15, 50 ms before the VFS). Suspect:
     `duneos_vfs_mount_sd()` (`kernel/duneos_kernel/src/vfs.c`) initialises the shared SPI2 bus and
     mounts without first driving the sibling chip-selects high (display CS 41, CC1101 CS 12). Fix:
     bspgen emits the other CS pins of a shared bus, the mount drives them high first. Kernel +
     board change → LEG-37 two-board run.
   - [~] SD-01 ([`specs/SPEC-sd-01-shared-spi-cs.md`](specs/SPEC-sd-01-shared-spi-cs.md)): DELIVERED
     (host/build gates, `DUNEOS_SD_SIBLING_CS_PINS` + deselect before `spi_bus_initialize`); board run
     open — board run 2026-12-14: three warm boots OK on both boards; still open, human only: power-off boots and the `subghz_replay` CC1101 probe.
8. **Release flow.**
   - [~] LEG-23 first: the version source (`DUNEOS_VERSION_STRING`, no separate `VERSION` file) and `CHANGELOG.md` are delivered by RELEASE-01; tag `v0.5.0` pushed 2026-12-14 (pre-release).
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
   - [~] A tag-triggered GitHub Actions release workflow — DELIVERED by RELEASE-02 ([spec](specs/SPEC-release-02-online-flash.md)); ran for `v0.5.0` on 2026-12-14 (release assets for both boards); board run open.
   - [~] `docs/user/flashing.md` points at the web flasher instead of saying it is planned — DELIVERED by RELEASE-02 ([spec](specs/SPEC-release-02-online-flash.md)).
9. **Exit criterion — the port inventory.**
   - [x] Every remaining ESP-IDF / Xtensa touchpoint in the kernel, the SDK and dbt: where it is,
     behind which interface, and what the P4 port must rewrite. Phase 28 opens when this list is
     complete; the list becomes Phase 28's plan. DELIVERED by PORT-INV-01
     ([spec](specs/SPEC-port-inv-01-port-inventory.md)): [`project/port-inventory.md`](project/port-inventory.md),
     gated by `dbt port-inventory --check`.

### Pending board runs — one grouped hardware session

Owner policy, 2026-12-13: specs merge on green CI and their hardware runs are done together. The
2026-12-14 session (main `fc8c2e7`, CardPuter and T-Embed, headless over serial) closed what it could;
what remains is mostly human-only. A run is recorded in the spec's own row, which then becomes `[x]`.
M = M5Stack CardPuter, T = LilyGo T-Embed CC1101. Each row is a LEG-37 run: no stack-overflow or
end-of-stack watchpoint report, no watchdog reboot.

| Spec | Board | What is still open |
| --- | --- | --- |
| WIFI-AP-01 ([spec](specs/SPEC-wifi-ap-01-soft-ap.md), ADR 013) | M + T | LEG-37 run on both boards (no stack-overflow or watchpoint report, no watchdog reboot); a phone joins `ap_smoke` and loads `/`; the passphrase appears in no log or klog; the measured free-RAM floor replaces the 16 KiB pre-flight placeholder; the M5Stack Core variant if it is on the bench. |
| NFC-02 AC21-AC25 ([spec](specs/SPEC-nfc-02-flipper-level-nfc.md)) | T | Owner steps, own cards, `run nfc` from a shell with `dbt deploy` of the app. **AC21:** read a personal NTAG21x: type, UID and `Pages read = Pages total` shown; Save creates `/sd/nfc/<name>.nfc`; on a PC the file starts `Filetype: Flipper NFC device` / `Version: 4`, and a Flipper (if any) opens it; `battery_daemon` keeps reporting during the read. **AC22:** read a personal Classic 1K with the default keys, record the time; put a non-default key of the card in `/sd/nfc/assets/mf_classic_dict_user.nfc`, read again, the sector opens; Back during the dictionary run returns to the menu within 1 s; a second Read works with no reboot. **AC23:** Saved lists the files, the info screen shows them, Rename with the rotary on-screen keyboard works, Delete asks first; an NTAG holding a URL shows it in the NDEF view; a Wi-Fi NDEF tag shows SSID and key on screen and `klog` contains neither. LEG-37: a new 16 KiB app, record the stack high-water mark and `free`, look for `alloc failed`. The first real contact with the PN532 (NFC-01 AC13/AC14 were never run): a wake or reset problem in `libpn532` may surface here. **AC24:** clone a personal Classic 1K dump onto a Gen1a card, then onto a Gen2 card if the owner has one; reading the target gives the source dump (confirmation screen shows both UIDs first; a plain card must end with "the card refused a write", not a brick). **AC25:** Emulate NDEF of a saved NTAG holding a URL; a phone held on the T-Embed opens the same URL, Back stops it. **Headless first:** `run nfc probe` from a shell prints the PN532 firmware line (or `PN532 no answer (-errno)`) and, with a card on the reader, its type and UID length; the apps otherwise only draw on screen. **Headless run passed 2026-12-19** (T-Embed, #253): `run nfc probe` answered `PN532 IC 0x32 firmware 1.6 support 0x07` (exit 0), `nfc` loads with 28892 B exec and its heap in PSRAM. AC21-AC25 still pending. |
| NFC-02 headless run ([spec](specs/SPEC-nfc-02-flipper-level-nfc.md)) | M + T | **Passed 2026-12-19** on both boards (headless, sysbin with the new libdune flashed): smoke 8/8, 3 reboots with a clean klog, boot-stack free 1036-1180 B on the CardPuter and 1096-1112 B on the T-Embed, `g_shell` no longer logs the EFAULT, and `nfc` loads (24336 B exec, 13312 B data, 16384 B heap, 8192 B stack) and stops at a safe point. The PN532 answer was not seen: the apps only draw on screen, which `run nfc probe` now answers. Owner AC21-AC25 still pending (row above). |
| 25.7 ([spec](specs/SPEC-25-7-dbt-shell-run.md)) | M + T | **Passed 2026-12-18** (main `93e43421` `*-full`): `smoke.yaml` `--usb 3-2` and `3-4` `8 passed, 0 failed`, reboot OK; `run "echo hi"` `hi`, exit 0; `run "test 1 = 2"` exit 1 (`false` is not a board command: `[exit 127]`, exit 1); deploy of a CardPuter-built `snake` to T refused, exit 1. |
| Phase 28.5 ([spec](specs/SPEC-28-5-esp-idf-decoupling.md), ADR 065) | M + T | **Partial 2026-12-18** (main `140cd52e`, headless; boots by flash and `reboot`): release profile of each board, three boots each reach the launcher; boot-stack peaks M 4532/4436/4452, T 4520/4520/4520 of 5632 (least free 1100 B; `WORST_PEAK` M raised to 4532); banner `DuneOS 0.10.0 (ABI v10)`; T `ls /sd` lists the card; no `previous reset` line, 0 alerts. Open: three cold boots by power cut (owner). |
| EDIT-01 ([spec](specs/SPEC-edit-01.md)) | M + T | **AC19-AC21 passed 2026-12-18** (headless, `*-full`, branch at `9cb5cef0`): `edit` usage + `2`; `e13k.txt` (12289 B) too large, `ebin.bin` binary, `/sd` directory, each `1`; `run -b edit /sd/e12k.txt`, `ps` lists `edit` (M heap 16548/20480, stack 4288/6336; T 16512/20480, 3488/6336); `free` M 137348 -> 108524 B (largest 94208 -> 67584, exec pool 42992 -> 57284 / 65536, arena free 4384 -> 1564), T 231575 -> 223231 (data and heap in PSRAM); 0 `alloc failed`; `kill edit` ends it; `wc -c` 12288, no `.tmp`. 3 boots each, peaks M 4452/4484/4516, T 4520/4600/4536 of 5632 (`WORST_PEAK` T raised to 4600), 0 alerts, `test_crash` returns. **Open, human:** AC22-AC25 human: files -> a `.txt` -> Enter opens edit; type, Enter, Backspace across a line join, arrows; Esc on a dirty buffer opens the menu and Save and quit returns to files in that folder with the file selected; Esc at files' root returns to the launcher; `edit /sd/new.txt` creates a file, "Quit without saving" leaves it unchanged, typing past the 4 KiB room shows `Buffer full`; T: the knob moves one line per detent, a press edits the line through the on-screen keyboard, a hold opens the menu (Insert line below, Delete line, Save), the back key on a dirty buffer opens the quit menu; both: a saved file survives a power cycle, a `.tmp` left by an unplug during a save holds the complete new text. LEG-37: the app is new, 20 KiB pool, 6336 B stack: no watchdog or watchpoint report. |
| SCRIPT-01 ([spec](specs/SPEC-script-01.md), ADR 037) | M + T | AC22 of the spec, `cardputer-full` over CDC `usb_shell` and `t-embed-release`: `script01.sh a 'b c'` from `/sd/bin` prints only `PASS`, `$?` 0; a multi-line block typed at the prompt shows `> `, Ctrl-C at it drops it; the deepest path runs and one level more prints `shell: nested too deep`; after it `ps` `stack_used` is under `stack_size` minus 512, `free` within 1 KiB, no watchpoint report in `klog`; M: a multi-line `for` in `g_shell`; `selftest.sh` passes. **M passed 2026-12-18 (headless re-run, `cardputer-full`, fix `10c576b0`: the `$(...)` capture is read through a stack chunk):** 3 boots (boot stack peak 4388/4404/4356 of 5632, 0 alerts), `echo A$(echo hi)B` prints `AhiB`, `x=$(echo one two); echo "[$x]"` prints `[one two]`; (1) `script01.sh a 'b c'` prints 14 `PASS`, 0 `FAIL`, `ALL PASS`, `$?` 0; `selftest.sh` runs to `=== done ===` with `subst: hello world`; (5) `usb_shell` stack 7952/11264; (6) `free` 137352 -> 137352 B; (7) `klog` has no `EFAULT`/`outside app` line and no stack or watchpoint report; `test_crash` returns to the prompt. The earlier run on the same day had failed on both boards: `$(...)` returned an empty string because the heap capture buffer was refused with EFAULT (`usb_shell` has no heap pool); that run passed (2) a `for` block typed line by line shows `> ` and prints `L1 L2`, (3) Ctrl-C at `> ` drops the block, (4) depth 3 stops with `shell: nested too deep` without a crash, which this re-run did not repeat. **Open:** T (`t-embed-release`) re-run of the fix, and (8) the multi-line `for` in `g_shell` (M). |
| IR-03 ([spec](specs/SPEC-ir-03-flipper-parity.md)) | T | Owner's TV: Learn New Remote captures a power button (decoded or raw), naming it and the remote saves `/sd/infrared/<name>.ir`; Saved Remotes lists it, Send turns the TV off/on, rename and delete of a button and of the remote work, and a power cut mid-save leaves a whole file (AC27, AC31 partial). `ps` heap of `infrared` under its 16384 B, no watchpoint report, no watchdog reboot (LEG-37). **S3/S5 runs:** the CardPuter emits (a phone camera or the T-Embed in Learn sees GPIO44), `run infrared send` on the CardPuter and `run infrared learn 10` on the T-Embed agree on protocol, address and command (AC29), the CardPuter's read-access open fails with `ENODEV`, three cold boots per board with no canary, watchpoint, `alloc failed` or task-watchdog line (AC30, LEG-37), and 20 aborted universal sweeps with `free` within 1 KiB (AC31). **Headless run passed 2026-12-19** (T-Embed, #255): launch and `kill` of `infrared`, `ir_remote` and `ir_read` clean, no alert. AC27 still pending. **IR-03b (#256) run, both boards:** smoke 8/8, 3 reboots clean, boot-stack free 1132-1180 B on the CardPuter and 1080-1096 B on the T-Embed, INTERNAL free about 137.0 KB (CardPuter) and 245.6 KB (T-Embed); with the RMT TX encoder and ISR in flash the T-Embed `subghz txtest` is +0.10% and `noisetest` has 0 overflows; `run infrared learn 1` on the CardPuter prints `error: no receiver (19)`; CardPuter GPIO44 sent to the T-Embed in learn matched NEC 04/08, Samsung32 07/02, NECext 7C87/F40B and Kaseikyo 200280/3D0 (the GPIO44 emitter is confirmed). **Raw learn, cross-board 2026-12-19:** CardPuter to T-Embed raw records of 601 and 1001 durations were learned exactly (0% error, two tries each, no overflow, T-Embed `free` unchanged); a 201-duration record with two 40000 us spaces learned as `raw 101` because learn stopped at the first long gap, so RADIO-FOLLOWUP-01 implements SPEC-ir-03 Q6 (frames within 150 ms are one raw record, each gap kept as the app measured it, in both Learn and `infrared learn`); its board re-run is pending. **Still open:** the universal sweep and the BACK latency on screen, the AC14 corpus run, and `infrared` beside the resident set on the CardPuter (RADIO-FOLLOWUP-01: the launcher hands off to it, so the carousel path loads; from `run infrared` with the launcher resident it needs 24412 B of exec against a largest free extent of 15996 B, so it still says `Not enough space` until `kill launcher`). |
| LED-01 AC27-AC28 ([spec](specs/SPEC-led-01-addressable-leds.md), ADR 077) | M + T | **AC27, headless (LED-FIX-01 fixed the script's bare `ledbench` lookup and the `math` task-watchdog reset; its T-Embed run of `tests/board/ledstrip.yaml --usb 3-4` and the CardPuter run `--usb 3-2` are still pending, and with them the measured figures of the benchmark table of `docs/dev/sdk/led.md`, still "not yet measured"):** `dbt shell script tests/board/ledstrip.yaml --usb <port>` with the `*-full` SD apps: `ls /dev` lists `ledstrip0`; `ledbench frames 200` at least 500 fps, `capped 120` 60 +/- 3 fps; `cap` shows `est_ma` at most `max_ma`; `busy` EBUSY; `rmt` exits 0 with the strip open beside `/dev/lirc*` (T: the IR and sub-GHz emitters hold the other RMT blocks); `math` prints every line (fx at most 3900 ns/px, the figures go into the benchmark table of `docs/dev/sdk/led.md`); `free` before and after 20 `ledbench frames 10` within 256 B; no alert or `alloc failed`; `dbt system size` passes for `cardputer-full` and `t-embed-full`. LEG-37: a new driver, `.bss` and registration. **AC28, owner, no sound:** the test pattern shows the named colours in order (wire order, and on T the pin and the count of 8); `breathe` at brightness 10 flickers or steps nowhere; on T full white at full brightness stays visibly capped for 60 s with no reset and no USB drop; the strip is dark after BACK; fire, palette flow and rainbow cycle look smooth. A correction goes in `board.yaml` only. |
| SCRIPT-04 ([spec](specs/SPEC-script-04.md), ADR 074) | T (done 2026-12-18) | AC31 on `t-embed-full` passed headless over CDC; the figures are in the spec ("AC31 result"). The CardPuter keeps `main`'s shell, no run. |
| PWR-01 ([spec](specs/SPEC-pwr-01-screen-off-idle.md), ADR 051) | M + T | The idle knob works. Still to see: dark 60-62 s after last input, idle launcher and a drawing app; any key/detent/button wakes it; the waking input is swallowed in the launcher; no garbage after wake. **Also re-check `drv_fb_st7789` on T** (launcher, waves and gfx_demo draw, screen-off/on keeps the content). |
| SAFE-01 criterion 13 / 24.7 | T | Hold the side key at boot: the recovery pin reaches the shell console (`usb_shell` on the T-Embed since USB-04; criterion 16 passed on `jtag_shell`, before it). |
| AUDIO-01 AC17-AC20 ([spec](specs/SPEC-audio-01-i2s-audio.md)) | M + T | AC19 partial. The audible `tone`; T display after cold and warm boot; second `/dev/dsp` open gets `EBUSY`. |
| OSAL-03 ([spec](specs/SPEC-osal-03-picolibc.md), ADR 063) | M + T | **Passed 2026-12-18** (headless, unchanged `*-release` images from main `140cd52e`, both boards): `run test_posix_libc` 32 lines `ok` (incl. `strtod ERANGE`, `strtoimax ERANGE`, `errno per task`), `test_posix_libc: 32 checks, 0 failed`, `$?` 0; `ps`/`free` normal, launcher running. `test_posix_libc` is the only in-tree app that links the new names (`buildall` log). |
| SD-01 ([spec](specs/SPEC-sd-01-shared-spi-cs.md)) | M + T | Warm boots passed (3 each). Power-off boots; T `subghz_replay` CC1101 probe. |
| RELEASE-01 ([spec](specs/SPEC-release-01-version-and-dbt-release.md)) | M + T | The merged `.bin` boots. Catalogue `.dap` files copied to SD show up in the launcher. |
| RELEASE-02 ([spec](specs/SPEC-release-02-online-flash.md)) | M + T | `v0.5.0` is pushed (2026-12-14); the next run uses the current tag. From Chromium on the live page: full install erases without asking and boots to the launcher with `DuneOS 0.5.0 (ABI v5)` in klog (M enters download mode as the page says); `sd.zip` unzipped at the SD root shows its apps and the DuneOS splash logo in the launcher; an update with "Erase device" unticked keeps the saved WiFi network and a changed setting, with no `/data mount failed` in klog. |
| MAGIC-05 ([spec](specs/SPEC-magic-05-adc-calibrated-mv.md)) | M | `battery` read 4192 mV against 3864 mV earlier: compare with a multimeter, on battery and on USB (+-50 mV). |
| DBT-FLASH-01/02 | Windows | The `COMn` port check on a Windows host. |
| POSIX-03 slices A and B ([spec](specs/SPEC-posix-03-threads-and-time.md), ADR 060 addendum) | M + T | `run test_posix_threads` ends `0 failed` (AC14); the stop matrix `cond`, `sem`, `join`, `clock_nanosleep`, `sleep` logs `stopped at a safe point` under 1000 ms, never `forced` (AC15); `exit-main` returns status 0 with no assert (AC16); `test_posix_libc` and `test_pthread` built at the parent still pass (AC17). LEG-37: the stop path and the wrappers of the main blocking calls changed. **Passed 2026-12-17**, both boards: 57/57 incl. calendar; stop matrix cond/sem/join/clock_nanosleep/sleep at a safe point in 4-49 ms, never forced; exit-main rc 0; test_posix_libc 32/32, test_pthread ok. |
| POSIX-04 ([spec](specs/SPEC-posix-04-env-and-signals.md), ADR 064) | M + T | `run test_posix_env` ends `0 failed` and a second shell sees no leak (AC12); `run -b test_posix_signals term` then `stop` logs `caught 15` and exits 143, `ign` and `none` are forced inside the grace period, Ctrl-C on `int` gives 130 (AC13); `run test_posix_signals kill` and `nosys` end `0 failed` (AC13). LEG-37: the stop path, spawn and the blocking wrappers changed. **Passed 2026-12-17** (after the args-redirect fix), both boards: test_posix_env 9/9; signals kill 9/9 ("caught 15"), nosys 7/7, abort 134, raise-dfl 158, Ctrl-C "caught 2"; `ign`/`none` forced at 1000 ms, `term` at a safe point. The rc after Ctrl-C was not read (the test harness). |
| POSIX-05 ([spec](specs/SPEC-posix-05-spawn-and-wait.md), ADR 066) | M + T | `run test_spawn` prints `ok` on every line and ends `0 failed` (AC13); afterwards `ls /tmp` shows no `.exec_args.*`, `ps` only the resident services, `free` within 1 KiB of before, the launcher starts. LEG-37: a new launch path, new tasks and stacks: read the stack high-water marks of the spawned children and the free RAM with six children alive on the CardPuter. **Passed 2026-12-17** (after the forced-status and EAGAIN fixes), both boards: test_spawn 50/50; no `.exec_args.*` left; ps only the residents; launcher restarts. Stack marks and six-children RAM not read: `dbt shell script tests/board/posix-05-06.yaml --usb <port>` does it (`test_idle spawn 6 20000`: one parent `posix_spawn`s six children, `free` and `ps` while they live), shared with POSIX-06. **Stack marks and six-children RAM read 2026-12-19** (`tests/board/posix-05-06.yaml`, 19/19 both boards): children 2064/5120 B stack, parent 3872/5120; internal free with six children alive M 128580 → 62396 B (largest 94208 → 31744 B), T 237139 → 183215 B; all reaped, `ps` back to the residents. |
| POSIX-06 ([spec](specs/SPEC-posix-06-sockets.md), ADR 013) | M + T | `run test_posix_sock` ends `0 failed` (AC12); `run -b sock_smoke` then `kill sock_smoke` logs a safe-point stop, not "forced"; `free` within 1 KiB, `ping` and `tcp_client` work. LEG-37: network path, read the stack marks of a blocked `recv`. **Passed 2026-12-17** (after `LWIP_SO_RCVBUF`), both boards: test_posix_sock 29/29; sock_smoke kill at a safe point in 2 ms; ping 0% loss, tcp_client HTTP 200. Blocked-recv stack marks not read: the same script (`tests/board/posix-05-06.yaml`) parks a `test_idle sock` child in a socket `recvfrom` and a `test_idle select` one; read their `ps` stack column. **Blocked-recv stack marks read 2026-12-19** (same script, both boards): a task blocked in a UDP `recvfrom` 2864/5120 B, in `select` 2320/5120 B. |
| POSIX-07 ([spec](specs/SPEC-posix-07-conformance-suite.md)) | M + T | Build and deploy the suite apps (`dbt buildall`, then `dbt deploy` from each `apps/user/posix_suite/<area>`), then `python3 tools/dbt.py shell script tests/board/posix-suite.yaml --usb <port> --log suite.log`; `python3 tools/dbt.py posix --record suite.log --board <board>`, `python3 tools/dbt.py posix`, commit `tools/dbt/posix_results.json` and the page. AC12: `free` after the suite within 1 KiB of before, `ls /tmp` and `ls /sd/posixts` hold nothing of the suite, `ps` shows only the resident services, klog has no alert. FAILs found become their own roadmap items. **Run 2026-12-19** (branch `factory/posix-07` d3de0903, headless, `*-full` sysbins from main `2742bbfd`, suite apps on the SD): both boards 82 pass, 9 fail, 0 unresolved, 4 unsupported (a crashed sequence was completed by re-running the remaining apps alone). FAILs, same on both: `time_gm` l30 (`now > 1000000000`), `fdio_fcntl` l46, `fdio_null_zero` l68, `thr_cancel` l334, `sync_rwlock_basic` l97, `sig_sets` l46, `sig_kill_probe` l81, `sig_kill_self` l94, `spawn_end_modes` l234 (`thr_stacksize` l76 also failed once on M). **The full script does not finish on either board**: after a failing `thr_cancel` the next launch hits a kernel exception (cause 28, load/store) and the board resets on the interrupt watchdog (T: loading `posixts_sync`, pc in the app exec pool, vaddr 0xa8; M: once loading `posixts_sync`, once in `posixts_spawn` with vaddr 0xa5a5a64d, a freed-memory pattern); the SD is not mounted after that reset until a second reboot. Each app run alone ends cleanly. **Fixed on the branch after the run** (re-run pending): the crash was an app ending with a thread still running (the leaked `thr_cancel` worker), which kept executing in the freed exec/data pools; the supervisor now deletes every thread of an exiting app before unload (`thread_reg.c`, host suite `test_thread_reg`, regression case `spawn_exit_with_live_thread`). `fdio_null_zero`, `fdio_fcntl` and `sync_rwlock_basic` were kernel defects, fixed (the recorded results of `posixts_fdio` and `posixts_sync` are dropped until the re-run). `time_gm`, `sig_sets`, `sig_kill_probe`, `sig_kill_self`, `thr_cancel`, `thr_stacksize` were case defects (kill reaches children only, cancel is ENOSYS, the clock is not set at boot, the macros of `<signal.h>` do no range check, a 32 KiB stack does not fit the CardPuter); the child kill is now `spawn_kill_child`. `abort` in a child ends as exit status 134, an honest `partial` row (`spawn_abort_status`). **Re-run 2026-12-19** (head 9e334486, kernel and `*-full` sysbin flashed from the branch, so a LEG-37 run; suite apps on the SD): **the full sequential script finished on both boards with no reset** (the `thr_cancel`/`posixts_sync` crash is fixed; `spawn_exit_with_live_thread` passes on both, klog shows `'posixts_spawn' exited with 1 thread(s) still running — stopped`). M: 92 pass, 1 fail, 0 unresolved, 5 unsupported; T: 90 pass, 3 fail, 0 unresolved, 5 unsupported. FAILs: `sig_kill_self` l110 (`rc == -1 && err == ESRCH`, both boards), `spawn_kill_child` l280 (`kill(pid, SIGTERM) == 0`, T only), `spawn_wait_options` l312 (`waitpid(-1) == -1 && errno == ECHILD`, T only). AC12 is not met: `ls /tmp` still holds `posixts_rb` after the suite on both boards (script step 30 fails), and `free` after the suite shows `services` +40 KB and largest internal block 94208 to 35840 B on M (29756 to 70576 B; T 36124 to 75588 B), a drop to be explained (the sockets app, or a leak) before AC12 closes; `ps` shows only resident services. Klog of the suite and of 3 reboots per board: no alert, no panic. Boot-stack peak M 4452 (suite boot), 4516/4532/4596 B on reboots; T 4536/4600/4600 B of 5632 B (margin >= 1032 B). Smoke script 8/8 on both boards. **Fixed on the branch after the re-run** (re-run pending): `sig_kill_self` used SIGUSR1, which `kill()` refuses with `EINVAL` (only 0, SIGINT, SIGTERM, SIGKILL are accepted); it now sends SIGTERM and expects `ESRCH`. `spawn_kill_child` failed on the T-Embed because `kill()` on a child whose task had not run yet returned `EAGAIN` (the child is registered before its task starts): the request now stays pending on the slot and ends the child at its first safe point (same for the shell's Ctrl-C path, `duneos_child_stop`); `spawn_wait_options` likely followed from it (a child left behind). `/tmp` `rename()` onto an existing name left two files of that name, so `unlink` of the target left `posixts_rb` behind: it now replaces the target. The 40 KB `free` drop is the TCP/IP stack and radio driver started by `posixts_sockets` through `duneos_wifi_init()` (no teardown exists; AC12 says so), not a leak. **Re-run 3 2026-12-19** (head f9a59510 = fe1b69a8 merged with main, kernel and `*-full` sysbin flashed from the branch, so a LEG-37 run; suite apps on the SD): **the full script finished on both boards with no reset, and `ls /tmp` holds nothing of the suite** (only system state files; `ls /sd/posixts` empty, `ps` resident services only). M: 93 pass, 0 fail, 0 unresolved, 5 unsupported; T: 93 pass, 0 fail, 0 unresolved, 5 unsupported (`thr_cancel`, `sig_mask`, `sig_wait`, `sig_pause`, `sig_suspend`); `sig_kill_self`, `spawn_kill_child` and `spawn_wait_options` now pass on both. `free` before/after the suite: M used 215828 to 254108 B (+38280), T used 123548 to 161904 B (+38356), the net stack staying resident as expected. Smoke script 8/8 on both boards; klog of 3 reboots per board has no panic, end of stack, alloc failed, watchdog, canary, EFAULT or nested hit. Boot-stack peak of 5632 B: M 4452 (suite boot), 4532/4468/4596 on reboots; T 4552 (before suite), 4552/4600/4536 on reboots (margin >= 1032 B).  |
| TLSF-01 AC11/AC12 ([spec](specs/SPEC-tlsf-01-pool-ownership.md)) | M (AC11); M + T (AC12) | `test_pthread` spawned with `heap_size`: `heap_used` back to 0, `internal_free` within 64 B. Ten boots and handoffs of launcher/tetris/wifi/radar with no corruption; stack high-water marks recorded. AC11 CardPuter run 2026-12-17: pool exit 0, free delta 0, `heap_used` not sampled. AC12 CardPuter 10 boots 2026-12-17 from the shell: 0 alerts (launcher 3792/5856, tetris 2944/5120, wifi 3600/6656 B); radar did not start (RADAR-CP-01, fixed, to re-run). AC12 T-Embed 10 boots 2026-12-17 from the shell (`t-embed-full`): 0 alerts (launcher 3040/5824, tetris 2560/5120, wifi 3024/6656, radar 2800/4992 B); only the launcher handoff path (needs key input) and the CardPuter radar re-run are still open. **2026-12-18** (main `140cd52e`, `cardputer-full`): CardPuter radar re-run passed, 10 boots, `run -b radar` from the shell each time: radar runs (DATA 3492, stack 2736-2816/5072, heap 3956/12288 B), boot-stack peaks 4372-4452 of 5632, 0 alerts, no `failed to start`/`alloc failed`. Open: the launcher handoff path (key input, owner). **New failure, T-Embed `t-embed-full`:** radar left running past 5 s (no LD2450 connected) resets the board on the task watchdog, twice (`previous reset: task watchdog — starved: IDLE0; CPU 0: 'radar' prio 2`); killed within 5 s it is fine. Not re-run. **2026-12-19** (main `2742bbfd`, `t-embed-full`): radar with no LD2450 ran 20 s under `run -b` (stack 2816/5024, heap 49300/57344), no watchdog reset, killed at a safe point; the earlier 5 s task-watchdog reset did not reproduce. Open: the launcher handoff path (owner). |
| 24.14 criteria 18/19 ([spec](specs/SPEC-input-portability.md)) | T, M | T: rotary direction and one notch per item. Both: the vkbd vs the line editor. |
| MEM-01 B0-B9 ([spec](specs/SPEC-mem-01-launch-memory.md), ADR 008/023 addenda) | M + T | B0: M, D1 commit only: record the `alloc failed` line the launcher hits (H1 says the relocation buffer). B1/B2: M, `cardputer-full` / `cardputer-release`, no keypress: launcher drawn, no `failed to start`, no `alloc failed`, `launch mem:` transient peak at most (largest before - 8192); record the line and the boot-to-launcher time against fd4713c. B3: both boards, `free` after boot: INTERNAL free/largest, arena, exec pool, kernel-ready figures, written into each `ram_budget.yaml` `null`; the gate's S1 prediction within 4 KiB. B4: M, delete one `<app>.dr` and `/tmp/.iconcache`, `restart launcher`: exactly one iconcache start (background, or the handoff line), >= 1 rendered, 0 failed, 0 unreadable, exit 0, icon back, no `EFAULT`. B5: M, five open/leave cycles: exec pool used identical after the 1st and 5th. B6: T, `t-embed-release` and `t-embed-gfx`: B1 and B4; `ps` shows both together unless S2a said `does not fit`. B7: both boards, `head -c 100 /bin/ls.dap > /sd/apps/bad.dap`, run `iconcache`: `unreadable 1`, non-zero exit; remove the file. B8: both, three cold boots reach the launcher, no watchdog or watchpoint report. B9: M, `stop launcher` then `run launcher`: starts, logs `launch mem:`. |
| ICONS-04 ([spec](specs/SPEC-icons-04-app-glyphs.md)) | M + T | After `dbt system deploy`, each launchable app shows its own glyph on M and T. |
| ICONS-02 ([spec](specs/SPEC-icons-02-svg-icon-cache.md), ADR 023 addendum) | M + T | After `dbt system deploy`: the launcher shows the style-B icons, 56/36/28 px on M and 64/40/32 px on T, drawn 1:1 with no scaling artefact, crisp on both panels. Delete one `/sd/share/icons/dune/<size>/<name>.dr`: the generic icon shows, `iconcache` runs in the background and the icon appears. Plugged to a PC (USB host owns the card): `iconcache` writes nothing. Check at least one dark and one light theme (`ui_icon_theme_set`). |
| SETTINGS-02 ([spec](specs/SPEC-settings-02-persisted-preferences-theme.md), ADR 054) | M + T | (a) Pick a non-default theme in Settings: Settings re-themes at once. (b) Back in the launcher the bars and carousel use the new palette; icons come from `/sd/share/icons/<theme>/<size>/`, or `iconcache` renders the missing ones and the carousel repaints. (c) After a reboot the theme is still the chosen one. (d) First boot after erasing `userdata`: the theme is `dune`. (e) No `alloc`/`ENOMEM`/stack canary in `klog` across (a)-(c). Also look for unreadable apps that mix literal colours with a light theme, and record the sizes above. |
| SETTINGS-07 ([spec](specs/SPEC-settings-07-input-prefs.md), ADR 042 amendment) | M + T | T: (a) Settings → Input → wheel inverted, then the launcher: one detent moves one item the other way, and waves' latched pan flips too. (b) hold 1000 ms: a 700 ms knob hold validates and a 1000 ms hold opens the action menu in wifi; 400 ms: a 500 ms hold opens it. (c) both choices survive a reboot. (d) "board" restores 600 ms and the wiring direction. M: the Input panel offers no editable row, launcher/settings/files navigate as before, and no new `klog` deny line at any libinput app's start. |
| UI-ALPHA-01 (ADR 054 and 058 addenda) | T, M | T: after `dbt system deploy` with a wallpaper chosen, the bars are a translucent grey, labels have no box, icon corners show the wallpaper; with no wallpaper the bars are solid; the `frame:` line's `bg_us`, `bar_us`, `icon_us` against TEMBED-UI-02's. M: the launcher looks as before and its frame figures do not move. Owner's look at the bar opacity (`bar_pct`) per theme. |
| SETTINGS-08 ([spec](specs/SPEC-settings-08-wallpaper.md), ADR 054 addendum) | M + T | (a) With no `wallpaper` pref the launcher looks as before. (b) Settings → Wallpaper → the sample: the launcher shows it behind the carousel on the category screen and on an app carousel, and the bars, labels and icons stay readable under `dune` and `nord-light`. (c) Several fast moves on the knob or keys leave no garbage and each repaint finishes: record the time per notch. (d) With the file deleted, or no SD at boot, the launcher shows the plain background and does not crash. (e) After a reboot the choice is still there. (f) No `alloc`/`ENOMEM`/stack canary/end-of-stack watchpoint in `klog` across (a)-(e). Measure the CardPuter `settings` and `launcher` sizes (not measured at delivery) and check the launcher `.bss` stays within +128 B of 11872. |
| SHELL-BG-01 ([spec](specs/SPEC-shell-bg-01.md), ADR 032 addendum) | M + T | **Passed 2026-12-18** (headless, main `140cd52e`, `*-full`, both boards): B1 `run -b /bin/wifi_daemon.dap` prints `[bg] wifi_daemon`, `$?` 0; B2 `ps` lists it; B3 `iw scan` answers; B4 `run hello_world` prints its line; B5 `ls /bin` and `free` print only their own output; B6 `stop wifi_daemon` then `iw scan` prints the `run -b` hint; B7 `wifi_daemon &` starts it, `$?` 0; B8 `run -b /sd/apps/nope.dap` `$?` 1; no `stdout:` line in klog, no reboot. The ESP-IDF WiFi init log lines reach the console when the daemon starts. T: `stop wifi_daemon` was `forced after 1000 ms, no safe point` (M: safe point after 793 ms). |
| SHELL-SPAWN-01 ([spec](specs/SPEC-shell-spawn-01.md), ADR 059) | M + T | Board run 4 (3b864637): all pass on the CardPuter and T-Embed except M11. **M11 met 2026-12-18** (main `140cd52e`, `cardputer-full`): with `wifi_daemon` up and associated (`WiFi driver initialised`, `connected`, no `internal RAM tight`), `stop launcher` / `start launcher` relaunches it; INTERNAL free 78100 B, largest 36864 B; arena free 3640 B. Ctrl-C on a foreground `poll_smoke` gives 130. |
| SETTINGS-04 ([spec](specs/SPEC-settings-04-backlight.md), ADR 056) | M + T | AC20: Settings → Brightness shows visibly distinct steps with no flicker and no audible whine (M: 10, 50, 100; T: 10, 30, 60, 100; if the T steps cycle erratically switch its `display.backlight.mode` to `pwm`). AC21 (M): save 30 %, launch `gfx_demo`, the panel stays at 30 %. AC22: save 30 %, wait for screen-off (60 s), a key/detent/button wakes it at 30 %. AC23: save 30 %, reboot, the splash is already at 30 % with no 100 % flash; after erasing `userdata`, boot shows 100 %. AC24: no `alloc`/`ENOMEM`/canary in `klog`, the `duneos_pwr` stack high-water mark recorded, and M `/board.info` `heap_free` at most 1 KiB below main before and after. |
| ASSETS-01 ([spec](specs/SPEC-assets-01-flash-minimal-sd-assets.md)) | M + T | `cardputer-full` / `t-embed-gfx` with an SD from `dbt system deploy`: splash logo, per-app and category icons read from the SD, SD and flash apps listed together. Card removed: still boots to the launcher, procedural splash, `settings` listed, `reboot` and `usbmode` work. Also confirms `t-embed-gfx` flashes. |
| DUP-02 ([spec](specs/SPEC-dup-02-st7789-shared-layer.md)) | M + T | launcher, waves, gfx_demo: correct colours (red is red), no shifted rows/columns, same orientation as before; CardPuter now also gets `RAMCTRL`. |
| DUP-05 ([spec](specs/SPEC-dup-05-known-yaml-writer.md)) | M | `iw join` adds a network; wifi lists it as known and joins without a psk prompt; add a second and Forget one; after reboot `/data/wifi/known.yaml` is exactly right and wifi_daemon reconnects. Settings' known count matches. |
| DUP-01 criterion 16 | M | The launcher grid before/after the shared ELF reader. |
| RESET-01 ([spec](specs/SPEC-reset-01-usb-touch-recovery.md)) | M + T | B1: from a normal boot `dbt reboot --download` reaches the ROM port (303a:0009), then `dbt flash kernel` and `dbt system flash` reflash. B2: after `run test_block` `usb_shell` echoes nothing, `dbt reboot --download` still reaches the ROM port with no physical action, then the reflash works. B3: same blocked state, plain `dbt reboot` brings DuneOS back and `usb_shell` answers. B4: opening the CDC port at 115200 in a terminal and closing it 10 times, and esptool's reset sequence against the CDC port, reset nothing. No stack-overflow or end-of-stack watchpoint report. |
| BRICK-01 ([spec](specs/SPEC-brick-01-no-unrecoverable-board.md)) | M | **Partial 2026-12-18** (headless, main `140cd52e`, `cardputer-full`; kernel `--build-only` passes): `run test_hang`: the CDC port dropped about 8 s after the command and came back 1 s later by itself, `usb_shell` answers, klog `previous reset: task watchdog — starved: IDLE0; CPU 0: 'test_hang' prio 2`. `run test_crash` `$?` 1, prompt back, no reboot. `test_hardening` run six times: step 4 `exited (code 125)` after `[KERN] WDT: app 'test_hardening' timeout`, step 3 127, no reboot (step 2, divide by zero, exited 0 instead of 127). 2 min idle in the launcher, launches from `/bin` and `/sd/apps`, a 754320 B `cp` on `/sd`: no reboot. Open: the liveness hook (menuconfig build) and the 20 MB MSC copy (owner). |
| USB-04 ([spec](specs/SPEC-usb-04-tembed-usb-drive-safe.md)) | T | Flash `t-embed-release` over JTAG one last time (`dbt flash kernel` + `dbt system flash`). With the launcher on screen, the PC copies a file of at least 20 MB to the drive and reads it back with an identical checksum; then `reboot download` from the CDC shell and `dbt flash kernel` + `dbt system flash` reflash the board. No button press, no disassembly, no watchdog reboot in `klog`. |
| USB-04 | M | A 20 MB MSC copy and its read-back still work (regression of the shared MSC code: `--wrap` callbacks, SD command-stream lock). No stack-watchdog report. Superseded in the default config by SD-BUSY-01: only meaningful with `usb.msc` set. |
| SETTINGS-05 AC12-AC17 ([spec](specs/SPEC-settings-05-sd-card-panel.md), ADR 055) | M + T | Panel info (AC12), Eject then Remount five cycles (AC13), T-Embed display and CC1101 still work after each (AC14), busy refusals with an fd or an MTP session open (AC15), Format of an 8 GB or larger card with no watchdog reboot (AC16), LEG-37 stack run across all of them (AC17). Exact wording: the spec's "Acceptance record (board-run wording)". |
| SDTOOL-01 ([spec](specs/SPEC-sdtool-01-sd-shell-command.md), ADR 055 addendum) | M + T | (a) M, with the card that cannot be mounted today: `sd info` says `unmountable`; `sd format --yes` exits 0; `ls /sd` lists the empty root; `sd info` says `mounted` with FAT type, size, free space and cluster size. (b) Both: with an MTP session open on the PC, `sd eject`, `sd remount` and `sd format --yes` each exit non-zero naming the MTP holder, and `sd info` shows the session. (c) Both: `sd eject`, `sd remount`, `sd info`, the T-Embed display and CC1101 still working after each step. (d) Both: `sd format --yes` from `usb_shell` with `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` armed: no watchdog reboot, no stack watchpoint (LEG-37, the format now runs on the shell's task). |
| PROC-01 ([spec](specs/SPEC-proc-01-kill-ps.md)) | M + T | **Passed 2026-12-19 on both boards.** T passed 2026-12-19 headless (main `2742bbfd`, `t-embed-full`): `kill battery_daemon` printed the stopped line, no `ps` row after 5 s, `services` showed `stopped always`, a second `kill` printed `no running app` (exit 1), `kill nosuch` exit 1, `start` brought it back; M passed 2026-12-18 (below). History: **Failed 2026-12-18** (headless, main `140cd52e`). `*-default`: `ps`/`services` list the services; `kill wifi_daemon` (T: `battery_daemon`) prints the expected line, 5 s later no `ps` row, `services` shows `stopped always`, a second `kill` prints `no running app`, `start` brings it back. **`kill usb_shell` on M printed `kill: 'usb_shell' stopped (start usb_shell relaunches it)` and killed the shell** (klog `'usb_shell' stopped at a safe point after 103 ms`); recovered with the 2400-baud touch. Cause: the self check compares the target task with the calling task (`svc_target`, `supervisor.c`), and `kill` now runs as a spawned child, never in the shell's task. Not run on T (no shell to recover it). Both `*-recovery`: `ps`, `services`, `kill nosuch` answer. Open: the self check, then `kill usb_shell` on both boards. Rerun 2026-12-18 on `fix/board-run-1218-findings` (merged with main `9e2e720f`), M `cardputer-full`, headless: **passed on M**: `kill usb_shell` prints `kill: 'usb_shell' is this shell`, the shell keeps answering, `ps` still lists it, `klog` has no `'usb_shell' stopped at a safe point`; `kill wifi_daemon` prints `kill: 'wifi_daemon' stopped (start wifi_daemon relaunches it)`, `ps` has no row, `start wifi_daemon` brings it back. 3 cold boots, boot stack peak 4436/4516/4468 of 5632, 0 alerts, `test_crash` returns to the prompt. T not run (`kill usb_shell` is not run there by rule; the board was without a shell from another branch's run). |
| RADAR-WDT-01 | T | `t-embed-full`, no LD2450: `run -b radar`, wait 15 s: no `previous reset: task watchdog` after a reboot; `ps` still lists radar. **Passed 2026-12-18** on `fix/board-run-1218-findings` (main `93e43421` merged), headless, on T `t-embed-full` and M `cardputer-full`: `ps` lists radar after 15 s, no reset record, 0 alerts, `kill radar` stops it. |
| INIT-AFTER-01 | T + M | 10 boots of `t-embed-full`: `launcher` and `battery_daemon` start every time, logs `after-dep: released 2 service(s) waiting on 'splash'`. **Passed 2026-12-18** on the same branch, headless: T 10 of 10 `reboot`s with both running and the `released 2` line, boot stack peak 4520-4616 of 5632, 0 alerts, `test_crash` returns; M 3 cold boots, launcher up each time. |
| SD-BUSY-01 ([spec](specs/SPEC-sd-busy-01-quiet-sd-while-host-owns.md)) | T + M | CardPuter build, then enumeration on both boards (the transport has never run: [`docs/dev/usb-mtp.md`](docs/dev/usb-mtp.md) "Limits and untested areas"). The PC opens the board over MTP and copies a 20 MB file to `/sd` and back with an identical checksum. During the copy the launcher still lists SD apps, an SD app launches, and the board writes a file under `/sd`. No sdmmc error in the CDC console, no watchdog reboot. `reboot download`, then reflash, without touching the board. |
| MTP-02 ([spec](specs/SPEC-mtp-02-stable-handles.md)) | T + M | On both boards, PC on USB, headless, a card of about 755 files or more (ICONS-02 icon cache, 11 themes): (1) the CardPuter kernel builds with no new warning in the MTP files; (2) enumeration is still CDC + MTP and `mtp-detect` shows no PTP warning, VendorExtensionID 6 and model "DuneOS Storage"; (3) `mtp-files` then `mtp-getfile` of `/board.info` and 3 icons of 3 themes succeed, none answers 0x2009, SHA-256 matches; (4) gvfs browses three icon directories, `/board.info` and `/apps` with no EIO; (5) whether `gio mount mtp://DuneOS_DuneOS_Storage_000001/` opens is recorded; (6) a 20 MiB SendObject then GetObject has the same SHA-256, write at least 150 KB/s, read at least 90 % of 270 / 201 KB/s; (7) during it the board writes under `/sd` and the launcher launches an SD app, with no sdmmc error and no watchdog or liveness reboot; (8) the `usbd` stack high-water mark is recorded and the end-of-stack watchpoint is silent (LEG-37); (9) free internal heap on the CardPuter with a session open, before and during a transfer; (10) `reboot download` and reflash without touching the board. Results in [`docs/dev/usb-mtp.md`](docs/dev/usb-mtp.md) "Board run (MTP-02)". |
| DEPLOY-01 ([spec](specs/SPEC-deploy-01-mtp-msc.md)) | T + M | On both boards in MTP mode, no target argument: (1) `python3 tools/dbt.py system deploy` sends the whole profile SD tree, 0 failed, exit 0, time recorded; (2) a second identical run sends 0 and skips every file; (3) after one rebuilt app a run sends exactly the changed files; (4) after a reboot the launcher lists and launches the deployed SD apps; (5) if a `usb.msc` build is cheap to flash, `dbt system deploy` with no argument finds the MSC drive and writes to it. Results in [`docs/dev/usb-mtp.md`](docs/dev/usb-mtp.md) "Board run (DEPLOY-01)". |
| SETTINGS-03 ([spec](specs/SPEC-settings-03-board-info.md)) | M + T; `kincony-A16` | `cat /board.info` seen 2026-12-18 (main `140cd52e`, M and T, `*-release` and `*-full`): `version: 0.10.0` (the row's 0.5.0 predates the version bumps), `sd_slot`, `battery`, `wifi`, `backlight` all `true` on both. Open: About shows the kernel version; M with `battery_daemon` stopped: Battery "service off"; no card: `/sd` "no card" (owner's eyes); LEG-37 display-less frame on `kincony-A16`. Q9 sign-off pending. Figures: spec Measurements. |
| GFX-AUTO-01 ([spec](specs/SPEC-gfx-auto-01-banded-draw.md), ADR 058) | M + T | Run 2026-12-16 passed (see spec); owner visual check passed 2026-12-16; open: radar on T-Embed. |
| PSRAM-EXEC-01 ([spec](specs/SPEC-psram-exec-01-study.md), ADR 057) | T | Default-on board run passed 2026-12-16 (`docs/dev/psram-app-exec.md`). Not measured yet: a launcher median of 5 restarts, a like-for-like load-time table, and the LEG-37 run of the load path on `main_task`. |
| VFS-NATIVE-01 S2 ([spec](specs/SPEC-vfs-native-01.md) AC12-AC15, ADR 062 S2) | M + T | **Passed 2026-12-17** on both boards (R1-R4, R6, AC14; boot stack 4356/5632 B (M), 4440/5632 B (T); 0 alerts besides the forced stops fixed by DEVREAD-01). R1 boot (`VFS ready` lists the same mounts, boot stack peak against 4436/5632 B (M) and 4440/5632 B (T), internal free against 134748 B (M) and 233891 B (T)); R2 files incl. `ls /dev`, `ls /tmp`, `echo a > /tmp/t; cat /tmp/t`, a 3-stage pipeline; R3 `run poll_smoke` (idle 0, key or dial 1) and `kill` while blocked (`stopped at a safe point`); R4 TWDT-01 repro three times, then 10 run/kill cycles of launcher/settings/wifiscan, no `select: no free waiter`; R6 `sd eject`/`remount` and MTP. AC14: `/dev/ttyUSB0`, `shellpipe`, `input/event0`, `gpiochip0`, `fb0` (T), `dsp`, `shot0` through the launcher, `files`, `tone` and `snake` interactively. |
| VFS-NATIVE-01 S4 ([spec](specs/SPEC-vfs-native-01.md) AC21-AC25, ADR 062 S4) | M + T | **Passed 2026-12-17** on both boards: R7 first (a /data marker and the owner's prefs survive flashing only the new kernel; the flash root mounts unformatted), boot stack peak 4324/5632 B (M) and 4408/5632 B (T), internal free 137504 B (M) and 231395 B (T); R2 files on /, /data, /tmp, /sd; R6 sd eject/remount and a 300 KB MTP round trip with identical md5; 0 alerts. |
| VFS-NATIVE-01 S3 ([spec](specs/SPEC-vfs-native-01.md) AC16-AC20, ADR 062 S3, ADR 013 addendum) | M + T | **Passed 2026-12-18 except AC17** (headless, main `140cd52e`, `*-full`): R1 three boots each, `VFS ready (/ /data /sd /tmp /dev)`, boot-stack peaks M 4452/4372/4388, T 4440/4520/4440 of 5632 (above the 4324/4408 references, at least 1112 B free), INTERNAL free M 140176 B, T 231543 B, no `NO_MEM`; T boot 2 of 3 started neither `launcher` nor `battery_daemon`: `splash` exited before init queued its `after: splash` services, and nothing releases a service whose predecessor already exited (`init.c`). R3 `poll_smoke` windows `timeout` when idle, `kill` while blocked in `poll()` `stopped at a safe point after 101-103 ms`. R4 the TWDT-01 repro three times then 10 kill/relaunch cycles of launcher/settings/wifiscan on each board: no reset, no forced stop, no `no free waiter`. R5 both boards: associated, `tcp_client` gets `HTTP/1.1 200 OK`, `ping` 4/4; `sock_smoke` (PC peer to the board on :5555) reports `[0] socket, 1 bytes`, `[1] timeout`, `[2] socket, 1 bytes`, `poll(POLLOUT) r=1 revents=0x4`, and `kill` while `blocking in select on socket` stops it at a safe point (0-2 ms). AC17 not reached: `tcp_client` ends within about 1 s, so 20 `run -b`/`kill` pairs found it already gone; a run after them is not refused (no `EMFILE`/`ENFILE`). Open: AC17 with a client that holds its connection. Not counted: the T-Embed radar watchdog reset (TLSF-01 row). |
| VFS-NATIVE-01 S5 ([spec](specs/SPEC-vfs-native-01.md) AC26-AC29, ADR 062 S5) | M + T | **Passed 2026-12-18** (headless, main `140cd52e`, `*-full`, both boards): R1 as in the S3 row (peaks M up to 4452, T up to 4520 of 5632 B against the 4404/4472 references, at least 1112 B free; INTERNAL free M 140176 B, T 231543 B), `usb_shell` and klog on CDC; `/sd` write and read back, `/data` marker kept across a `reboot`; `dbt system deploy --mtp` 24/24 (M) and 42/42 (T) deployed; WiFi + `tcp_client` + `sock_smoke` as in the S3 row; `poll_smoke` kill at a safe point. No `ESP_ERR_NO_MEM`/abort from a VFS registration. |
| 24.12 spidev and termios ([spec](specs/SPEC-24-12-spidev-termios.md), ADR 019) | M + T | **Partial 2026-12-18** (headless, main `140cd52e`, `*-full`): both boards boot three times with `/dev/spidev1.0 registered`, no `driver table full`, no end-of-stack report. M: `gfx_demo` `kill` stops at a safe point after 11 ms and a relaunch works (it exits by itself after a few seconds, code 0); `g_shell` and `gfx_demo` run together with no `conflict` line when `wifi_daemon` is stopped; with `wifi_daemon` up `gfx_demo` is refused (`alloc failed: exec pool 3228 B (largest free extent 3192 B)`). `g_shell` logs `syscall: ptr ... outside app 'g_shell' bounds — EFAULT` once. T: `ls /sd` works during `subghz_scan`; `kill subghz_scan` stops at a safe point (0 ms), relaunch works, no `forced after`. M `/board.info` `heap: 306488`. Open: everything that needs eyes or hands (drawing, screen-off/wake, `subghz_scan` chip identity on screen, `uart_echo` jumper, LD2450 targets, T `/dev/uart0` loopback), and the `heap_free` comparison against a `main` figure. |
| DEVREAD-01 (ADR 060 addendum) | M + T | **Passed 2026-12-17** on both boards: files, snake (after Game Over) and tone killed three times each stop at a safe point in 2-8 ms, no forced stop, 0 alerts. |
| N4 (ADR 013 addendum, ADR 060 addendum; ABI 8) | M + T | **Headless part passed 2026-12-18** (main `140cd52e`, `*-full`, both boards): boot and launcher; `run poll_smoke` idle windows `[0] timeout`, `[1] timeout`, `[2] timeout` (poll returns 0); `run -b poll_smoke` then `kill` while it waits with no timeout: `stopped at a safe point after 101-103 ms`, no forced stop; Ctrl-C on the foreground run gives 130; `wifi_daemon` connects on both. No Backtrace, liveness reset or watchdog in these sections. Open: the key/dial windows (1 with `POLLIN`) and an input app by hand (owner). |
| HEAP-PSRAM-01 (ADR 008 addendum) | T | **Passed 2026-12-18** (headless, main `140cd52e`, T-Embed, `t-embed-release` and `t-embed-full`): every heap pool above 8 KiB is placed in PSRAM per the `launch mem:` line: `splash` 16384 B (psram), `launcher` 917504 B (psram), `tetris` 32768 B (psram), `radar` 57344 B (psram); pools of 8 KiB or less stay internal (`subghz_scan` 4096 B (heap), `sock_smoke` 8192 B (heap)). |
| LAUNCHER-03 (ADR 068) | M + T | LEG-37: link set and stack depth changed. Kernel and sysbin from `140cd52e`, then the branch, same SD and theme: category screen and first carousel `dbt screenshot` identical; launch and exit reopens on the app; T-Embed `g_shell` asks "Run anyway?" (Back cancels, OK launches); deleting a theme's SD icons starts iconcache once and repaints; no stack report in `klog`. Partial 2026-12-18 (headless, *-full, baseline origin/main `88b3ad30` on the same SD): 3 cold boots each to the launcher, boot stack peak M 4420/4372/4452, T 4440/4456/4440 of 5632, no reset record, 0 alerts; category screen `dbt screenshot` pixel-identical to main on T (only the battery cell differs, battery_daemon was down on the main capture) and on M in 1 of 3 captures (the other 2 had the status-bar title cut to `Dun`/`Dune`; main gave 4 of 4 identical captures, while main's own launcher was also caught half-drawn once that night, a label cut to `W`, so this looks like capture timing but is not proven); M: `rm -r` of the theme's SD icons and a reboot start iconcache once (exit 0), the 72 icons come back; launcher stack M 3872/5840 B; `test_crash` returns to the prompt. Open (needs owner): first carousel capture, launch-and-exit reopen, T `g_shell` "Run anyway?", the repaint after iconcache by eye. |
| SDK-SLIM-01 ([spec](specs/SPEC-sdk-slim-01.md)) | M + T | LEG-37: every app's bytes change. Three cold boots each board; launcher, settings (beside launcher + WiFi on M), files, snake, tetris, waves, wifi, gfx_demo, i2cscope; status bar battery cell, text and rotary/keyboard navigation unchanged. Passed 2026-12-18 (headless): 3 boots each, boot stack peak 4372-4456 B, no alert; every app listed starts (gfx_demo runs its 6 s demo and exits 0), settings beside launcher + WiFi on M; ping OK; `test_crash` returns to the prompt. Not checked: the screen by eye, navigation. |
| SDK-SLIM-02 ([spec](specs/SPEC-sdk-slim-02.md)) | M + T | LEG-37, end-of-stack watchpoint armed: 3 cold boots, no alert; Settings → `nord-light`, reboot: launcher, settings, files, wifi, snake, tetris start in it, icons from `/sd/share/icons/nord-light/`; back to `dune`; `, ; _ g j p q y *` unchanged; T: launcher labels over the wallpaper unchanged; M: settings beside launcher + WiFi; `run test_crash` returns to the prompt. Partial 2026-12-18 (headless, `*-full`, sysbin with `/share/themes.bin` flashed from the branch merged with main `9e2e720f`): 3 cold boots each, boot stack peak M 4452/4372/4372, T 4520/4456/4440 of 5632, no reset record, 0 alerts (T boot 2: `launcher` and `battery_daemon` never started, `'splash' exited` logged before their deferral, the INIT-AFTER-01 race, also on main). `theme: nord-light` written to `/data/settings/prefs` as settings does, reboot: launcher, settings, files, wifi, snake and tetris start on both boards and `dbt screenshot` shows them in nord-light (tetris keeps its dark playfield), the launcher icons switch with the theme; `dune`, then the owner's theme, set back the same way. M: settings and files (a file named `_,;gjpqy*` at the top of the list) pixel-identical to main below the status bar, whose only difference is the battery and clock cells; settings starts beside launcher + `wifi_daemon` (internal free 53412 B, largest 31744 B). `test_crash` returns to the prompt. Not checked: T labels over the wallpaper against main (the T-Embed had no shell for the main capture), and which file the launcher opens (no log line names the icon path). Note: `dbt system deploy --profile` copies whatever each app's `build/` holds, so a deploy after building the other board puts that board's `.dap` files on the card (files, snake and tetris then exit 10 on M); this run redeployed after a CardPuter `buildall`. |
| RAM-GC-01 (ADR 022 addendum) | M + T | LEG-37: every app's bytes change. Boot both boards to the launcher, three cold boots; a few shell commands (`ls`, `ps`, `cat`); a UI app (settings, files); WiFi (`wifi_daemon`, wifiscan); `run test_crash` returns to the prompt. No stack-overflow or end-of-stack report, no watchdog reboot. **Passed 2026-12-17**, both boards, *-full: 3 boots each to the launcher, boot stack peaks M 4436/4420/4356, T 4424/4440/4456 of 5632, no reset record, 0 alerts; ls/cat/ps, WiFi + ping, files and wifiscan run beside launcher + WiFi on the CardPuter (settings is still refused there: exec pool needs 20860 B, largest free extent 20312 B), settings/files/wifiscan on the T-Embed, test_crash returns to the prompt. |
| PORT-P4-01 ([spec](specs/SPEC-port-p4-01-guition-headless.md), ADR 072) | Guition P4 | **Run 2026-12-18** (USB 3-1, headless): R1-R3, R5-R7 passed, R4 not met (no SD); the run fixed `.sdata`/`.sbss` in RISC-V apps (`-msmall-data-limit=0`) and declared `main_task_stack: 5120`. Transcript in the spec, "Board run 2026-12-18". |
| PORT-P4-02 ([spec](specs/SPEC-port-p4-02-sdmmc.md), ADR 055 and 072 addenda) | Guition P4 | R1-R6, R8, R9 passed 2026-12-18 (`SD mounted at /sd — SDC 1.9 GB, 4-bit, 20000 kHz`); R4 passes at 71f3ea86 (the slot is rebuilt per card), LEG-37 run of the `ls` change passed on the CardPuter and the T-Embed (3 boots each, supervisor stack peak 3748 of 7168 B at most). R7 hot pull passed; remount after a re-insert and `ls` on a dead card were fixed afterwards (723ac727), **board re-run pending** with the card-out boot. Full record in the spec. |
| PORT-P4-03 ([spec](specs/SPEC-port-p4-03-dsi-display.md), ADR 075) | Guition P4 + M + T | AC16 R1-R6 passed 2026-12-18 (flush 16.8 ms full / 1.4 ms rect, deferred flip, 60.06 Hz, free 542127 B; see spec), AC17 H1-H6 by eye, then LEG-37 on M (3-2) + T (3-4): 3 boots, `gfx_demo`, `splash`, `launcher`, `settings`, `snake`, `tetris`, `run test_crash`, no canary/watchdog. Lane rate 500/34; 750/28 is a YAML edit. |
| PORT-P4-08 ([spec](specs/SPEC-port-p4-08-hardfloat.md), ADR 072) | Guition P4 | **Passed 2026-12-18**, AC16 R1-R9 (`sinf` x1000 475-1514 us). Found and fixed on the board: the loader placed sections on 4 B, splitting a double constant across a `lui` window. |
| PORT-P4-09 ([spec](specs/SPEC-port-p4-09-audio.md)) | Guition P4 | Owner only: H1 a tone is audible and clean, H2 the PA raises without a pop, H3 the mic picks up speech. Run a build without `DUNEOS_AUDIO_PA_HOLD_OFF`; agree the sound first. The headless run (`tests/board/guition-audio.yaml`) passed 2026-12-19. |
| PORT-P4-10 ([spec](specs/SPEC-port-p4-10-companion-firmware.md)) | Guition P4 | R2-R4 passed 2026-12-19 (read-only); R6-R8 owner (first C6 update). |
| M5CORE-01 ([spec](specs/SPEC-m5core-01-board.md)) | M5Stack Core (`/dev/ttyUSB0`), T-Embed (3-4), CardPuter (3-2) | Headless AC16 **passed 2026-12-20** (`tests/board/m5core-01.yaml`, 21/21, three boots: the four services, `0x68`/`0x75` on I2C0, `charge: 100%` on USB, klog clean, no `gpio_pullup_en`/`spi_bus_add_device`/`ESP_ERR_NO_MEM` in the capture; boot-stack peak 4288/4176/4224 of 5632, recorded in `WORST_PEAK`). LEG-37 smoke on the T-Embed **passed 2026-12-20** (`tests/board/smoke.yaml`, 8/8, `t-embed-default` built from this branch). **Open: the same smoke on the CardPuter (`--usb 3-2`, board not connected at the time); owner AC17: the launcher shows the theme's true colours, the panel is upright and fills the screen, A and C move, B opens, holding A or C goes back, holding B opens the menu, the board is silent from power-on.** |
| BALA-01 ([spec](specs/SPEC-bala-01-balancing-app.md)) | M5Stack Core with the M5Bala base (`/dev/ttyUSB0`) | **Declared deviation (Q17):** the dead-zone lift of the motor command goes through a 19.5 ms lag (`LIFT_TAU_S`), not "no output filter"; the unfiltered lift chatters the simulated plant. **Headless klog steps:** the Core's klog ring is in DRAM, so the script reads a plain `klog` per boot. **Headless AC31:** the 2026-12-20 run found two faults, fixed: `bala` (35.3 KB of code, down from 37.3 KB with the unused identification code kept out of the image) cannot load beside the launcher (24 KB free), so the script stops the launcher first; and `/tmp/bala.txt` stayed empty because `/tmp` refuses a new file below its 32 KiB reserve once bala holds its pool, so the script creates the file before `run -b bala`. **Rerun passed 2026-12-20** (37/37, motors off; figures in the spec, AC41). H6 `free` is −3028 B, of which −2116 B is a plain launcher stop/start: the restarted launcher's heap falls back from the fragmented arena to the kernel heap. That fallback is an open supervisor finding, not bala's. `tests/board/bala-headless.yaml` in one `dbt shell script` session, motors never enabled; paste the transcript here (probe, timing max <= 5000 us, 60 s run with `overruns 0` and `i2c_err 0`, `stop` and `kill` each logging `bala: motors 0 (stop)`, `bala_safe: base zeroed` on three boots, a clean klog). **Owner sessions, owner at the bench, AC32-AC37:** O0 signs and model measurements motors off (`motor_sign`, `swap`, `yaw_sign`, `imu.axes`, wheel radius, pendulum length), O1 wheels in the air (Wheel test, BACK, `stop bala`, 40 degree cut-off stop within 100 ms), O2 balance 60 s and recovery, O3 steps and the 180 degree right turn, O4 trim and save, O5 reset with the wheels running (record the time from reset to stop). No automated step enables the motors. **LEG-37 (the `/dev/klog` write, which changes what every board links):** 3 cold boots with `free` and a clean `klog` on the M5Stack Core (`/dev/ttyUSB0`), the T-Embed (USB 3-4) and, when connected, the CardPuter (USB 3-2), plus a `write()` to `/dev/klog` from an app showing `[I][<app>] ...`, before merge. |
| POSIX-02 (`apps/user/test_posix_libc`, ADR 022 link model) | M + T | **Passed 2026-12-18** (headless, both boards): `test_posix_libc.dap` from main `140cd52e` deployed to the SD, unchanged `*-release` image, `run test_posix_libc` prints `ok` on every line and `test_posix_libc: 32 checks, 0 failed` (the 22 POSIX-02 checks plus the OSAL-03 ones), `$?` 0; `ps`/`free` normal, launcher running. Side finding: `buildall` fails to link `test_posix_threads` on main (`environ`, `setenv`, `unsetenv` defined twice: app and the relinked `libdune_env.o`). |
| SUBGHZ-03 ([spec](specs/SPEC-subghz-03-raw-capture.md), ADR 071) | T (M: non-regression) | AC12/AC13 headless over `usb_shell` on `t-embed-release`, `subghz_replay` deployed: ten `run subghz_replay selftest` print `ok` with `matched >= 18`, `free` within 1 KiB, no canary/watchpoint/`alloc failed`/watchdog line; one UI record kept and one discarded. **Rerun 2026-12-18 (headless, merged with main `93e43421`, devfs table 40):** `/dev/lirc1` and `/dev/ttyUSB0` registered, no `driver table full`, `usb_shell` answers. AC12/AC13 headless **passed**: ten `run subghz_replay selftest` print `ok runs=20 matched=19`, exit 0; `selftest.sub` has the RAW header, `Frequency: 433920000` and a `RAW_Data:` line; internal `free` 231063 then 230979 B; 0 alerts, no `alloc failed`, no watchdog line. **AC10 failed:** `launch mem` reads data 18956 B (ceiling 18432) and stack 6880 B (spec: 8192); exec 12924 B and heap 32768 B are within. 3 boots: boot stack peak 4520 of 5632, 0 alerts, `test_crash` returns. The UI record path (AC13) and AC14 need a person. |
| SUBGHZ-04 slices 1+2 headless run ([spec](specs/SPEC-subghz-04-flipper-parity.md)) | T + M | **Passed 2026-12-19** (headless over `usb_shell`, merged main): T-Embed smoke 8/8, 3 reboots clean, boot-stack free 1032-1096 B; `selftest: ok runs=20 matched=19` (twice); `noisetest: ok overflows=0 words=2947 edges_per_s=294`; `txtest: ok samples=5000 expected_us=2496500 measured_us=2498956 out_of_band=-22` (+0.098 %); internal free delta 100 B. CardPuter smoke 8/8, 3 reboots clean, boot-stack free 1132-1180 B, splash exit now logged at info. Owner BR1, BR3 and BR7 still pending. |
| SUBGHZ-04 slices 3+4 ([spec](specs/SPEC-subghz-04-flipper-parity.md), ADR 071 addendum) | T | No kernel change: host and build gates only. Headless on `t-embed-full` with `subghz.dap` on the SD: `run subghz selftest` x10 prints `ok`, `run subghz noisetest` prints `ok overflows=0`, `run subghz txtest` prints `ok` (the arguments of `subghz_replay`, unchanged); `launch mem subghz` reports data, heap and stack in PSRAM. Owner, one bench session: BR2 Read decodes a static remote (a rolling-code one shows "rolling code" and no key to send); BR4 the Key file sent from Saved triggers the receiver; BR5 the Analyzer shows a frequency within 100 kHz of 433.92 MHz while the remote is held; BR6 Rename, Delete and Info on a saved file, then the file opens on a PC under its new name; BR8 the BR1 capture committed as `tests/host/fixtures/subghz/owner_remote.sub` and decoded by `test_sub_decode` (only if BR2 finds a static protocol). **Headless run passed 2026-12-19** (T-Embed, #254): `subghz selftest ok runs=20 matched=19`, `noisetest ok overflows=0 edges_per_s=332`, `txtest ok samples=5000 expected_us=2496500 measured_us=2498976 out_of_band=-22`, `free` identical before and after. Owner BR1-BR8 still pending. |
| SUBGHZ-04 ([spec](specs/SPEC-subghz-04-flipper-parity.md), ADR 071 amendment) | T | Slices 1+2. Headless, gates merge (LEG-37, kernel and HAL change on the T-Embed): `run subghz_replay selftest` x10 prints `ok`; `run subghz_replay noisetest` prints `ok overflows=0` with `free` within 1 KiB and no watchdog, canary or `alloc failed` line; `run subghz_replay txtest` prints `ok` (5000 samples in S +-1 %, band refusal); 3 cold boots with GPIO3 (strapping) untouched, boot-stack margin >= 844 B. Owner, one bench session with a 433.92 MHz remote: BR1 Read RAW with the default threshold gives a file with no noise tail and a positive first value; BR3 that capture, replayed, triggers the remote's own receiver (static-code remote); BR7 a file made on a Flipper opens and sends. BR2, BR4, BR5, BR6, BR8 need slices 3 and 4. |

Closed by the 2026-12-14 run (no longer listed): OSAL-02 board run 1, TLSF-02, TLSF-03, STACK-01,
SHELL-02, TMPFS-01..03, LOADER-01, SUP-03/03b/03c, DBT-FLASH-01/02 (bar Windows), 24.9.5, LEG-35, DUP-07/08.

Further open runs stay with their own entries: the INPUT-02/03a/03b/03c acceptance criteria, ENC-01 and
ENC-02, SETTINGS-01 AC9-AC14, the launcher categories (LAUNCH-01), BQ27220 on the T-Embed, and
the other board-gated items of §6bis and §6ter.

---

### M5CORE-01 — the M5Stack Core as a board

- [~] **The M5Stack Core** ([spec](specs/SPEC-m5core-01-board.md)): a plain ESP32 (16 MB flash, no PSRAM, 320x240 ILI9342C on SPI3, buttons A/B/C, IP5306 battery, MPU9250), image `m5stack-core-default`, shell on the CP2104 port. Four board keys came with it: `display.invert`, `hold_low_pins`, `buttons[].pull_up` and `imu` (the capability `imu` emits the chip's bus and address; the IMU library and the M5Bala balancing app are BALA-01). Delivered on the host and build gates; board runs open (§6 "Pending board runs"). No ABI bump.
- [~] **BALA-01 — a self-balancing app for the Core on the M5Bala base** ([spec](specs/SPEC-bala-01-balancing-app.md)): `apps/user/bala` balances, drives, turns and does tricks (a 180 degree right turn among them), with its gains derived by an LQR from a documented plant model and its balance tilt trimmable; the tilt estimator is the complementary filter, not the Kalman filter the spec (Q1) preferred, because the closed-loop simulation (AC3) measured the Kalman filter's tilt error above the complementary filter's in the trim-error scenario (0.32 against 0.06 degrees RMS), so the spec's fallback applies and the Kalman filter stays selectable; `apps/system/bala_safe` zeroes the base at every boot. Built on reusable SDK pieces: `sdk/control` (PID, Kalman, complementary filter, ramps, dead-zone compensation, state feedback, LQR), the IMU in `sdk/sensor` (`imu.axes` in `board.yaml`), `sdk/motor` (the base) and the `sdk/ui` gauge widgets. Delivered on the host and build gates, closed-loop plant simulation included; the headless run and the owner sessions are open (§6 "Pending board runs"), and the row stays `[~]` until AC32-AC37 pass. The remote over WiFi is BALA-02. No ABI bump.

### Phase 28 — Espressif RISC-V ports: ESP32-C6 + ESP32-P4

**Depends on the Finished Xtensa product milestone** (above), which since 2026-12-17 includes the POSIX section, the end of Phases 26 and 27 and Phase 28.5: it opens when that milestone's port inventory is complete, and that inventory ([`project/port-inventory.md`](project/port-inventory.md)) is its plan.

**Goal: validate that `arch/*/arch.cmake` really works on a second ISA.** The ESP32-C6 and ESP32-P4 are RISC-V but stay under ESP-IDF — same build system, new arch. If something breaks, it is a gap in the abstraction, not in the tooling.

**Unifying the `arch.cmake` guards** — foundations laid in Phase 24, what remains is the non-ESP-IDF use:

- [x] **`DUNEOS_ARCH` variable introduced**: the triple guard (`CONFIG_IDF_TARGET_ARCH_XTENSA` + `IDF_TARGET_ARCH` + `DUNEOS_ARCH`) is already in place in `arch/xtensa_esp32s3/arch.cmake`. [detail](project/roadmap-archive.md#r-037)
- [ ] **Check the guard outside ESP-IDF**: test that a non-ESP-IDF toolchain plugin (Phase 29) can indeed activate an arch by setting only `DUNEOS_ARCH=<value>` before the configure step.

**Prerequisite: modularise the loader AND the exception handler (debt inherited from Phase 24)** — blocking before adding a second arch, otherwise all the ISA-specific code gets duplicated:

- [ ] **`duneos_arch_ops_t` interface**: define in `kernel/duneos_loader/include/duneos/arch_ops.h` a struct `{ int (*apply_reloc)(void *base, const Elf32_Rela *r, ...); const char *arch_name; }` that the arch registers through `duneos_loader_register_arch_ops(&ops)`. loader.c becomes arch-agnostic.
- [ ] **Extract the Xtensa logic from `loader.c`** into `arch/xtensa_esp32s3/reloc/loader_reloc_xtensa.c` (the stub has existed since Phase 24 but was never filled in — around 150 lines to move: R_XTENSA_32, R_XTENSA_SLOT0_OP, R_XTENSA_ASM_EXPAND, R_XTENSA_DIFF8/16/32 + the `apply_slot0_op` helper).
- [ ] **`duneos_arch_exception_t` interface**: define in `kernel/duneos_kernel/include/duneos/arch_exception.h` a struct `{ void (*install_handler)(int core_id, void (*on_crash)(int slot_id, uint32_t cause, uint32_t pc, uint32_t sp)); }`. The supervisor registers its `on_crash` callback once; the arch takes care of installing the real ISA-specific handler that unpicks the XtExcFrame / `mcause` / Cortex-M Fault status.
- [ ] **Extract the Xtensa exception handler from `supervisor.c`** into `arch/xtensa_esp32s3/exception/exc_xtensa.c`: `xt_set_exception_handler`, `xt_exc_handler`, `XtExcFrame`, `EXCCAUSE_*`, `XCHAL_EXCCAUSE_NUM`, the `app_exception_handler` helper and its dispatch through PS.INTLEVEL. supervisor.c keeps only the generic `on_crash` callback, which talks about slots (not CPU frames).
- [ ] **Update `arch/xtensa_esp32s3/arch.cmake`**: add `loader_reloc_xtensa.c` + `exception/exc_xtensa.c` to `DUNEOS_KERNEL_SRCS`. Likewise for `arch/riscv32/arch.cmake` when it is filled in (`reloc/loader_reloc_riscv.c` + `exception/exc_riscv.c`).
- [ ] **Validation**: `dbt flash kernel --build-only` on the CardPuter passes with the reloc + exception code in the arch files, not in loader.c / supervisor.c. Crash test (Phase 20 `test_hardening`): the crashing app is still intercepted and the slot killed cleanly.

**ESP32-C6 (RISC-V, RV32IMC)** — the RISC-V arch is then trivial to add because loader.c has been neutralised:

- [x] **`arch/riscv32/arch.cmake`** (PORT-P4-01, [ADR 074](docs/adr/072-riscv32-arch-layer.md)): the three-signal guard; it compiles the portable HAL files of `arch/xtensa_esp32s3/hal/` (a later rename) and `reloc/loader_reloc_riscv.c`.
- [x] **`arch/riscv32/reloc/loader_reloc_riscv.c`**: the RISC-V relocation arithmetic, extracted from `loader.c` and host-tested (`test_reloc_riscv`) [detail](project/roadmap-archive.md#r-038)
- [ ] **`arch/riscv32/hal/hal_*.c`**: none needed by the P4 (the ESP-IDF peripheral APIs are shared); the C6 ADC may need one.
- [x] **`tools/dbt/toolchain/esp_idf.py`** finds `riscv32-esp-elf-gcc` and `buildall` builds RISC-V apps; LEG-24 closed.
- [ ] **`boards/esp32c6-devkitc/board.yaml`** + `bspgen`: the RISC-V reference board.

**ESP32-P4 (RISC-V RV32IMA, dual-core HP + LP)** — added without a new architecture:

- [~] **PORT-P4-01, the Guition JC4880P443C headless slice** ([spec](specs/SPEC-port-p4-01-guition-headless.md); the vendor spells it P443C, early press P433C). Delivered: `boards/guition-jc4880p443c`, bspgen `psram_type: hex` and `chip_rev_min`, the P4 kernel and `buildall`, two devkits in CI. Board run 2026-12-18 (§6): R1-R3, R5-R7 passed, R4 not met (no SD). It fixed `.sdata`/`.sbss` in RISC-V apps (`-msmall-data-limit=0`) and set `main_task_stack: 5120`. Opened before the Xtensa milestone closed (owner).
- [~] **PORT-P4-02, SD card on the Guition over SDMMC slot 0, 4-bit** ([spec](specs/SPEC-port-p4-02-sdmmc.md)): `sd_card: {interface: sdmmc, ...}` in bspgen (P4, LDO 4 at 3.3 V), the legacy SDMMC host in `vfs.c` behind the board's `DUNEOS_SD_SDMMC`, every command under the SD lock and `sd/xfer`, slot rebuilt per card, dead mount replaced on remount. SPI path and Xtensa unchanged. Hot-pull run open (§6).
- [ ] **hal_sd.h**: the SD host (SPI and SDMMC) sits in `vfs.c` as direct ESP-IDF use; a port outside ESP-IDF (Phase 29) needs it behind a HAL interface.
- [~] **PORT-P4-05** ([spec](specs/SPEC-port-p4-05-wifi.md)): Guition WiFi, board run passed.
- [~] **PORT-P4-09** ([spec](specs/SPEC-port-p4-09-audio.md)): Guition audio, headless board run passed 2026-12-19; owner listening checks H1-H3 pending (§6).
- [~] **PORT-P4-10, companion firmware, Guition C6 first** ([spec](specs/SPEC-port-p4-10-companion-firmware.md), [ADR 076](docs/adr/076-companion-firmware.md)): `companions:`, `firmware/catalogue.yaml`, `/dev/companion<N>`, `fwupd`, `dbt companion`. Runs open (§6).
- [~] **PORT-P4-03, Guition MIPI-DSI display** ([spec](specs/SPEC-port-p4-03-dsi-display.md), [ADR 075](docs/adr/075-mipi-dsi-framebuffer-and-wide-screens.md)): portrait 480x800 `/dev/fb0`, rotation 0, vsync-flipped DPI buffers; scale by short side; libgfx/ui past 320 px. Gates done, board run open (§6). Open: panel sleep, `shot`, a runtime orientation switch (apps re-read `FB_GET_INFO`).
- [x] **PORT-P4-08, P4 apps are hard-float** ([spec](specs/SPEC-port-p4-08-hardfloat.md), [ADR 072](docs/adr/072-riscv32-arch-layer.md) decision 4): `-mabi=ilp32f` from the cpu's ISA string, float ABI checked at build and load, the four branch relocations applied, `math.h` linkable (float-only `*f` code on the P4), FPU save area in the stack size, app `test_float`. Gates done, Xtensa bytes unchanged, board run passed (§6). No ABI bump.
- [ ] **Next slices, from the driver gap**: GT911 touch; battery on GPIO53; USB HS OTG; app crash containment on RISC-V; the C6 reference board.
- [ ] **Smoke test**: a RISC-V `hello_world.dap` on the C6 and the P4. The loader must reject an Xtensa `.dap` with a clear message.

> **What this phase proves**: an Espressif RISC-V chip = only a new `board.yaml`. `arch/riscv32/` covers the C3, C6, H2 and P4 — no duplication.

---

### Phase 28.5 — ESP-IDF decoupling of the entry point, the build root, and dbt

**Why this phase:** Phase 21 moved `build_kernel`/`flash_kernel`/`monitor` into the toolchain plugin, but five residual ESP-IDF fronts remain on the kernel and dbt side. Since the owner decision of 2026-12-17 this phase is part of the Finished Xtensa product milestone and so gates Phase 28 as well as Phase 29 (the first port outside ESP-IDF): it fixes the core/SDK boundary every port must respect, and a port written before it would be redone. Audit done 2026-05-19.

**Front 1 — Entry point split (`main/` → `kernel/duneos_boot/` + `platform/<sdk>/`):**

- [x] **The SDK-agnostic boot** is `kernel/duneos_boot/duneos_boot.c`, `void duneos_boot_run(void)`: the 16 steps of the old `main.c`, no SDK header, the SDK reached through `duneos/platform.h` (four hooks). [detail](project/roadmap-archive.md#r-039)
- [x] **`platform/esp_idf/duneos_entry/`**: `app_main()` calls `duneos_boot_run()`; `platform.c` holds the USB-Serial-JTAG console, the reset cause and the boot-stack size; `vfs_esp.c` is the console passthrough moved out of `kernel/` (ADR 065).
- [x] **Entry for future ports**: the same shape under `platform/<sdk>/` (`int main(void) { duneos_boot_run(); }` on the pico-sdk); written with the first target (Phase 29).
- [x] **`main/` removed.** Open: the board run (§6).

**Front 2 — SDK-agnostic build root:**

- [x] **Root `CMakeLists.txt`** reads `board.yaml`'s `sdk:` (default `esp-idf`) and includes `platform/<sdk>/setup.cmake` before `project()` [detail](project/roadmap-archive.md#r-040)
- [x] **Root `sdkconfig.defaults`** is labelled at the top as the ESP-IDF Kconfig fragment, consumed only for `sdk: esp-idf`; its two overlays are applied by `platform/esp_idf/setup.cmake`.

**Front 3 — dbt audit findings:**

- [x] **`tools/dbt/setup.py`** (61 ESP-IDF references): it is an IDF install wizard (clone esp-idf, install.sh, export.sh, find_idf_root, build_idf_env, etc.). [detail](project/roadmap-archive.md#r-041)
- [x] **`tools/dbt/tui.py`** (51 references): hardcoded labels `"ESP-IDF v6.0.x"`, `"IDF v6"`, `"echo ~/esp/esp-idf > .duneos_idf"`. [detail](project/roadmap-archive.md#r-042)
- [x] **`tools/dbt/flashimg.py`** (12 references): `_find_esptool()` + a direct esptool call to flash the sysbin partition. [detail](project/roadmap-archive.md#r-043)
- [x] **`tools/dbt/kernel.py`** (4 references): clean usage through `plugin.find_toolchain_root()` but writes `.duneos_idf` hardcoded (`_IDF_FILE.write_text(...)`). [detail](project/roadmap-archive.md#r-044)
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

- [x] **`dbt flash kernel --build-only` stays green** after fronts 1-3 on the boards that built before (CardPuter, T-Embed, DevKitC, kincony-A16) [detail](project/roadmap-archive.md#r-045)
- [x] **The Phase 29 RP2040 rebuild can start** without touching the kernel core code or dbt — only adding `tools/dbt/toolchain/pico_sdk.py` + `arch/arm_cortex_m/`.

> **Estimated cost**: one week of focused work. Much mechanical refactoring (sed + grep), little design. The real complexity is in the root CMakeLists.txt dispatch (front 2), which mixes two incompatible build systems.

---

### Phase 34 — Network stack and wireless links — HIGH PRIORITY (owner, 2026-12-20)

The network stack was left behind for too long. The model is Linux's: the kernel exposes link-agnostic
interfaces and mechanisms, userspace daemons and declarative config files hold the policy, apps are plain
socket programs that never know which link a client came through. WIFI-AP-01's app-owned access point is an
interim API; its AP-specific board runs are replaced by NET-SVC-01's.

Specified, in order:

- [~] **NET-CORE-01** — delivered on the host and build gates (**ABI 13**, [ADR 079](docs/adr/079-network-interfaces-netdev-layer.md)); board runs open (§6 "Pending board runs"): LEG-37 on both boards and the Guition, the AP kill loop (`tests/board/net-core-01-kill-loop.yaml`) and the RAM record. Generic network interfaces (`wlan0`, `ap0`, `eth0`, `lo`), Linux `SIOC*` ioctls, per-interface addressing and default route, `NET_ADMIN` permission, the dead-stack fix of a caller killed in a TCP/IP request ([spec](specs/SPEC-net-core-01-netdev-layer.md)).
- [ ] **NET-SVC-01** — declarative network config under `/etc` overridable in `/data`, a station daemon and a hostapd-like AP daemon, the `ap` command and the Settings panel; STA, AP, STA+AP are configuration ([spec](specs/SPEC-net-svc-01-network-mode-and-web-services.md)).
- [ ] **NET-CORE-02** — Ethernet on the same layer, one TCP/IP start; needs the kincony-A16 on the bench ([spec](specs/SPEC-net-core-02-ethernet-on-netdev.md)).

To specify, roughly in this order:

- [ ] **TLS** — mbedTLS behind an SDK/kernel seam, a certificate store, HTTPS and MQTT over TLS clients, time sync (SNTP) as its prerequisite.
- [ ] **Name services** — DNS resolver API, mDNS (`<board>.local`) and service discovery.
- [ ] **Application protocols in the SDK** — HTTP client, MQTT client, WebSocket, an optional web portal service that gathers app backends under one address.
- [ ] **IPv6**, then **NAT / forwarding and a packet filter** between interfaces (uplink + AP for clients).
- [ ] **Network update** — fetch and install a signed image or app over the network (ties to Phase 32 signatures).
- [ ] **Bluetooth** — BLE (GATT server/client, advertising, HID) and Classic on the ESP32, then nRF52 boards (owner has some); a link-agnostic `/dev` or socket shape decided by its own ADR.
- [ ] **LoRa** — SX127x/SX126x drivers (`/dev` radio node, the CC1101 precedent), then LoRaWAN; owner has boards.
- [ ] **Other links** — cellular modem over PPP, USB networking (CDC-NCM/ECM), each a link driver on NET-CORE-01's layer.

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

---

### Phase 34 — Network ([ADR 078](docs/adr/078-third-party-stacks.md))

#### WiFi on the blob alone (WIFI-BLOB-01..05)

Spec: `specs/SPEC-wifi-blob-01-blob-only-wifi.md`. The WiFi driver reaches the radio through the Espressif blob and DuneOS's own OS adapter, with no `esp_event`, `nvs_flash`, `esp_wifi` wrapper or (on the WiFi path) `esp_netif`. Stages 03 to 05 wait for NET-CORE-01.

- [ ] **WIFI-BLOB-01**: `third_party/DEPENDENCIES.yaml` and its gates, `dbt deps --check` / `dbt deps report`, a tracing build option, `project/wifi-blob-inventory.md` and the RAM baseline. Code delivered; the baseline board runs are open, and `dbt release` does not ship the manifest's `notice` texts yet (only `NOTICE`).
- [ ] **WIFI-BLOB-02**: the OSAL grows what the adapter needs (event groups, recursive mutexes, queue send-to-front, in-ISR query, per-task semaphore, tick conversion, max priority, a microsecond one-shot timer) and a ratchet on the Espressif-only FreeRTOS identifiers. Code delivered; the LEG-37 boot run on the four bench boards is open.
- [ ] **WIFI-BLOB-03**: DuneOS's adapter on ESP32-S3; events reach `hal_wifi` without `esp_event`.
- [ ] **WIFI-BLOB-04**: the blob's NVS is served from RAM; the PHY calibration record lives in the `phy_init` partition; `nvs_flash` leaves the S3 images.
- [ ] **WIFI-BLOB-05**: the plain-ESP32 adapter; the M5Stack Core image carries no `esp_event`, `nvs_flash`, `esp_wifi` wrapper or `esp_netif` object.
