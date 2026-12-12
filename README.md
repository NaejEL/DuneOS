# DuneOS

**A tiny operating system for ESP32-S3 handhelds that loads its apps at runtime — like a Flipper Zero, but POSIX underneath.**

DuneOS is a minimalist OS for ESP32-S3 microcontrollers. Its defining trait: applications are *not* baked into the firmware. You compile an app separately, drop the resulting `.dap` (an ET_REL ELF object) onto flash or an SD card, and the kernel relocates and runs it on demand — the same model as the Flipper Zero's `.fap` apps. Add a tool, remove a tool, sideload a friend's app: no firmware rebuild, no reflash.

Under that app model is a real system: a POSIX subset (files, threads, time, sockets) via PicoLibc + `libdune.a`, a small kernel reached through a versioned, typed function-pointer ABI, and a declarative YAML board description that a generator turns into C. No Linux. No MMU. FreeRTOS does the scheduling; everything else is DuneOS.

📖 **Documentation:** **[DuneOS developer & user guide](https://naejel.github.io/DuneOS/)** — the full site (MkDocs sources under [`docs/`](docs/)).

## Why DuneOS

- **Portable multitool apps.** One `.dap` runs on a CardPuter (keyboard + screen), a T-Embed CC1101 (rotary + buttons + sub-GHz radio), and the next board you bring up — because apps talk to the hardware through runtime-queried abstractions (display geometry, input *intents* rather than key codes, `/dev` devices) instead of compiled-in pin numbers. The ambition is a Flipper-/Bruce-class app ecosystem that is not tied to one device.
- **A real kernel/userspace split without an MMU.** The kernel exports a typed `duneos_api_t` dispatch table (ABI v5); the loader injects it into each app and binds POSIX plus DuneOS symbols. Every app declares, in its manifest, which capability classes it touches (GPIO, I2C, SPI, net, filesystem, framebuffer, …) as a permission bitmask the loader checks at symbol-resolution time.
- **Drivers live in userspace.** A display, an I2C expander, or a CC1101 radio is a *library* an app links and drives over `/dev/i2c-0`, `/dev/spi-1`, `/dev/disp0` — not a kernel change. The kernel stays small; the ecosystem grows in userspace.
- **Declarative boards.** `board.yaml` → `bspgen` → `board_config.h` + `sdkconfig.board` + `partitions.csv`. Bringing up a board is editing YAML, not hunting through CMake and Kconfig.
- **Not tied to one chip — by design.** DuneOS runs on Espressif Xtensa today; the OSAL, the pure-C HAL headers, and `arch.cmake` self-selection are the seams for going further. **ESP32-P4 (RISC-V)** is the next port — targeting the Guition JC4880P433C touchscreen board — and the longer-term ambition reaches the Cortex-M family (STM32, RP2040, nRF52, …) and eventually x86_64. The goal is a Flipper-/Bruce-class app ecosystem tied to neither one device nor one CPU architecture.

## Where DuneOS sits

DuneOS borrows one idea from the Flipper Zero and one from Buildroot, and glues them together with a small POSIX layer. It is not an RTOS competitor and not a Linux replacement — it is a thin app-loading OS for microcontroller handhelds. Fair comparison against the nearest neighbours:

| | App model | Isolation | How DuneOS relates |
| --- | --- | --- | --- |
| **Flipper Zero firmware** | Runtime-loaded `.fap` apps (ET_REL ELF) — the closest analog | No MMU; cooperative | Same loader idea. DuneOS adds a POSIX subset + the `libdune` SDK and aims at many boards/architectures, instead of being tied to one device. |
| **Zephyr RTOS** | Apps are statically linked into a single firmware image; no runtime loading, no on-device app store | Optional MPU-isolated userspace on supported SoCs | DuneOS loads apps at runtime and sideloads them from SD. It trades Zephyr's breadth, driver catalog and maturity for that dynamic-app model. |
| **Bare-metal / ESP-IDF / Arduino** | One program; every change is a full firmware rebuild + reflash | None | DuneOS adds a kernel/userspace split (typed ABI + per-app permission bitmask), a VFS/POSIX layer, and runtime-loaded apps on top of ESP-IDF. |

Be clear about what DuneOS does **not** have. There is no MMU and no hardware memory protection, so the permission bitmask is *advisory* — it declares intent and gates symbol binding, not a sandbox (run `.dap` files only from sources you trust; see [ADR 011](docs/adr/011-threat-model.md)). The ecosystem is small and young. And it runs on Espressif Xtensa only today (ESP32 / ESP32-S3) — RISC-V and non-ESP-IDF ports are ambition and bring-up, not shipped. The payoff for those trade-offs is the thing none of the three above offers at once: add, remove, or sideload an app with no firmware rebuild.

## Status

DuneOS is well past proof-of-concept. It boots from on-chip flash with or without an SD card, loads apps from `/bin`, `/sd/bin`, and `/sd/apps`, exposes a stable typed ABI (**v5**) to userspace via `libdune.a`, ships a shell with ~30 built-in commands, a coverflow launcher, a WiFi daemon, and USB MSC + CDC on native-USB boards. Built on **ESP-IDF v6.0.1**.

The full, phase-by-phase plan and the legacy-audit debt live in [`ROADMAP.md`](ROADMAP.md). Snapshot:

| Area | Status |
| --- | --- |
| Kernel, VFS, drivers (GPIO, I2C, SPI, input, display, battery) | ✅ shipped |
| ELF ET_REL loader + relocations (Xtensa) + per-app heap/WDT/exception handler | ✅ shipped |
| Typed ABI (`duneos_api_t`, **v5**) + `libdune.a` + PicoLibc | ✅ shipped |
| Flash-first boot (LittleFS `sysbin` at root), boot without SD | ✅ shipped |
| USB device subsystem (TinyUSB MSC + CDC), software download-mode entry | ✅ shipped |
| `dbt` tooling: multi-arch toolchain plugins, TUI, `dbt system` image recipes | ✅ shipped |
| DHI — pure HAL headers + `arch.cmake` self-selection | ✅ shipped |
| Safe boot & recovery (circuit breaker, recovery-pin hold, recovery profile) | ✅ code complete, HW-validation open |
| Input portability (intents, not key codes) | ✅ code complete, HW-validation open |
| **Phase 26 — OSAL + scheduler portability** | 🟡 **in progress** — the seam, core routing and host (pthread) backend are merged; the board-gated ABI-migration stage remains |
| **Phase 27 — native VFS + networking** | ⏭ next — `select()` on `/dev` fds delivered as an interim; native `duneos_vfs`, `poll()`, and the WiFi/socket rewrite follow |
| Phase 28 — Espressif RISC-V (ESP32-P4 — the Guition JC4880P433C touchscreen board — + ESP32-C6) · 28.5 — ESP-IDF decoupling · 29 — first non-ESP-IDF port (Cortex-M ambition: STM32, RP2040, nRF52, …) | ⏭ planned |

> **Memory hardening (Phase 20)** is mostly shipped — per-app heap pool, Task WDT, per-app exception handler, syscall pointer validation, FreeRTOS stack canary. The remaining item is userspace TLSF pool ownership.

### Boards

| Board | SoC | Flash / PSRAM | Role |
| --- | --- | --- | --- |
| **M5Stack CardPuter** | ESP32-S3FN8 (Xtensa) | 8 MB / none | Primary — keyboard + ST7789 display, native USB |
| **LilyGo T-Embed CC1101** | ESP32-S3 (Xtensa) | 16 MB / 8 MB OPI | Primary — rotary + buttons, CC1101 sub-GHz radio, BQ27220 fuel gauge |
| **ESP32-S3-DevKitC** | ESP32-S3 (Xtensa) | 8 MB / 8 MB OPI | Reference |
| ESP32-S3-QEMU (± PSRAM) | ESP32-S3 (emulated) | — | Hardware-free test bench |
| Kincony-A16 | ESP32 (Xtensa) | 4 MB / none | Ethernet, UART console |
| **Guition JC4880P433C** | ESP32-P4 + ESP32-C6 (RISC-V) | 32 MB PSRAM | Next — 4.3″ MIPI-DSI capacitive touchscreen (Phase 28) |
| ESP32-C3-DevKitC · ESP32-P4-DevKitM | RISC-V | — | In bring-up (Phase 28) |

## dbt — one tool for the whole workflow

Almost every build, flash, and packaging action goes through **`dbt`** (the DuneBuild Tool): `tools/dbt.py` is a thin wrapper over the `tools/dbt/` Python package (`tools/dbt/cli.py`), a single entry point that bootstraps its own pinned virtualenv on first run. One command set drives the kernel firmware, the userspace apps, the board BSP, the on-flash distribution, and the test gates — so board selection, serial port, and toolchain stay consistent across all of them. Run it with no arguments and you get the [TUI](#or-drive-it-all-from-the-tui); run it with a verb and it does one thing.

Toolchains are **plugins**: each SDK family is one module under `tools/dbt/toolchain/` declaring the architectures it builds (the shipped `esp_idf` plugin covers the Xtensa and RISC-V ESP32 families), so the same verbs build for every target and adding an SDK is dropping in a plugin. What `dbt` can do:

| Area | Verbs | What it does |
| --- | --- | --- |
| **Kernel** | `flash kernel` (`--build-only` · `--flash-only` · `--monitor`) | build and flash the firmware image — wraps `idf.py` with the active board, port, and arch plugin |
| **Apps** | `new` · `build` · `info` · `deploy <path>` · `buildall [path]` · `clean` / `cleanall` | scaffold an app, compile the one in the current directory into its `.dap` (linking `libdune.a`), inspect its ELF sections/symbols/relocations, and copy it — or every app — to an SD card |
| **Boards** | `bspgen [board]` (`--all` · `--list` · `--dry-run`) · `setup` | regenerate the BSP (`board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`) from `board.yaml`; `setup` is the board/port/ESP-IDF wizard |
| **Distributions** | `system list` / `use` / `check` / `build` / `flash` / `size` / `diff` / `deploy` · `flash sd <path>` | compose, validate, and flash an on-flash system image from a profile recipe — detailed in [Compose your own distribution](#compose-your-own-distribution) below |
| **Assets** | `img convert` · `img splash` | convert PNG/JPEG to the `.dr` RGB565 raster, or render the procedural splash art |
| **Tests & emulation** | `test` (`--fuzz` · `--qemu`) · `qemu` | run the pre-PR test gates (opt-in fuzz and QEMU benches), or boot the image under QEMU and assert the boot + `.dap`-load sequence |
| **Interactive** | *(no arguments)* → `tui` | the full-screen front end to all of the above |

The step-by-step for each — flashing modes, SD deployment, board bring-up — lives in the docs site's [Build and flash](https://naejel.github.io/DuneOS/dev/build-and-flash/) page.

## Compose your own distribution

The thing you flash to a board is not a fixed image — it is a **distribution you compose**. A profile recipe (`profiles/<name>/profile.yaml`) describes a complete on-flash system in a few lists:

```yaml
name: cardputer-default
board: m5stack-cardputer
apps_flash: [ls, cat, free, wifi_daemon, usb_shell, splash, …]   # baked into flash
apps_sd:    [g_shell, gfx_demo, tcp_client, wifi]                # staged to the SD card
init_flash:                                                      # services started at boot
  - { path: /bin/usb_shell.dap,   restart: always }
  - { path: /bin/splash.dap,      restart: 'no' }
```

This is a Buildroot/Yocto-style "build your own distro" model, scoped down to a handheld: you decide which apps are resident in flash, which ride along on SD, and which daemons start at boot with what restart policy. The `dbt system` family operates on the active profile:

| Verb | Does |
| --- | --- |
| `list` / `use` | show profiles · set the active one |
| `check` | validate every app reference and every boot-service ref; warn when an app asks for permissions the board's drivers don't provide |
| `build` / `flash` | compile the profile's apps · write the `sysbin` LittleFS image (mounts at `/` — no `/flash` prefix) |
| `size` | projected image size against the partition budget |
| `diff` | compare two profiles' app lists and boot services |
| `deploy` | stage the SD-side apps + a generated `/sd/init.yaml` onto a card |

Profiles ship for every board, in default / full / net / recovery variants — read them under [`profiles/`](profiles/) and copy one to start your own.

## Getting started

**Prerequisites:** ESP-IDF v6.0.1 (`IDF_PATH` set, or a `.duneos_idf` file at the repo root); Python 3.10+ (`tools/dbt.py` bootstraps its own pinned virtualenv on first use); a clone *with submodules* (`git submodule update --init third_party/cjson third_party/littlefs`). The Xtensa toolchain ships with ESP-IDF.

```bash
# 1. pick a board + port, generate the BSP (board_config.h, sdkconfig.board, partitions.csv)
echo m5stack-cardputer > .duneos_board      # gitignored, per-developer
echo /dev/ttyACM0      > .duneos_port
python tools/duneos-bspgen.py boards/m5stack-cardputer/board.yaml

# 2. flash the kernel, then compose + flash a system image
python tools/dbt.py flash kernel
python tools/dbt.py system use cardputer-default
python tools/dbt.py system flash

# 3. build an app and launch it by name from the shell (or the coverflow launcher)
cd apps/user/hello_world && python ../../../tools/dbt.py build
```

Generated files (`board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`) are **never hand-edited** — change `board.yaml` and re-run bspgen; switching boards needs a full clean. The [documentation site](https://naejel.github.io/DuneOS/) carries the step-by-step: flashing modes, deploying to SD, board bring-up, and the SDK reference.

### Or drive it all from the TUI

```bash
python tools/dbt.py tui
```

A full-screen Textual interface (two-panel, btop/ranger-style) that is a first-class front end to the same actions, not a toy: board and port pickers, a BSP generator, a **profile and boot editor** (toggle apps between flash and SD, set `restart` policies, order services with `after:`), and build / flash-kernel / flash-system / deploy / monitor / test actions — each streaming its output live. The guided alternative to memorising the CLI verbs.

## The SDK and the app model

An app is plain C with a `duneos.yaml` manifest and an `app_main()` entry. `libdune.a` (linked automatically by `dbt`) gives you standard POSIX on top of PicoLibc and the ABI:

```c
#include <unistd.h>
#include <duneos/libdune.h>

void app_main(void)
{
    dprintf(1, "hello from DuneOS\n");
    duneos_exit(0);
}
```

```yaml
# duneos.yaml
name: hello_world
version: "0.1.0"
required_abi_version: 5
permissions: 96            # FS_READ | FS_WRITE
stack_size: 8192
heap_size: 16384           # optional
category: tools            # launcher grouping (radio/nfc/wifi/tools/games/utilities/system)
sources:
  - hello_world.c
```

Permission bits: `GPIO=1` `UART=2` `SPI=4` `I2C=8` `NET=16` `FS_READ=32` `FS_WRITE=64` `BATTERY=128` `INPUT=256` `FB=512` `NET_RAW=1024`.

> **Permissions are advisory, not hardware-enforced.** The ESP32-S3 has no MMU. The bitmask declares intent and the loader binds or refuses kernel symbols accordingly, but a malicious app could scan memory and call kernel functions directly. **Run `.dap` files only from sources you trust.** See [ADR 011](docs/adr/011-threat-model.md). Signed provenance is planned.

Apps ship as **ET_REL ELF objects** carrying a JSON manifest in a `.duneos_manifest` section. At launch the loader parses the ELF, copies `.text` into a shared 64 KB exec pool and the data sections into a private per-app pool, applies the relocations, resolves undefined symbols against the kernel's exported table (POSIX + `duneos_api_t`), and starts `app_main()` in its own FreeRTOS task. The loader rejects a `.dap` built for a different ISA or a newer ABI, so a wrong-board binary fails cleanly.

## Architecture

```mermaid
block-beta
  columns 1
  apps["Apps (.dap, ET_REL ELF) + per-chip drivers in userspace — libdune.a → PicoLibc + duneos_api_t"]
  abi["duneos_api_t — ABI v5 typed dispatch table + per-app permission bitmask (loader injects &api)"]
  block:mid
    columns 2
    loader["ELF loader"]
    vfs["VFS — / (LittleFS sysbin) · /sd · /tmp · /dev/* (uart0, klog, i2c-0, spi-1, disp0, fb0, input/event0, ttyUSB0, battery0, …)"]
  end
  block:run
    columns 2
    supv["Supervisor — 4 slots, IPC queues"]
    init["Init (init.yaml: / then /sd) — restart policies + circuit breaker, per-app heap + WDT + exception handler"]
  end
  hal["HAL — hal_uart / gpio / i2c / spi / adc / time.h (pure C)"]
  idf["ESP-IDF v6.0.1 + FreeRTOS"]
  style apps fill:#1e88e533,stroke:#1e88e5,stroke-width:2px
  style abi fill:#e0a80033,stroke:#e0a800,stroke-width:2px
  style loader fill:#43a04733,stroke:#43a047,stroke-width:2px
  style vfs fill:#43a04733,stroke:#43a047,stroke-width:2px
  style supv fill:#43a04733,stroke:#43a047,stroke-width:2px
  style init fill:#43a04733,stroke:#43a047,stroke-width:2px
  style hal fill:#7e57c133,stroke:#7e57c1,stroke-width:2px
  style idf fill:#607d8b33,stroke:#607d8b,stroke-width:2px
```

Isolation is convention plus pointer validation at the syscall boundary (`check_user_ptr` / `check_app_writable_ptr`), not hardware memory protection. The full tree, the `arch.cmake` guard rules, and the third-party-library policy are in [CLAUDE.md](CLAUDE.md).

## License

DuneOS is licensed under the **GNU Lesser General Public License v3.0 or later** ([`LICENSE`](LICENSE), incorporating [`LICENSE.GPL-3.0`](LICENSE.GPL-3.0)). Copyright © 2026 Jean Le Quellec.

LGPL for a concrete reason: an app links `libdune.a` and calls the kernel through a function-pointer table — linking, not a syscall boundary. An app that merely links `libdune.a` is **not** a derivative work for LGPL purposes and may choose its own license; changes to the kernel, the loader, or libdune themselves stay LGPL. [`NOTICE`](NOTICE) records the reasoning and the third-party terms.

## Contributing

See [`CONTRIBUTING.md`](CONTRIBUTING.md) — setup, the gate commands to run before a pull request, and the house rules. Design intent lives in the **[Architecture Decision Records](docs/adr/)**; the plan and the debt ledger in [`ROADMAP.md`](ROADMAP.md); exhaustive conventions and hard-won lessons in [`CLAUDE.md`](CLAUDE.md).

## References

- [DuneOS documentation site](https://naejel.github.io/DuneOS/) — developer and user guides
- [Flipper Zero FAP loader](https://github.com/flipperdevices/flipperzero-firmware) — ET_REL loader reference
- [ESP-IDF VFS](https://docs.espressif.com/projects/esp-idf/en/latest/esp32/api-reference/storage/vfs.html)
- [Zephyr Device Tree](https://docs.zephyrproject.org/latest/build/dts/intro.html) — BSP-generator inspiration
