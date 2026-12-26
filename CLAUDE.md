# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

**DuneOS** is a minimalist OS for Espressif microcontrollers (ESP32-S3, plain ESP32, ESP32-P4 / RISC-V) built on ESP-IDF; the first port off ESP-IDF is planned for the Flipper Zero. Its core goals:

- Dynamically load separately-compiled applications (`.dap` / `.elf` files) from an SD card at runtime (similar to Flipper Zero `.fap` files)
- Expose a partial POSIX layer (files, threads, time) via PicoLibc (ESP-IDF v6 default libc) + ESP-IDF VFS
- Provide declarative board configuration (YAML → generated C header), inspired by Zephyr Device Tree

**Current dev board:** M5Stack CardPuter (ESP32-S3FN8 — 8 MB embedded flash, **no PSRAM**).
**Reference board:** ESP32-S3-DevKitC (with PSRAM).
**Toolchain:** ESP-IDF v6.1.1, CMake, `xtensa-esp32s3-elf-gcc`.

## Build & Test Commands

```bash
# First-time setup (or after switching boards):
echo m5stack-cardputer > .duneos_board                       # gitignored, per-developer
echo COM13 > .duneos_port                                    # gitignored, used by dbt system flash
python tools/duneos-bspgen.py boards/m5stack-cardputer/board.yaml  # generates sdkconfig.board, partitions.csv, board_config.h, idf_target.txt

# Build kernel: idf.py build  (or IDE equivalent)
# Flash kernel: idf.py -p COM13 flash
# Monitor:      idf.py -p COM13 monitor

# Switching boards needs no clean: dbt builds in build-<board>/ with its own sdkconfig
# (python tools/dbt.py flash kernel). A raw idf.py in build/ still needs idf.py fullclean.

# Build a DuneOS app
cd apps/user/test_exit
python ../../../tools/dbt.py build
python ../../../tools/dbt.py deploy E:\   # E: = SD card drive

# Inspect built ELF
python ../../../tools/dbt.py info

# Build sysbin image + flash it (LittleFS image with /init.yaml + embedded apps; the
# image mounts at the root, so its paths carry no /flash prefix)
python tools/dbt.py system flash            # uses .duneos_port

# Interactive TUI (board picker, init editor, build/flash actions)
python tools/dbt.py tui

# Headless board run (no person): one command, or a checked-in script; --usb picks one of two boards
python tools/dbt.py shell run "ps" --usb 3-2
python tools/dbt.py shell script tests/board/smoke.yaml --usb 3-4

# --- Gates. CONTRIBUTING.md is the list; this runs what the machine can run. ---
python tools/dbt.py test                     # non-zero when a gate merely could not run
python tools/dbt.py test --fuzz --qemu       # the two opt-in gates as well
```

`CONTRIBUTING.md` ("Before you open a pull request") is the single copy of the
pre-PR gate list; `docs/testing.md` is how to write a test.

## Repository Structure

```text
DuneOS/
├── platform/<sdk>/                  # One directory per SDK (ADR 065): setup.cmake (included by the root
│                                    #   CMakeLists.txt from the board's `sdk:`) + the entry component
│                                    #   (esp_idf: app_main, platform hooks, console passthrough vfs_esp.c)
├── kernel/duneos_boot/              # SDK-neutral boot sequence duneos_boot_run(), compiled in place by
│                                    #   the entry component; reaches the SDK only through duneos/platform.h
├── kernel/
│   ├── duneos_kernel/
│   │   ├── include/duneos/          # Public headers: abi.h, init.h, klog.h, supervisor.h, task.h, vfs.h, hal_*.h
│   │   ├── Kconfig                  # CONFIG_DUNEOS_DRV_* driver selection options
│   │   └── src/
│   │       ├── init.c / klog.c / supervisor.c / task.c / vfs.c / vfs_tmp.c / vfs_dev.c / symbols.c / api.c
│   │       └── drivers/             # drv_null/uart/klog/i2c/spi/shellpipe, i2c_bus, gpio/ (drv_gpio +
│   │                                #   gpiochip sx1509/pcf8574/mcp23017), input/ (drv_input, enc_quadrature, btn_irq, input_sources,
│   │                                #   hal_encoder_fallback), display/ (drv_fb_st7789, st7789_hw, drv_fb_dsi on the ESP32-P4), backlight/ (drv_backlight → /sys/class/backlight/backlight0, backlight_level), logic/,
│   │                                #   net/ (netdev registry + netdev_ioctl, drv_wifi, wifi_netif, wifi_ap_netif, drv_eth, drv_raw80211; the radio only through hal_wifi.h), usb/ (drv_usb, drv_usb_cdc),
│   │                                #   battery/drv_battery_adc_simple, audio/ (drv_i2s → /dev/dsp,
│   │                                #   pcm_params), storage/ (drv_sdctl → /dev/sdctl),
│   │                                #   led/ (drv_ledstrip → /dev/ledstrip<N>, hal_ledstrip.h; ADR 077)
│   └── duneos_loader/
│       ├── include/duneos/loader.h  # scan/select/load/run/unload/run_captured API
│       └── src/loader.c            # Full ET_REL loader: parse, relocate, resolve, run
├── lib/elf/                         # Shared pure ELF32 reader (ADR 043): compiled into the
│                                    #   loader component AND into apps via $ROOT/ in duneos.yaml.
│                                    #   elf_parse.c + include/duneos/{elf,elf_parse,loader_limits}.h
├── lib/auth/                        # sha512crypt, /etc/shadow, the telnet line reader and the login/passwd
│                                    #   logic (TELNET-LOGIN-01): compiled into login, passwd and telnetd, host-tested
├── lib/st7789/                      # Shared ST7789 command layer (DUP-02): st7789_seq.c, compiled
│                                    #   into the kernel driver AND sdk/display/libst7789.c
├── lib/ledstrip/                    # Pure arithmetic of /dev/ledstrip<N> (LED-01): bit timing, wire order,
│                                    #   brightness and current budget; shared with sdk/led, host-tested
├── lib/fb_xform/ lib/st7701/        # Pure units of the MIPI-DSI fb0 (PORT-P4-03): the logical-to-panel
│                                    #   rotation arithmetic and the ST7701S init table, host-tested
├── arch/
│   ├── xtensa_esp32s3/
│   │   ├── hal/hal_*.c             # ESP-IDF HAL impl for uart/gpio/i2c/spi/adc/time
│   │   │                          #   hal_pwm.c and hal_gpio.c are on ledc_ll.h / gpio_ll.h through ll_idf.h (ADR 085), the others still on driver/*
│   │   └── reloc/loader_reloc_xtensa.c  # STUB — Phase 28 extraction target
│   ├── xtensa_esp32/               # plain ESP32 (kincony-A16, m5stack-core): hal_eth.c + hal_phy.c (RMII/MDIO)
│   └── riscv32/                    # arch.cmake (three-signal guard) + reloc/loader_reloc_riscv.c, the
│                                   #   host-tested relocation arithmetic. No hal/: it compiles the portable
│                                   #   files of xtensa_esp32s3/hal/ (ADR 072). Guition P4 boots headless.
├── third_party/cjson/ littlefs/    # Pure-C git submodules (no IDF dep)
│                                   #   freertos-kernel (upstream FreeRTOS-Kernel, V11.3.3): built by the host
│                                   #   conformance run only (tests/host/freertos_posix/), in no target image
├── libdune/src/                    # libdune.a: libdune_ptr/fs/mem/thread/time/sys/termios.c (public header in duneos_kernel)
├── boards/<name>/
│   ├── board.yaml                  # Source of truth — hand-edited
│   ├── board_config.h / sdkconfig.board / partitions.csv / idf_target.txt  # bspgen-generated, never hand-edit
│   └── init.yaml                   # Boot services — hand-edited
├── apps/system/                    # shell_core, usb_shell, uart_shell, telnetd, wpa_supplicant, ntpd,
│                                   #   hostapd, dnsmasq, networking (Linux-named network services, ADR 083),
│                                   #   battery_daemon, syslogd, kb_iomatrix,
│                                   #   bin/ (command-line tools, `sh` among them) — ships with DuneOS
├── apps/user/                      # launcher, g_shell, files, i2cscope, gfx_demo, waves, drview, radar,
│                                   #   snake, tetris, splash, wifi, tcp_client, uart_echo, hello_world,
│                                   #   leds (strip demo), ledbench, qemu_smoke, test_exit/crash/hardening/pthread
├── apps/user/launcher_core/        # Front-end-neutral launcher core (ADR 068): catalogue, selection,
│                                   #   verdict, launch, iconcache trigger. No duneos.yaml; the carousel
│                                   #   front (apps/user/launcher) compiles it in, like shell_core
├── profiles/                       # Image recipes — Phase 25 (Yocto-like)
├── tools/dbt.py                    # Thin wrapper → tools/dbt/cli.py
├── tools/dbt/                      # cli, builder, deploy, kernel, flashimg, bspgen, board_facts (shared bspgen/boardgen macros), release, manifest, sdtarget (SD target: directory or MTP, deploy manifest, auto-detection), mtp_libmtp (libmtp via ctypes, DEPLOY-01), tui, toolchain/
├── tools/duneos-bspgen.py          # board.yaml → board_config.h + sdkconfig.board + partitions.csv + idf_target.txt
├── .duneos_board / .duneos_port / .duneos_sd / .duneos_idf  # gitignored, per-developer
└── sdkconfig.defaults              # Common Kconfig; board-specific in boards/<board>/sdkconfig.board
```

## Architecture

```text
┌─────────────────────────────────────────────────┐
│    Applications (.dap / .elf)                    │  ET_REL ELF, stored on /sd/apps/
│    USERSPACE: device drivers as libraries        │
│      SX1509/PCF8574 (I2C expander)               │  app opens /dev/i2c-0, speaks
│      SSD1306/ST7789 (display)                    │  the chip protocol in C
│      CC1101/LoRa (radio)                         │  app opens /dev/spidev1.0
├─────────────────────────────────────────────────┤
│    Kernel ABI (function table)                   │  duneos_symbol_table_get()
│    Permissions (bitmask per symbol)              │  load time; FS + /dev bits at call time
├───────────────┬─────────────────────────────────┤
│  ELF Loader   │  VFS + POSIX layer              │  loader.c / vfs.c
│               │    /tmp, /dev/null, /dev/zero    │
│               │    /dev/uart0, /dev/kmsg         │
│               │    /dev/gpiochip0, /dev/i2c-0   │
│               │    /dev/spidev1.0, /dev/fb0      │
│               │    /dev/input/event0, /dev/dsp   │
│               │    /dev/sdctl, /dev/ledstrip0    │
│               │    /sys, /proc (ADR 084)         │
├───────────────┼─────────────────────────────────┤
│  Supervisor   │  klog ring buffer               │  supervisor.c / klog.c
├───────────────┴─────────────────────────────────┤
│     FreeRTOS (via ESP-IDF)                       │
├─────────────────────────────────────────────────┤
│     BSP — board_config.h (generated by bspgen)  │
└─────────────────────────────────────────────────┘
```

### Build system — board selection

Board selection is controlled by `.duneos_board` (gitignored, each developer sets their own).
`CMakeLists.txt` always reads this file and ignores any `-DDUNEOS_BOARD=` cmake argument.
**Do not add `-DDUNEOS_BOARD=` to `idf.cmakeAdditionalArgs` in `.vscode/settings.json`** — it is silently overridden.

`IDF_TARGET` is read from `boards/<board>/idf_target.txt` (generated by `duneos-bspgen.py`), so it does not need to be set manually. `dbt` builds each board in its own `build-<board>/` (`tools/dbt/builddir.py`), so a switch needs no clean; CMake still aborts with FATAL_ERROR when a raw `idf.py` in `build/` sees the board change without a Full Clean.

### Kernel driver selection model

`duneos-bspgen.py` generates three artefacts from a board YAML: `board_config.h` (pin assignments), `sdkconfig.board` (Kconfig fragment with `CONFIG_DUNEOS_DRV_*=y`), `idf_target.txt`, `partitions.csv`.

```text
src/drivers/
  drv_null.c                        CONFIG_DUNEOS_DRV_NULL=y      (always)
  drv_uart.c                        CONFIG_DUNEOS_DRV_UART=y      (always)
  drv_klog.c                        CONFIG_DUNEOS_DRV_KLOG=y      (always)
  gpio/drv_gpio.c                   CONFIG_DUNEOS_DRV_GPIO=y
  i2c_bus.c, drv_i2c.c             CONFIG_DUNEOS_DRV_I2C=y
  battery/drv_battery_adc_simple.c  CONFIG_DUNEOS_DRV_BATTERY_ADC_SIMPLE=y
  audio/drv_i2s.c, pcm_params.c     CONFIG_DUNEOS_DRV_I2S=y       (/dev/dsp, ADR 049; with an ES8311 behind it,
                                                  CONFIG_DUNEOS_DRV_I2S_CODEC=y: codec_es8311.c, pcm_codec.c, lib/es8311)
  storage/drv_sdctl.c               DUNEOS_HAS_SD (no Kconfig)    (/dev/sdctl, ADR 055)
  led/drv_ledstrip.c                CONFIG_DUNEOS_DRV_LEDSTRIP=y  (/dev/ledstrip<N>, ADR 077; one node per ws2812/sk6812 leds: entry)
```

`i2c_bus.c` provides a mutex-protected `i2c_bus_write_read()` used by `drv_i2c.c`. I2C/SPI fuel gauges live in userspace as `apps/system/battery_daemon` + `sdk/sensor/lib<chip>.c`.

### Adding a new kernel driver

Since Phase 24.9, drivers self-register via a GCC constructor — no edits to `vfs_dev.c` needed.

1. Create `src/drivers/<category>/drv_<name>.c` — implement `duneos_dev_driver_t` callbacks + `drv_<name>_register()`. Add `#include "duneos/driver_init.h"` and one line at file scope:
   ```c
   DUNEOS_DRIVER_REGISTER(<prio>, drv_<name>_register);
   ```
   Priority: `1` = bus controllers, `2` = native peripherals, `5` = standard, `8` = bus consumers.
2. Add `config DUNEOS_DRV_<NAME>` to `kernel/duneos_kernel/Kconfig`
3. Add conditional `list(APPEND DUNEOS_KERNEL_SRCS ...)` to `kernel/duneos_kernel/CMakeLists.txt`
4. Enable for a board: edit `boards/<board>/board.yaml`, re-run `python tools/duneos-bspgen.py boards/<board>/board.yaml`
5. Update `tools/duneos-bspgen.py` to emit `CONFIG_DUNEOS_DRV_<NAME>=y` when the YAML section is present
6. Give the node a row in `fs_perm.c` `dev_node_perm()`, in ADR 047's table and in `test_dev_nodes` (`tests/host/test_fs_perm.c`) — without one every app is refused it. `tools/dbt/tests/test_devfs_rows.py` fails until it has one.

USB MSC + USB CDC remain manually wired in `vfs_dev.c` — different init phase, intentionally do NOT use `DUNEOS_DRIVER_REGISTER`.

### Adding a battery backend (userspace, I2C/SPI fuel gauges)

1. Create `sdk/sensor/lib<chip>.c` — implement `battery_backend_ops_t` (`open`/`read`/`close`), export as `const battery_backend_ops_t duneos_battery_ops`. Read device path + address from `<duneos/board.h>`. Use `libbq27220.c` as reference.
2. Declare on a board: `board.yaml` → `battery: { type: <chip>, i2c_id: 0, gauge_addr: 0xNN }`
3. Re-run `bspgen.py`, add `battery_daemon.dap` to `boards/<board>/init.yaml` with `restart: always`.

Capability resolver pulls `lib<chip>.c` automatically. Zero kernel edits, zero daemon edits.

### Adding a new target architecture

**Zero changes to `duneos_kernel/CMakeLists.txt`.**

1. Create `arch/<new_arch>/arch.cmake` — self-selects via triple guard (see below)
2. In `arch.cmake`: append HAL sources to `DUNEOS_KERNEL_SRCS` and SDK deps to `DUNEOS_KERNEL_REQUIRES`
3. Implement `arch/<new_arch>/hal/hal_uart.c`, `hal_gpio.c`, `hal_i2c.c`, `hal_spi.c`, `hal_adc.c`, `hal_time.c`
4. Add `arch/<new_arch>/reloc/loader_reloc_<arch>.c` — RELA `apply()` function for the loader
5. Add `tools/dbt/toolchain/<sdk>.py` plugin: every member of `REQUIRED_MEMBERS` in `tools/dbt/toolchain/__init__.py` (`SDK`, `SDK_SLUG`, `ARCH`, `TOOLCHAIN_MARKER`, `version`, `find_toolchain_root`, `write_toolchain_path_marker`, `build_env`, `setup_wizard`, `setup_cmake`, `find_compiler`, `cflags`, `ldflags`, `linker_script`, `build_kernel`, `flash_kernel`, `monitor`, `run_qemu`, `flash_partition`, `read_kernel_version`, `image_kernel_version`); `dbt` names a missing one
6. A new SDK also adds `platform/<sdk>/` (`setup.cmake` + entry component implementing `duneos/platform.h`, ADR 065)

`duneos_kernel/CMakeLists.txt` discovers all `arch/*/arch.cmake` via `file(GLOB)`. Adding a new SDK = dropping one `.py` file. Toolchain root discovery: `DUNEOS_<SDK>_ROOT` env var → `.duneos_<sdk>` file at repo root → known install paths → PATH scan.

**`arch.cmake` guard pattern — always check all three:**

```cmake
if(NOT CONFIG_IDF_TARGET_ARCH_XTENSA
   AND NOT IDF_TARGET_ARCH STREQUAL "xtensa"
   AND NOT DUNEOS_ARCH STREQUAL "xtensa_esp32s3")
    return()
endif()
```

`CONFIG_IDF_TARGET_ARCH_XTENSA` comes from sdkconfig.cmake (normal build phase). `IDF_TARGET_ARCH` is the ONLY arch signal during the ESP-IDF requirements phase (`sdkconfig.cmake` is NOT loaded there — `CONFIG_*` vars are empty). `DUNEOS_ARCH` is set by non-IDF toolchain plugins. Without `IDF_TARGET_ARCH` in the guard, `DUNEOS_KERNEL_REQUIRES` is never populated during requirements resolution → arch-specific headers missing at compile time.

### Third-party library strategy

Two tiers: `third_party/` git submodules for pure-C libs (cJSON, LittleFS — no IDF headers needed); ESP-IDF managed components for ESP-specific libs (TinyUSB). Rule: if it compiles with `xtensa-esp32s3-elf-gcc` alone, put it in `third_party/`. LittleFS is the first case in the kernel: `vfs/vfs_lfs.c` compiles `third_party/littlefs` in place over `hal_flash.h` (VFS-NATIVE-01 S4, ADR 062), and no IDF managed component provides it any more.

## Implementation Status

**DONE:** Phases 1–14, 16–19, 21–23, and Phase 24's HAL scope. Phase 24 itself still carries open driver items in [`project/roadmap/delivered.md`](project/roadmap/delivered.md) (BQ27220 #1 and GPIO expanders #3 awaiting hardware, uinput #5 disputed), and 24.12 is in progress (spec: `specs/SPEC-24-12-spidev-termios.md`); `vfs.h` is `int`/-errno since N4. Phase 15 superseded by 18. Phase 24.5 (13 ADRs closed in that phase — ADR 000-012; `docs/adr/` holds **84** today, 000 to 069, 071, 072 and 074 to 085).

**PARTIAL:** Phase 20 — Memory hardening: heap caps, WDT, exception handler, pointer validation and the
**stack canary** (`sdkconfig.defaults:30` `CONFIG_FREERTOS_CHECK_STACKOVERFLOW_CANARY=y` +
`osal_freertos.c` `vApplicationStackOverflowHook` → the supervisor's handler, with `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` at
`sdkconfig.defaults:57` alongside it) are all done. The allocator is ESP-IDF's `multi_heap` in the
kernel, which is already TLSF ([ADR 008](docs/adr/008-memory-fragmentation.md) Pillar 3). TLSF-02 and TLSF-03 (a captured run, and since SHELL-SPAWN-01 a
foreground child with no `heap_size`, allocates from a fixed pool the kernel lends and resets when the run ends) passed their
board run on 2026-12-14. Left: the board runs of TLSF-01 (every task of a pooled app, pthreads
included, allocates from the app's pool).

**This table lists open items only.** A phase absent from it is not unknown — it is done. The full
phase status, the ones below plus every closed one, lives in [`ROADMAP.md`](ROADMAP.md) (the front page: now, next, later, waiting on the owner) and [`project/roadmap/`](project/roadmap/); the legacy-audit debt (LEG-01…LEG-41), with its open rows, is in
[`project/legacy-audit.md`](project/legacy-audit.md).

| Phase | Status | Notes |
| --- | --- | --- |
| Phase 24.7 — Safe boot & recovery | Code complete, hardware validation open | The recovery pin **is implemented**: `init.c:31-48` `recovery_pin_held()` (input + pull, `DUNEOS_HAVE_RECOVERY_PIN`), `init.c:181-201` loads `/init.yaml.safe` instead of the normal chain, `boards/lilygo-t-embed-cc1101/board.yaml:250` declares it, bspgen translates it (`duneos-bspgen.py:592`). SAFE-01: the shell that file starts is derived from `board.yaml` (`flashimg.py:300` `safe_init_app()` — `usb_shell` on the T-Embed since USB-04, `jtag_shell` only on a `console: usb_jtag` board), not a constant. Only the on-hardware hold-key test is missing. Don't claim DONE until hardware-tested. |
| Phase 24.14 — Input portability (intents, not key codes) | Code complete, hardware validation open | Apps dispatch on ten intents translated in `sdk/input/libinput.c` from the board's `ioctl(INPUT_GET_TOPOLOGY)` answer, whose map bspgen writes into the kernel's `board_config.h` ([ADR 042](docs/adr/042-input-intents-in-the-sdk.md)). A button declares `intent:`, **not** `code:` — both generators reject the old spelling by name. Migrated: launcher, waves, wifi, files, drview, radar, i2cscope (INPUT-03b), and snake/tetris through `sdk/game` (INPUT-03c, no keyboard marker). The remaining raw `KEY_*` readers — bin/evtest and g_shell by ruling (g_shell carries `requires: {keyboard: true}`) — are enumerated at the top of `sdk/input/include/duneos/input.h`, the single place this is documented. `counts_per_step` is in **detents**, not raw PCNT counts: the arch HAL already divides, so raising it makes navigation slower. Only the on-hardware runs are missing (criteria 18/19 of `specs/SPEC-input-portability.md`): rotary direction and one-notch-per-item on the T-Embed, and the vkbd vs line editor on each board. Don't claim DONE until hardware-tested. |
| Phase 24.8 — `<duneos/board.h>` auto-generated | **SHIPPED** | All three former blockers are closed: capability filtering (`boardgen.py:211` `CAPABILITY_TO_BLOCKS`, applied at `:243`/`:246`), `sdk/display/libst7789.c` migrated to `DUNEOS_DISPLAY_SPI_DEV`, and the rebuild trigger resolved (`_board.h` is rewritten every `dbt build`, so its mtime is always fresh). Kept in this table only until somebody deletes the row. |
| Phase 24.9 — Kernel driver self-registration | **SHIPPED** | `DUNEOS_DRIVER_REGISTER()` in `duneos/driver_init.h`, used by **20** kernel files, registry + `duneos_drivers_run_init()` in `vfs_dev.c`. Implemented with GCC constructors, **not** a custom ELF section (ESP-IDF v6's `--orphan-handling=error`). This row said "Not started" while the "Adding a new kernel driver" section of this same file documented the shipped macro. |
| Phase 24.9.5 — Captured-app exit semantics (ADR 016) | **SHIPPED** | `duneos_loader_run_captured` at `loader.c:1555` installs the setjmp; `duneos_exit` longjmps instead of `vTaskDelete(NULL)`; `api_pthread_create` returns `EPERM` when captured. Same contradiction as above — the Hard-Won Lessons entry below already described the fix as shipped. On-device regression test (`test_crash` returns to the prompt) passed on both boards, 2026-12-14. |
| Phase 24.10 — libgfx streaming mode | **SHIPPED** | `gfx_open_mode(GFX_MODE_STREAM)` in `sdk/display/gfx.c:34` (`gfx_open()` = `GFX_MODE_BUFFERED`, `:94`), stream path at `:336`; declared in `sdk/display/include/duneos/gfx.h`. |
| Phase 25 — dbt system (Image Recipes) | 25.1-25.5 **SHIPPED**, 25.6 partial | 10 profiles under `profiles/`; `cli.py:643-697` registers the whole `system` family (`list`/`use`/`check`/`build`/`flash`/`deploy`/`size`/`diff`) on top of `system.py` + `capability_map.py`. 25.6 (demo apps + launcher icons): icons delivered, the rest open — see `ROADMAP.md`. |
| Phase 26 — OSAL + scheduler portability | S1–S4 merged; core purge delivered (OSAL-02), board run 1 passed 2026-12-14 | OSAL-05A (host only) wrote the backend contract: ADR 050 clauses C1-C19, `tests/host/osal_conformance_suite.c` run by `test_osal_conformance`. OSAL-05B (host and build gates delivered, boot run open) made `duneos/osal.h` hermetic (its backend types and inlines come from `duneos/osal_backend.h`, which the ESP-IDF kernel component shadows with `include/duneos/backend/esp_idf/`; the inlines stay inline, LEG-37), split the backend into `osal_freertos.c` (standard FreeRTOS API only) and `osal_freertos_esp.c` (Espressif), and runs the suite, scheduler tests included, on `third_party/freertos-kernel`'s GCC/Posix port as `test_osal_conformance_freertos`; stages C-E (supervisor on the contract, driver purge, pthreads on the OSAL) are open ([spec](specs/SPEC-osal-05-scheduler-swap-readiness.md)). `duneos/osal.h` abstracts FreeRTOS; `osal_freertos.c` + `osal_freertos_esp.c` + `osal_pthread.c` ([ADR 050](docs/adr/050-osal-boundary.md)). S3 moved `task.h`/`supervisor.h` to `int`/-errno (ABI 4). OSAL-02 (`specs/SPEC-osal-02-core-purge.md`) moved the allocator (`osal_mem_*`, ADR 003 classes), software timers and the stack-overflow hook behind the OSAL: `supervisor.c`, `task.c`, `symbols.c`, `vfs_dev.c` no longer include `freertos/*.h`, and `heap_caps_*` is gone from `supervisor.c`, `symbols.c`, `vfs.c`, `loader.c`, `drv_fb_st7789.c`. Left: the `drv_fb_st7789` re-check on the T-Embed after PWR-01, PicoLibc (OSAL-03), and the board runs of OSAL-04 (code landed: the WiFi driver reaches the Espressif blob only through `hal_wifi.h`/`hal_lwip.h`/`osal.h`, with ESP-IDF's WiFi, NVS, event loop and lwIP start under `arch/xtensa_esp32s3/hal/`; `drv_wifi.c` has no `esp_*` include). |
| Phase 27 — VFS native + networking | In progress | N4 done (`poll()` on `/dev`, `vfs.h` is `int`/-errno, ABI 8; board run passed). Native `duneos_vfs` ([ADR 062](docs/adr/062-native-vfs.md), `specs/SPEC-vfs-native-01.md`): S0, S1, S2 (`/dev`, `/tmp`, native `select`/`poll`) and S4 (LittleFS and FatFS) merged, board runs passed on both boards. S3 (sockets are native fds, one `select()`/`poll()` over devices and sockets, lwIP's `esp_vfs` registration wrapped to nothing; host and build gates done, board run pending) is delivered with the lwIP decision of 2026-12-17 (ESP-IDF's lwIP behind a seam, vendored at the first non-ESP-IDF target; ADR 013 addendum) and its seam work P1-P5. S5 (purge: nothing registers with or includes `esp_vfs` but ESP-IDF's console devices, `CONFIG_VFS_MAX_COUNT=4`; host and build gates done, board run pending) is delivered too. N3 done (#202, board run passed on both boards). |
| Milestone — Finished Xtensa product | Open | Gates Phase 28, the first public release and launch posts (owner, 2026-12-13). Board run 2026-12-14 passed: TLSF-02/03, OSAL-02, STACK-01, SHELL-02, SUP-03. Delivered, human-only checks open: PWR-01 (screen off on idle, [ADR 051](docs/adr/051-screen-idle-policy.md)), ASSETS-01 (flash minimal, assets on SD), SD-01, RELEASE-01 (`dbt release`, one version source in `abi.h`, `CHANGELOG.md`), PORT-INV-01 (the ESP-IDF/Xtensa port inventory, [`project/port-inventory.md`](project/port-inventory.md), gated by `dbt port-inventory --check`). Still open: PWR-02, PWR-03 and wake locks (`specs/SPEC-pwr-03-sleep-and-wake-locks.md`, proposed), SETTINGS-03..08, 24.12, and the first tag and web flasher (RELEASE-02). **Owner decision 2026-12-17: before any new architecture the milestone also holds the POSIX section (POSIX-02..07; POSIX-02 delivered, its board run pending), the end of Phase 26 (OSAL-03 PicoLibc, OSAL-04 WiFi blob, code landed), Phase 27 completely (the native `duneos_vfs` stages S3 and S5, the lwIP seam work) and Phase 28.5** — a port is only worth doing on finished abstractions, otherwise every remaining decoupling is done twice. Every pending hardware run is one table in [`project/roadmap/board-runs-pending.md`](project/roadmap/board-runs-pending.md) ("Pending board runs"), summarised on the front page of `ROADMAP.md`. |
| Phase 28.5 — ESP-IDF de-coupling | Code complete, board run open | `kernel/duneos_boot` (SDK-neutral `duneos_boot_run`), `platform/esp_idf/` (entry component, `setup.cmake`, console passthrough), root CMake dispatch on `sdk:`, enforced dbt plugin contract ([ADR 065](docs/adr/065-sdk-boundary.md)). `main/` is gone. Part of the Finished Xtensa product milestone: it fixes the core/SDK boundary a port must respect. Open: the board run (3 cold boots per board, boot-stack margin ≥ 844 B), LEG-37. Don't claim DONE until board-tested. |

**Boot order:** flash LittleFS (fatal if absent) → SD (optional). The flash filesystem mounts at the **root**, not at `/flash` (`vfs.c`: `FLASH_MOUNT_POINT ""`), so its paths carry no prefix. Init: `/init.yaml` then `/sd/init.yaml` (`init.h:33-35`). App scan: `/bin` → `/sd/bin` → `/sd/apps` (`loader.c`, `s_scan_dirs`). Error convention (ADR 001): `int`, return 0 on success, -errno on failure.

## Key Technical Decisions

- **Userland follows Linux** ([ADR 083](docs/adr/083-linux-userland-names-and-formats.md)): a new command, daemon or configuration file takes the Linux/BusyBox name, flags and file format (`hostapd` + `/etc/hostapd/hostapd.conf`, `dnsmasq`, `syslogd` + `/etc/syslog.conf`, `ntpd` + `/etc/ntp.conf`, `telnetd`, `wpa_supplicant` + `wpa_supplicant.conf`, `wget`, ...), is configurable on the device itself, and anything with no Linux counterpart carries a written reason in its spec. Never invent a name or a YAML format where Linux has one. A daemon with a Linux counterpart reads that path with a `/data/<daemon>/` override (`duneos_conf_find()`); `/etc/<app>/config.yaml` is only for DuneOS-own apps (`kb_iomatrix`). The old names `wifi_daemon`, `logd` and `telnet_shell` have no alias: an `init.yaml` that names one fails like any unknown app.
- **Runtime state is in `/run`, logs are on the SD card or nowhere**: ambient and service state files live in `/run/*` (`/run/wifi`, `/run/kbd`, `/run/net_status`, `/run/hostapd`, `/run/wpa_req`/`wpa_reply`, ...), a second mount of the `/tmp` store with no extra RAM; the paths are `ambient.h`'s macros, never `/tmp/state`. No log is ever written to the flash filesystem (a line costs an erase): a screen app's `dlog` and `syslogd` write `/sd/var/log` in the syslog line format with a card, and without one warnings and errors go to the kernel ring (`klog`) and info lines are dropped. A resident daemon (`wpa_supplicant`, `ntpd`, `kb_iomatrix`, `iconcache`) links `dlog_ring.c`, not `dlog.c`: warnings and errors to `/dev/kmsg` under its name and nothing else, `syslogd` alone writes the card.
- **ABI = function pointer table**, not CPU syscalls (no MMU). Defined in `abi.h`.
- **ELF format = ET_REL** (relocatable object), not ET_DYN. Same as Flipper Zero FAP.
- **No manifest.json on SD** — manifest is a JSON string embedded in `.duneos_manifest` ELF section.
- **`.dap` binaries are ISA-specific** — loader rejects incompatible arch at load time (manifest `arch` field).
- **Flash-first VFS**: the LittleFS `sysbin` partition is always mounted first and fatal if absent; it mounts **at the root** (`vfs.c:42` `FLASH_MOUNT_POINT ""`), so its paths are `/bin`, `/init.yaml`, `/board.info`, `/share/icons` — there is no `/flash` prefix. SD is optional. Flash is minimal (ASSETS-01): `/share/icons` holds only `dune/<size>/application.dr` (the generic icon at each size the board displays; ICONS-02); every other icon is an SVG rendered once per theme and size into the SD cache `/sd/share/icons/<theme>/<size>/<name>.dr` (by `dbt system deploy`/`dbt release` on the PC, by the `iconcache` bin on the device for what is missing), as is the splash logo (`/sd/etc/splash/logo.dr`); the carousel blits those files 1:1, SD first, then the generic icon. An app's own data is `share/<app>/` (APP-DATA-01, [ADR 080](docs/adr/080-per-app-data-directories.md)): `data:` in `duneos.yaml` installs it as `/share/<app>/` in the sysbin (`apps_flash`) or `/sd/share/<app>/` on the SD (`apps_sd`, or `data_on_sd`), and `duneos_share_path()` finds a file SD first, then flash; `icons`, `wallpapers` and `themes.bin` are reserved names under `share/`.
- **Flash boot services**: `boards/<board>/init.yaml` controls auto-start services. Deduplication in `init.c` is name-based (basename without `.dap`) — flash entry wins over SD.
- **Board config** selected at build time via `.duneos_board` → `boards/<board>/`. `bspgen.py` generates all derived files.
- **PSRAM auto-detection**: `#ifdef CONFIG_SPIRAM` in loader.c — PSRAM boards allocate in SPIRAM, others in DRAM.
- **Xtensa relocations**: ET_REL uses RELA. Implemented: R_XTENSA_32, R_XTENSA_SLOT0_OP (L32R), R_XTENSA_DIFF32; R_XTENSA_NONE and R_XTENSA_ASM_EXPAND are ignored. Any other type is refused with `-ENOTSUP` and one error log (LOADER-02, the relocation twin of LOADER-01), and `dbt build` refuses the same image (`relocprune.unsupported_relocs`). `dbt build` drops from an Xtensa image the `SLOT0_OP` entries whose target is in the section they patch and whose bytes the loader's own `reloc_slot0.c` arithmetic would write back unchanged (`relocprune.prune_noop_relocs`, proved per entry at two load addresses, FIT-01); the loader is untouched and an older `.dap` still loads.
- **Multi-app**: the supervisor keeps a grow-only list of `app_slot_t` (no fixed count; `DUNEOS_MAX_RUNNING_APPS` is a sizing hint, `sizeof(app_slot_t)` 608 B on both the xtensa-esp32 and the ESP32-S3 builds, measured by compiling `supervisor.c` with each target's flags; it was 560 B when ADR 059 was written); each running app has its own FreeRTOS task + mailbox queue. Every shell command is a foreground child in such a slot (SHELL-SPAWN-01, [ADR 059](docs/adr/059-shell-spawn-and-wait.md)); the captured-run API stays exported for the QEMU payload only. There is no `run` command (SHELL-RUN-01): a shell finds a command word in `$PATH` (default `/bin:/sd/bin:/sd/apps`, one order for commands, scripts, Tab completion and `posix_spawnp`), and `cmd &` is a job of the shell that read it (`[1] PID`, `$!`, `jobs`, `wait`, at most three, ended with the shell); `start-stop-daemon -S -b -x PATH` is the detached launch for a program that must outlive the shell.
- **IPC**: `duneos_send`/`duneos_recv` route through destination slot's mailbox queue. No shared memory.
- **Permissions**: `duneos_symbol_t.required_perm` bitmask checked against `manifest.permissions` at symbol resolution — and FS_WRITE, FS_READ and the device bits **also at call time**, because libdune defines `open`/`stat`/`opendir`/`unlink`/`rename`/`mkdir`/`rmdir` inside the app, so the load-time check never sees them (ADR 046). The kernel wrappers (`api.c`, `duneos_open` in `symbols.c`) refuse a write-mode open (any of `O_WRONLY|O_RDWR|O_CREAT|O_TRUNC|O_APPEND`; a `/dev/*` open is decided by its node's bit instead) or a mutation with `-1`/`EACCES` plus one `klog_w`. A captured app is judged by its **own** manifest, never the shell's; a thread made through the API table inherits its creator's; an unattributed task holds no permission. FS_READ and the device-node bits are call-time too (ADR 047): a reading `open`, `stat` and `opendir` need FS_READ (`O_RDWR` needs both FS bits), and `open` of a `/dev` node needs only the bit its name maps to (`gpiochip*` GPIO, `spi-*` SPI, `fb*` FB, `input/*` INPUT, `power` POWER (ADR 067), …; `null`/`zero`/`kmsg`/`shellpipe`/`logic0` exempt; the ESP-IDF console paths `console`, `uart/…`, `secondary`, `cdcacm` need UART; any other name is refused to every app, fail-closed, PERM-03). A display app therefore declares GPIO|SPI|FB, and a bin that reads `/tmp/.exec_args` declares FS_READ. Launching lends no authority: each callee runs under its own manifest, and the caller is not checked.
- **`dup`/`dup2`**: cannot safely take their address in the kernel libc (PicoLibc) — wrapped as `duneos_dup`/`duneos_dup2`.
- **Circular dependency (duneos_kernel ↔ duneos_loader)**: broken via registered function pointers. The kernel never includes `duneos/loader.h`.
- **HAL files move from `driver/*` to ESP-IDF's `hal/<x>_ll.h`, through one thin layer** ([ADR 085](docs/adr/085-hardware-layer-on-ll-headers.md)): `arch/xtensa_esp32s3/hal/ll_idf.h` refuses any ESP-IDF version but 6.1.1 and is the only file that takes the clock-gate lock (`PERIPH_RCC_ATOMIC`), the clock tree and the pad reservation; a HAL file calls `<x>_ll_*` directly, never the lock, `esp_intr_alloc` or `gdma_*` (`test_hal_ll_confinement.py`). The LL functions in use are the tracked list `project/hal-ll-surface.yaml` (`test_hal_ll_surface.py`), the headers are not a stable interface. Converted so far: `hal_pwm.c` and `hal_i2c.c` (the I2C engine is `ll_i2c_xfer.h`, host-tested against a register fake; the previous I2C backend is `hal_i2c_idf.c`, built only with `DUNEOS_HAL_I2C_BACKEND=idf`, never shipped; the PWM one is gone). A stage that costs RAM is not merged; the costs and the order of the stages are in `project/hal-ll-ledger.md`.
- **FreeRTOS stays until Phase 26** (OSAL). Phase 24 (DHI) only removes hardware-peripheral IDF includes from drivers.
- **Kernel error convention**: `int`, return 0 on success, -errno on failure. No `duneos_status_t` enum (ADR 001).

## Hard-Won Lessons (do not repeat these mistakes)

- **A foreground child or captured run gets one fixed shared pool, not a per-app heap** — (since SHELL-SPAWN-01 the in-tree shells start every command as a spawned child that borrows this pool for its `heap_size == 0` case; a second concurrent child, as in a streaming pipeline, uses the kernel heap) — `manifest.heap_size` is consumed by `supervisor_launch` (spawned mode), not by `loader_run_captured`. TLSF-02: `captured_pool_init()` (`supervisor.c`) carves `CONFIG_DUNEOS_CAPTURED_POOL_KB` once at boot — 8 KiB from the app arena on the CardPuter, 32 KiB from PSRAM (`OSAL_MEM_EXTERNAL`, not DMA-capable) on PSRAM boards (TLSF-03, `duneos_cappool_source()`; a pool block of the kernel heap with no arena, so `duneos_app_heap_classify_cap` makes a kept pointer ORPHAN there too); `duneos_supervisor_captured_enter` lends it to the shell slot (swapping the slot's `heap_handle`/`heap_pool_*`, `captured_pool.c`), so `malloc` takes TLSF-01's pool path, and `captured_leave` — reached by return and by the `duneos_exit` longjmp alike — takes it back and resets it (`multi_heap_register` again, never freed). A leak is reclaimed, an over-pool request returns NULL/ENOMEM, a captured pointer kept past the run classifies ORPHAN and is ignored by `free`. Where no pool was carved (no-PSRAM arena shrunk below 4x the pool, or the PSRAM carve failed — one `klog_w`) the run still uses the kernel heap. **Workaround for needing more**: `heap_size > 0` in the manifest makes the shell spawn instead of capturing. `slot_heap_free` returns the pool first, so a host killed mid-run never frees the shared block.
- **`while (running_count > N) usleep(...)` busy-polls and may hang** — replaced with `duneos_supervisor_wait_for_completion(target_count)` which blocks on a counting semaphore. Apply this pattern any time a task waits for app completion.
- **`duneos_exit()` from a captured app used to kill the caller's task** (the in-tree shells no longer capture; this still holds for `qemu_captured`) — `vTaskDelete(NULL)` in a captured context = "kill the current task" = "kill the shell that launched me". Fixed by Phase 24.9.5 (ADR 016), made per task by EXIT-01 (ADR 016 addendum): the loader installs a `setjmp` checkpoint before `app_main()` and registers it in the kernel's captured-run record (`captured_state.c`, `s_cap` in `supervisor.c`); `duneos_exit()` longjmps only when `duneos_captured_exit()` says the **calling** task is the captured one — any other task exits normally. Captured-mode invariant: the app body runs in the **shell's task**, with three contracts spelled out in `<duneos/libdune.h>` ("Captured app contract" block): (1) no `pthread_create` — the kernel enforces this; `api_pthread_create` returns `EPERM` when captured. (2) malloc is bounded by the fixed captured pool and reclaimed when the run ends (TLSF-02; keep no pointer past the run). (3) close what you open (fds an app leaves open are closed when the run ends, SHELL-02, and so are `opendir` handles, DIR-LEAK-01: the VFS directory table carries the owning slot and `dirs_reap` in `supervisor.c` closes them). Apps that need any of those should declare `heap_size: <bytes>` in their manifest — the shell auto-dispatches them to spawned mode (their own task) where all three contracts are lifted.
- **A change that alters what a physical board links, or how deep it recurses, must be run on that board before it reaches `main`** — LEG-37. An ELF-parser extraction whose commit message said "extraction at constant behaviour" added one struct local and one call frame on a path reaching `lfs_bd_crc`; the 3584 B ESP-IDF default `main_task` stack had nothing left to absorb it and it overflowed into the adjacent heap. Symptom: TLSF free-list corruption and a watchdog reboot loop, surfacing thousands of instructions later at a different place on each boot — never a stack-overflow report. Neither gate could have caught it and neither was at fault: the QEMU bench is bounded to "the loader, the VFS and the boot sequence, not the CardPuter" (ADR 039), and the host corpus runs the parser with a host-sized stack. **The missing thing was a rule, not a tool.** `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` (`sdkconfig.defaults:57`) is now armed project-wide so the next one names itself in a single run.
- **App build directories are shared by every board: an `app.elf` is not tied to a board unless `build/app.board` says so** — `dbt system deploy --profile X` once put on X's card an app built for another board. `build_single` now records the board bound to the ELF's digest (`board_record.py`), and `system deploy`, `deploy` and the sysbin staging refuse an ELF recorded for another board or not recorded at all. A test fixture that fakes an `app.elf` for those paths writes the record too (`board_record.write`).
- **A test must construct what it asserts against, and must never read a gitignored artefact** — LEG-38, four recorded instances, every one of them green. `tools/dbt/tests/test_bspgen_uart.py` (PR #5) and `test_sdkconfig_check.py` (PR #7) asserted against `boards/*/sdkconfig.board`, gitignored at `.gitignore:49`, and passed only where bspgen had run; a collection-time `ImportError` (`dbt.tui` → `textual`) left 202 tests unrun while the job read green; a submodule-less checkout killed `make` before the pytest step could start (`6395ac4`); and three assertions behind `if not generated.exists(): continue` had never once executed. The last form is the worst — nothing anywhere goes red. **It is now enforced rather than reviewed**: the root `conftest.py` fails any test that opens a path git ignores, on every machine, present or not. Regenerate what you assert against into `tmp_path` (the `regenerated_root` fixture), and let CI's count floor and self-proof step keep the job honest.
- **A test must not invoke the project's own CLI** — `tools/dbt.py` bootstraps `tools/.dbt-venv` and `pip install`s seven packages from PyPI whenever the interpreter is not already inside that venv, which is exactly CI's case. Three unit tests that shelled out to it therefore depended on the network and wrote a venv into the working tree; a PyPI hiccup would have reddened them for a reason unrelated to what they test. Enter through `dbt.cli.main()` with `PYTHONPATH=tools` instead. Measured: the suite went from 17.5 s to 3.8 s for the same 490 tests — the bootstrap was running on every CI run. Sibling of the lesson above: that one reads a build artefact, this one *creates* one.
- **Commit before you measure** — the tests that read tracked content read the git **index**, not the working tree (`git ls-files -s` + `cat-file blob`), which is the whole point: a gate must not depend on the state of one machine. The consequence is that running the suite before `git commit` measures the *previous* tree. A LEG-10 agent reported `pytest -q` green on a change that was red the moment it landed, and the measurement was honest — of the wrong tree. Sequence is `git add` (or commit), then run the gates, then read the result. Third of this family: the one above reads a build artefact, the one before it creates one, this one reads the right file at the wrong time.
- **No IRAM ISR may call the heap: heap code is in flash (RAM-02)** — `CONFIG_HEAP_PLACE_FUNCTION_INTO_FLASH=y` (`sdkconfig.defaults`, every board) puts TLSF, `multi_heap_*` and `heap_caps_*` in flash, which bought the CardPuter +28236 B of heap (`_heap_start` 29056 B lower, with `launch_autoboot()`'s app list moved off `.bss`) so WiFi starts without shrinking the 64 KiB arena. It is safe only while no interrupt is registered with `ESP_INTR_FLAG_IRAM` and no `IRAM_ATTR` function allocates or frees: `tools/dbt/tests/test_ram02_static_ram.py` enforces it, ADR 008's RAM-02 addendum has the audit. With WiFi up `/tmp` is below its chunk threshold, so a published state file keeps its first chunk across `O_TRUNC` (ADR 034 addendum) — write it once at start.
- **Free-then-realloc of a big aligned block next to other allocations falls back silently** — SUP-03: a restarted service freed its 20 KiB stack and asked for it again after the new image loaded; board run 4 saw ~22 KB of internal RAM vanish. Cause reasoned from the code, pending the board run: tlsf's aligned alloc needs size + align + header, so an exactly-stack-sized freed block cannot serve the request and `duneos_supervisor_arena_aligned_alloc()` degrades to the kernel heap. Keep the block across the relaunch (`stack_stash.c`, passed explicitly on the restart path only) instead of freeing and re-asking; every arena fallback of 4 KiB or more logs a `klog_w`, and each launch allocation logs its size and arena/heap placement at debug level.
- **A task deleted inside `select()` leaks its devfs registration, and a failed select returns at once** — TWDT-01: killing an app deleted it wherever it was, almost always in `select()`; `devfs_end_select` never ran, each kill leaked one of the 4 registrations, and with the table full `esp_vfs_select` returns -1 (`EINTR`) without waiting, so launcher/settings/wifi/wifiscan (`select() <= 0` read as a timeout, then `continue`) spun at priority 2 on core 0, starved IDLE0 and reset the board on the task watchdog. Since VFS-NATIVE-01 S2 a `/dev` or `/tmp` wait is a waiter of the native table in `vfs/vfs_wait.c`, owned by task, allocating nothing and reaped after every `osal_task_delete` (`duneos_vfs_task_reap`); a socket wait is native too (S3), so no `esp_vfs_select` leak remains; a stop is a request completed at the `select`/sleep/`duneos_recv` wrappers and forced after `DUNEOS_STOP_GRACE_MS` ([ADR 060](docs/adr/060-stop-is-a-request.md)); an app loop on a select timeout uses `duneos_input_select`, never a raw `select(...) <= 0`. A task-WDT reset leaves a record the next boot prints (`previous reset: task watchdog — starved: ...`).
- **A guard behind a `#if CONFIG_*` can compile to nothing on every board** — the captured-run stack guard (`CAPTURED_MIN_STACK`, loader.c) read the stack base through `vTaskGetInfo()` under `#if configUSE_TRACE_FACILITY`, which no board enables, and its `#else` returned `SIZE_MAX`: it never refused, while ADR 016, ADR 037 and the shells' manifests cited it as protection. Fixed by SUP-02 (`xTaskGetStackStart()`, unconditional). When a safety check has a config fallback, `objdump` the shipped build and confirm the check is there.
- **The loader used to fail open on an unresolved symbol** — LOADER-01: `symbol_address()` logged `unresolved symbol: 'strpbrk'` and still relocated the call to address 0, so `wifi_daemon` (now `wpa_supplicant`) loaded and crashed the first time `known_yaml_serialize` ran. `duneos_load_check_imports()` (`kernel/duneos_loader/src/load_imports.c`) now refuses the image with `-ENOENT` (or `-EACCES` when only a permission bit is missing for a `SYM_P` export, which `resolve_symbol` also turned into address 0) and logs every offending name, and `dbt build` runs the same check (`tools/dbt/symcheck.py`, names and permission tokens parsed from the `SYM(...)`/`SYM_P(...)` rows of `symbols.c`, bits compared with the manifest `permissions`). A new libc call in an app needs an export, or a rewrite with what is exported.
- **A watchdog that only logs is not a recovery path, and a TinyUSB board has no hardware one** — BRICK-01: a T-Embed in USB OTG mode froze in a bulk MSC write on a battery with its reset button under the battery, and only disassembly recovered it. `CONFIG_ESP_TASK_WDT_PANIC` was unset so the timeout was a log line, the task watchdog watches only the idle tasks (a task **blocked** forever is invisible to it — kernel paths that wait on hardware now run one elementary operation at a time inside `liveness_guard` sections — one SD command, one CDC flush, each with its own named budget — that reboot the board when they make no progress; never wrap a whole action), and `reboot download` was unreachable because no profile started `usb_shell`. `sdkconfig.defaults` now makes both watchdogs and print-and-reboot explicit, bspgen refuses a raw `kconfig:` override, and `system.recovery_path_error()` makes `dbt system check/build/flash` refuse a TinyUSB profile without `usb_shell` (`restart: always`) in `init_flash` and `reboot` in `apps_flash`. An app that spins past 5 s with no `wdt_timeout_ms` now reboots the board; `wdt_timeout_ms` must stay under the task-watchdog timeout.
- **USB MSC sectors do not go through esp_tinyusb's callbacks** — USB-04: `tud_msc_read10_cb`/`write10_cb` are linked over with `--wrap` (`drv_usb_msc_io.c`), because esp_tinyusb waits on its storage mutex with `portMAX_DELAY` and defers every write so a failure never reaches the host. A sector transfer takes the SD command-stream lock (`duneos_vfs_sd_bus_lock`, 1 s, `DUNEOS_MSC_BUS_WAIT_MS`) and answers a timeout or SD error with a CHECK CONDITION; ESP-IDF's own `spi_device_acquire_bus` cannot take a finite wait (`spi_master.c:1317`), which is why the bound sits one level up. From the host's first sector transfer until the bus is unconfigured, an eject is not seen (`msc_guard.c` ownership state machine), device-side SD commands fail with `EIO` (`duneos_vfs_sd_set_host_probe`; the `-EBUSY` for apps is an open item). `host.command_timeout_ms` is `DUNEOS_SD_CMD_TIMEOUT_MS` (2 s) because sdspi's busy poll spins without yielding and the 5 s write default would trip the task watchdog. Never switch the MSC storage to `MOUNT_APP`: it would register a second FAT mount on `/sd`. Read `docs/dev/usb-msc-shared-spi.md` before touching it. The T-Embed runs this OTG config by default (no JTAG auto-reset: `reboot download` or the knob at reset); its board run is pending. SD-BUSY-01 ([ADR 052](docs/adr/052-usb-file-transfer-is-mtp-not-msc.md)) made MTP (`usb.mtp`, `mtp.c` + `drv_usb_mtp.c`) the default file transfer on both boards so the board keeps `/sd` while a PC is plugged in; everything above about the host owning the medium applies only to the explicit, exclusive `usb.msc` option. The MTP transport has not run on a target yet: read `docs/dev/usb-mtp.md` "Limits and untested areas" before touching it.
- **A pure libc function is linked into the app, not exported; a name that touches kernel state is exported** — POSIX-02, extended by OSAL-03 ([ADR 063](docs/adr/063-app-libc-vendored-picolibc.md)): `dbt build` relinks the app with the members of the **app libc** and `libgcc.a` it imports and `symbols.c` does not export (`tools/dbt/purelibc.py`, names allowed by `tools/dbt/libc_pure.yaml`). The app libc is the pinned, unpatched `third_party/picolibc` (1.8.10, a submodule: clone with `--recursive`) built by `tools/dbt/applibc.py` without TLS and with `errno` through `__errno()`, cached under `build/applibc/<key>/`; the kernel keeps ESP-IDF's PicoLibc, and `dbt libc-layout` / `test_libc_layout.py` keep the types and flag values that cross `duneos_api_t` equal between the two header sets. The app headers are the vendored tree with the toolchain's Espressif POSIX layer (pthread types, `<dirent.h>`, `htonl`) laid over it. `dbt build` refuses an app that carries TLS (`tlsgate.py`). Only members free of TLS, heap and stdio qualify: the policy gained `strtod`, `strtof`, `atof`, `strtoimax`, `strtoumax`, `strerror_r`; libdune still defines `strtoll`, `rand`, `strtok`... A name already in the export table is never linked in, so existing apps keep their bytes: the `cardputer-release` sysbin is close to its block margin, and de-exporting the small string functions would cost about 7 blocks. A new libc name needs a row in the policy, never a new `SYM(...)` row, unless it reads kernel state.
- **A load buffer that scales with the code, behind a silent ENOMEM, is a boot failure waiting for a refactor** — MEM-01: ICONS-02 added 4 KiB of launcher code, `.rela.text` went from 29592 B to 38988 B, and the loader's one `malloc(rsh->sh_size)` stopped fitting the CardPuter's 31744 B largest free block; the launcher was refused with `ENOMEM` and not one log line, while every flash gate stayed green. Relocations are now read in a fixed 1020 B chunk, every launch allocation logs `alloc failed` with the source's largest free block (`tools/dbt/tests/test_enomem_logged.py`), and `dbt system size` checks the boot set against `boards/<board>/ram_budget.yaml`. A loader allocation sized from file content needs a bound or a log line, and a heap-pool failure refuses the launch (`duneos_launch_heap_check`) rather than running an app that gets `EFAULT` on every read.
- **On the plain ESP32 the exec pool is IRAM-only memory, written with aligned 32-bit stores, and no DRAM buffer scales with an app's code** — NET-RAM-04: the pool used to be 65536 B of 8-bit DRAM through the D/IRAM alias (`CONFIG_DUNEOS_EXEC_POOL_KB`), with a code-sized DRAM staging buffer at load, so `bala` could not load beside the WiFi station while 68 KB of IRAM-only memory (caps 0x803, no 8BIT) sat idle. The HAL reserves the range [`_iram_end`, D/IRAM alias) from the heap (`hal_exec_ram.c`, `SOC_RESERVE_MEMORY_REGION`; carving it through `heap_caps` lost about 3 KB to TLSF's control block and bucket rounding), and `duneos_loader_init()` sizes the pool at boot to it minus a 512 B guard (the kconfig is only a cap, 128 KB on `IDF_TARGET_ESP32`; 74320 B on the M5 Core), logs `exec pool: iram-only <n> B, dram 0 B`, and takes at most 12288 B in all from the 8-bit heap, one range per app that cannot sit in the IRAM-only part, sized to it (`klog_w` names the app, each range released with its last block); `CONFIG_DUNEOS_EXEC_KEEP_BYTES` (`exec_keep_bytes`, 48080 on the M5 Core) keeps one whole IRAM-only extent for `bala`, so an app of 4096 B or more that would break it goes to the overflow instead of fragmenting it (on the M5 only `wpa_supplicant` does: the idle heap holds no code, and `uart_shell` + `battery_daemon` + `bala` = 72696 B fit in the pool) — and `dbt system size` places the boot set the same way. That memory takes 32-bit access only: every write goes through `exec_write.c`, and a byte-patching relocation is an aligned word read-modify-write; one byte store raises LoadStoreError. ESP32-S3/P4 keep their pool in D/IRAM.
- **`ld -r` does gc-sections once it has a root** — ADR 022 and `constants.py` claimed it did not, for six months, and apps carried every unused libdune/SDK function in the exec pool. RAM-GC-01: Xtensa apps compile with `-ffunction-sections -fdata-sections` and link with `--gc-sections --require-defined=app_main` plus `tools/dbt/toolchain/app_gc_xtensa.ld` (every section at VMA 0, `KEEP` of the manifest and of `__duneos_api_ptr`; never `-u`, it makes the pointer an import in an app without libdune). Boot set -14.8%. A libdune archive built without sections is not reused (build dir keyed on the flags). RISC-V keeps the plain link.
- **Correct a wrong claim everywhere it appears, in the same edit** — this file said the flash filesystem mounts at `/flash` in the Key Technical Decisions list while the Boot order paragraph, eleven lines earlier, already carried the correction that it mounts at the **root**. One occurrence was fixed and the other survived, in the same file, for weeks — and every agent that read the wrong one wrote `/flash/bin` paths from it. When you fix a factual claim, `grep` the tree for it and fix every hit; a half-corrected file is worse than an uncorrected one, because it now looks authoritative.
- **ESP-IDF's pthread calls assume the calling task is a pthread** — an app's main task is a supervisor slot task, so a raw `pthread_exit()` or `pthread_self()` on it hits an `assert` in `pthread.c` and reboots the board. The API table and the export table point `pthread_join/exit/self/detach` at the kernel's wrappers (`supervisor.c`), and `pthread_cond_*` hands out its own handle that carries the clock (`symbols.c`), because ESP-IDF measures every cond timeout against `gettimeofday` whatever the attribute says. A new thread or time call is a wrapper, not a raw `SYM`, unless it is pure bookkeeping (then libdune, ADR 060 addendum for the safe points).
- **On a plain ESP32 the SPI host is chosen by the pins, and a failed device add leaks a chip-select slot** — M5CORE-01: GPIO18/19/23 are VSPI's IOMUX pins, so a bus on them declared as `spi id: 2` goes through the GPIO matrix, which refuses 40 MHz with MISO; the first `spi_bus_add_device` returned `ESP_ERR_NOT_SUPPORTED`, and since ESP-IDF's `spi_master.c` returns from that path without `spi_bus_lock_unregister_dev`, each failure costs one of the host's three CS slots: after three, every add returned `ESP_ERR_NO_MEM`, whatever the heap. The same bus on `id: 3` ran at 40 MHz. Put the bus on the host whose IOMUX pins it uses (`docs/dev/adding-a-board.md`). A pin held low by `hold_low_pins` (the Core's speaker amplifier, GPIO25) is released by `gpioget -c gpiochip0 <pin>`, which first makes the pin an input: never run it on that pin, the amplifier beeps again.
- **`xtensa-esp-elf-gcc` defaults to big-endian Xtensa** — always use `xtensa-esp32s3-elf-gcc` for app builds.
- **`idf.cmakeAdditionalArgs: ["-DDUNEOS_BOARD=..."]` in VS Code silently overrides `.duneos_board`** — keep `idf.cmakeAdditionalArgs` as `[]`.
- **`sdkconfig` caches board-specific settings, so each board has its own** — `dbt` builds in `build-<board>/` with `-D SDKCONFIG=build-<board>/sdkconfig` and never reads or writes the root `sdkconfig` or `build/`; only a raw `idf.py` in `build/` (or the VS Code extension) still needs a Full Clean when switching boards. A changed **Kconfig default** needs no clean or deletion: `dbt` (CLI and TUI) sets `KCONFIG_DEFAULTS_POLICY=kconfig` on every ESP-IDF call (`setup.build_idf_env`, ADR 040 addendum), so a cached `# default:` entry follows the source; menuconfig-set values are kept. Only a raw `idf.py` bypasses it.
- **M5Stack CardPuter = ESP32-S3FN8 = no PSRAM** — bspgen emits `CONFIG_SPIRAM=n` from `board.yaml` (no `psram:` section).
- **FAT SD card returns 8.3 uppercase filenames** — use `strcasecmp` for `.elf` extension filtering.
- **`printf` must NOT be in the export table** — exporting the kernel's `printf` would bypass the VFS. Apps cannot call `printf`/`fprintf`/`puts` today: they are neither exported nor linked in (the POSIX conformance page lists them `absent`). Apps write through `write()` or libdune's `dprintf` (`vsnprintf` + `write()`) and format with the exported `snprintf` family.
- **`vTaskDelay` must NOT be exported** — apps use `nanosleep()`/`usleep()`. FreeRTOS is an implementation detail.
- **`nanosleep` is not in the ESP-IDF libc (PicoLibc)** — implemented as `duneos_nanosleep()` via `usleep()`.
- **Inline comments in `partitions.csv` are parsed as flags by ESP-IDF** — remove all inline comments.
- **`CMAKE_SOURCE_DIR` is unreliable during ESP-IDF requirements phase** — use `CMAKE_CURRENT_LIST_DIR` instead.
- **`CONFIG_ESP_CONSOLE_USB_CDC=y` conflicts with TinyUSB** — device won't enumerate. Use `console: none` in `board.yaml`; bspgen emits `CONFIG_ESP_CONSOLE_NONE=y`. DuneOS redirects logs to CDC at runtime via `esp_log_set_vprintf`.
- **Never hand-edit bspgen-generated files** — `sdkconfig.board`, `board_config.h`, `partitions.csv`, `idf_target.txt`. Fix the YAML or bspgen, then re-run.
- **Concurrent `tinyusb_cdcacm_write_flush` calls cause "Flush failed"** — all CDC TX must flow through a single mutex with `timeout_ticks=0`. TinyUSB's `cdcd_xfer_cb` auto-flushes remaining FIFO data.
- **UART0 (GPIO43/44) on the CardPuter has no physical header** — inaccessible. Never route klog or console to UART0. Since AUDIO-01 the board declares no UART0 at all (no `/dev/uart0`): GPIO43 is the speaker's I2S word select.
- **`dprintf` through a `va_list`-accepting function pointer is UB in C** — libdune's `dprintf` uses `vsnprintf` + `write()` instead.
- **`__duneos_api_ptr` must be in `.data`, not `.bss`** — `libdune_ptr.c` initialises it to `(const duneos_api_t *)0` explicitly. A BSS symbol has `SHN_COMMON` and the loader's DEFINED-symbol scan skips it.
- **cJSON is the `third_party/cjson` submodule, compiled in place by the loader** (`duneos_loader/CMakeLists.txt:10`) — ESP-IDF v6.1.1 no longer ships `json` as a built-in component. Never put `json` or `espressif__cjson` back into the loader's REQUIRES. It is not vendored under `duneos_loader/src/`, which holds only `loader.c` and `manifest_depth.c` since DUP-01 moved the ELF reader to the shared `lib/elf/` (ADR 043, compiled in place the same way); a clone without `--recursive` has no cJSON at all.
- **`duneos_slot_info_t` in libdune.h must stay in sync with supervisor.h** — both hardcode `64` instead of `DUNEOS_APP_NAME_MAX`. If the kernel struct changes, both must be updated + `DUNEOS_ABI_VERSION` bumped.
- **Xtensa stack alignment for `xTaskCreateStaticPinnedToCore`** — stack buffer must be 16-byte aligned: `heap_caps_aligned_alloc(16, size, MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)`. `StaticTask_t` TCB must outlive the task.
- **`RINGBUF_TYPE_BYTEBUF` + counting semaphore is wrong for CDC RX** — `vRingbufferReturnItem` advances by the contiguous block size, not `maxSize`. Bytes after the first in a multi-byte USB packet are silently dropped. Use `xStreamBufferCreate(size, 1)` instead.
- **`static char buf[]` in a captured app breaks `api_read` pointer validation** — static BSS lives in the app's data pool, outside the slot of the task that runs it; `check_app_writable_ptr` returns EFAULT. A spawned app (every shell command since SHELL-SPAWN-01, and the shells) has its own slot, whose data pool is inside the bounds, so a static buffer works there; a `malloc` that fell on the kernel heap does not (that is why `source` reads into a static buffer).
- **A bin app that reads its arguments via `duneos_bin_args` must declare FS_READ (`permissions` ≥ 32)** — `duneos_bin_args` `open()`s `/tmp/.exec_args`, which the VFS permission layer gates on FS_READ (bit 32). With `permissions: 0` the open fails, `duneos_bin_args` returns 0, so `argc` is always 0 and the app never sees its argument. This is invisible to the host tests and CI (they exercise the pure arg-parsing logic, which is correct) and only shows on hardware — USB-01's `usbmode jtag` printed usage and `reboot download` degraded to a plain reboot until USB-02 set both manifests to `permissions: 32`. `tools/dbt/tests/test_bin_args_need_fs_read.py` now fails any `duneos_bin_args` app whose manifest lacks the bit.
- **A `/dev/spidev<B>.<C>` node is one HAL device shared by every open, so mode and speed are last-writer-wins** — the node (one per board-declared chip-select, `drv_spi.c`) adds its `spi_device_handle_t` once and refcounts it, so two apps on the display node no longer overwrite each other's CS the way two opens of the old per-bus node did. They still share one panel: don't declare interactive display apps (g_shell, gfx_demo) as daemons in `init.yaml`. `SPI_IOC_MESSAGE` runs under the node's lock inside a kernel I/O section, one chip-select cycle per transfer (`cs_change` is ignored: holding CS needs `spi_device_acquire_bus`, which cannot take a finite wait on the T-Embed's shared bus).
- **Two tasks reading the same `/dev/ttyGS0` fd steal alternating bytes** — init deduplication must compare by app name (basename without `.dap`), not path. Flash entry wins.
- **DHI phase boundary: FreeRTOS stays until Phase 26** — Phase 24 removes hardware-peripheral IDF includes from drivers. FreeRTOS primitives (`vTaskDelay`, `xTaskCreate`, `freertos/*.h`) are NOT Phase 24 scope.
- **ADC unit ID convention: 1-based in HAL, 0-based in ESP-IDF** — `DUNEOS_BATTERY_ADC_UNIT=1` for ADC1. `hal_adc.c` converts with `(adc_unit_t)(cfg->unit_id - 1)`. Never store the ESP-IDF enum name in `board_config.h`.
- **`duneos_hal_delay_us()` is a hardware busy-wait** — no OS yield. Use only for µs-level delays in drivers. For task delays use `vTaskDelay()`. Never use for delays > ~1 ms.
- **`esp_rom_printf` in exception/WDT handlers is last-resort panic output** — bypasses VFS/UART entirely, works when allocator and scheduler are dead. Do NOT replace with `klog_e()` or `dprintf()`. Phase 26 (OSAL) abstracts it as `osal_panic_print()`.
- **`xTaskGetTickCount() * portTICK_PERIOD_MS` for event timestamps is wrong** — use `(uint32_t)(duneos_hal_monotonic_us() / 1000)` instead (hardware ESP timer, µs precision, no wrap issues).
- **`arch.cmake` guard must check `IDF_TARGET_ARCH`, not just `CONFIG_IDF_TARGET_ARCH_XTENSA`** — `CONFIG_*` vars are empty during the requirements phase. Without `IDF_TARGET_ARCH` in the guard, `DUNEOS_KERNEL_REQUIRES` is never populated and arch-specific headers are missing at compile time.
- **Every `esp_vfs` registration consumes one table slot, and an `ESP_ERROR_CHECK` aborts the boot when none is left** — the history: with the flash root, `/data /sd /tmp /dev /dev/ttyGS0` + console, the default `CONFIG_VFS_MAX_COUNT=8` left lwIP no slot for its lazy socket fd-range registration, and the first `duneos_wifi_init()` died inside `vfs_lwip.c` (`esp_vfs_register_fd_range` → `ESP_ERR_NO_MEM`), regardless of free heap. Since VFS-NATIVE-01 S3/S5 nothing of DuneOS registers with `esp_vfs`: the file systems, `/dev`, `/tmp` and sockets are native backends of `duneos_vfs`, lwIP's registration is an empty `--wrap` in `arch/xtensa_esp32s3/hal/hal_lwip_glue.c`, and only ESP-IDF's own console devices (nullfs, `/dev/console`, one console device, 3 on every bench board) are left, behind the `vfs/vfs_esp.c` passthrough. `sdkconfig.defaults` sets `VFS_MAX_COUNT=4` with the count; `tools/dbt/tests/test_esp_vfs_allowlist.py` fails any new `esp_vfs_register*` call or `esp_vfs*.h`/`esp_littlefs.h` include. Do not call `read`/`write`/`close` on a socket fd through libc from an ESP-IDF component: lwIP no longer answers there.
- **`esp_rom_printf` output is captured into the klog ring** (`klog_capture_rom_output()`, first call in `duneos_boot.c`) — panic/assert/abort details (`_esp_error_check_failed` file:line) are readable post-mortem via `klog` whenever the system survives an app-kill recovery. On the ESP32-S3 the ring lives in RTC SLOW memory (RAM-03, `klog_ring.c`, 7680 B), so the captured output also survives a warm reset or panic reboot: `klog` shows it above a `ring kept from previous boot` line, and a power cycle starts empty. Without it those messages go to UART0, which has no header on the CardPuter. Do not remove the hook; it is the only assert visibility on this board.
- **`ESP_ERROR_CHECK` inside ESP-IDF aborts — DuneOS kernel wrappers must pre-flight what IDF would check** — e.g. `duneos_wifi_init()` refuses with `-ENOMEM` when internal RAM is below the WiFi bring-up watermark instead of letting `esp_netif`/lwIP abort mid-init. A daemon poking a driver at a bad time must get an errno it can back off from, never take the system down.

## Code Style & Constraints

- **Kernel:** C17, no C++, no exceptions, no external dependencies beyond ESP-IDF
- **Tooling** (`dbt.py`, `duneos-bspgen`): Python
- **ABI stability:** any breaking change to exported symbols or struct layouts requires `DUNEOS_ABI_VERSION` bump in `abi.h`
- **No MMU** → strict conventions, Task WDT, stack canaries (delivered — see Phase 20 above), per-app exception handlers
- **No comments explaining what code does** — only comments for non-obvious WHY
- **Keep the docs in sync, in the same change** — adding a target architecture, enriching the SDK or a public API (incl. a new `duneos.yaml` field), bumping `DUNEOS_ABI_VERSION`, adding a driver/board/app, or moving the kernel/userspace boundary must update the docs in the same PR: the MkDocs wiki under `docs/dev/` (and `docs/user/` if user-facing), the relevant ADR, and `ROADMAP.md`. A change that alters a documented interface is not done until its doc is updated. (This is about external docs tracking real interface changes — distinct from the code-comment economy rule above.) Where each piece of documentation goes: an app's or command's usage goes in its own `README.md`, next to its `duneos.yaml` (its first sentence is its line in the catalogue, its `category` is its group, a folder under `apps/system/bin/` is a command); a library's API goes in `sdk/<area>/README.md`; a guide stays in `docs/` and has an entry in the `mkdocs.yml` menu; internals go to a developer page; IDs, phases and board runs go to `ROADMAP.md`, specs, ADRs and `CHANGELOG.md`. `tools/wiki/` builds the catalogue at `mkdocs build --strict`. Documentation never enters a `.dap` or the flash image. The wiki (`docs/` plus those READMEs, published by MkDocs) is product documentation for people who use DuneOS and people who build on it: it says what DuneOS does and how, in plain terms. Internal ticket IDs, phase numbers, board runs and tracking pages belong in `ROADMAP.md`, `specs/`, the ADRs, `CHANGELOG.md` and `project/`; `tools/dbt/tests/test_wiki_is_product_docs.py` fails any published page, READMEs under `apps/` and `sdk/` included, that carries them.

## References

- **Architecture Decision Records** — [`docs/adr/`](docs/adr/) (**84** ADRs, 000 to 069, 071, 072 and 074 to 085, as of 2026-12). Authoritative for design intent. Note ADRs 025-038 describe delivered work that no roadmap phase accounts for; the gap is recorded in `ROADMAP.md`, not resolved.
- **Unscheduled ideas** — [`docs/backlog.md`](docs/backlog.md)
- **Roadmap** — [`ROADMAP.md`](ROADMAP.md) plus [`project/roadmap/`](project/roadmap/). Phases (delivered and next) plus the open rows of the 2026-09 legacy-audit debt; the full record (LEG-01…LEG-41) is [`project/legacy-audit.md`](project/legacy-audit.md). `ROADMAP.md` is a front page (what runs where, Now, Next, Later, Waiting on the owner); the detail lives in `project/roadmap/` (`delivered.md`, `apps.md`, `platform.md`, `milestone-xtensa.md`, `workstreams.md`, `board-runs-pending.md`, `board-runs-passed.md`). The orchestrator updates Now, Next and Waiting on the owner at each merge; no test enforces it.
- Flipper Zero FAP loader: [flipperzero-firmware](https://github.com/flipperdevices/flipperzero-firmware)
- ESP-IDF VFS: [ESP-IDF VFS docs](https://docs.espressif.com/projects/esp-idf/en/latest/esp32/api-reference/storage/vfs.html)
