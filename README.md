<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/assets/readme_banner_dark.png">
    <img src="docs/assets/readme_banner_light.png" alt="DuneOS" width="620">
  </picture>
</p>

**A tiny operating system for ESP32-S3 handhelds that loads its apps at runtime — like a Flipper Zero, but POSIX underneath.**

DuneOS is a minimalist OS for ESP32-S3 microcontrollers. Apps are *not* baked into the firmware: you compile an app separately, drop its `.dap` (an ET_REL ELF object) onto flash or an SD card, and the kernel relocates and runs it on demand — the same model as the Flipper Zero's `.fap` apps, so you add, remove, or sideload a tool with no firmware rebuild. Underneath sits a real kernel/userspace split with a POSIX subset (files, threads, time, sockets) reached through `libdune.a` and a versioned, typed function-pointer ABI, plus declarative YAML boards that a generator turns into C. The ambition is a Flipper-/Bruce-class app ecosystem tied to neither one device nor one CPU: Espressif Xtensa runs today, ESP32-P4 / RISC-V is the next port, and the Cortex-M family (STM32, RP2040, nRF52) is the longer horizon.

## Try it

**Flash from your browser** (Chrome or Edge, over USB, nothing to install): [web flasher](https://naejel.github.io/DuneOS/user/web-flash/). Supported boards: **M5Stack CardPuter** and **LilyGo T-Embed CC1101**. Files for offline flashing are on the [latest release](https://github.com/NaejEL/DuneOS/releases/tag/v0.5.0). DuneOS is a 0.x pre-release: anything may still change. Developers who build from source use `dbt`, see [Quick start](#quick-start).

## Architecture

```mermaid
block-beta
  columns 1
  apps["Apps (.dap, ET_REL ELF) + per-chip drivers in userspace — libdune.a → PicoLibc + duneos_api_t"]
  abi["duneos_api_t — ABI v10 typed dispatch table + per-app permission bitmask (loader injects &api)"]
  block:mid
    columns 2
    loader["ELF loader"]
    vfs["VFS — / (LittleFS sysbin) · /sd · /tmp · /dev/* (uart0, klog, i2c-0, spidev1.0, disp0, fb0, input/event0, ttyUSB0, battery0, …)"]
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

Isolation is convention plus pointer validation at the syscall boundary (`check_user_ptr` / `check_app_writable_ptr`), not hardware memory protection — there is no MMU, so the permission bitmask is advisory. Run `.dap` files only from sources you trust ([ADR 011](docs/adr/011-threat-model.md)).

## Documentation

The full guide lives on the **[DuneOS documentation site](https://naejel.github.io/DuneOS/)** (MkDocs sources under [`docs/`](docs/)). Start here:

**User guide**

- [What is DuneOS](https://naejel.github.io/DuneOS/user/what-is-duneos/) — the idea, and how it differs from Zephyr, ESP-IDF, and the Flipper firmware
- [Flash from your browser](https://naejel.github.io/DuneOS/user/web-flash/) · [Flashing](https://naejel.github.io/DuneOS/user/flashing/) · [Running apps](https://naejel.github.io/DuneOS/user/running-apps/) · [The launcher](https://naejel.github.io/DuneOS/user/the-launcher/)

**App developer guide**

- [The SDK](https://naejel.github.io/DuneOS/dev/the-sdk/) · [Writing an app](https://naejel.github.io/DuneOS/dev/writing-an-app/) · [The ABI](https://naejel.github.io/DuneOS/dev/abi/) · [App manifest & capabilities](https://naejel.github.io/DuneOS/dev/sdk/app-manifest/)
- [Graphics & display](https://naejel.github.io/DuneOS/dev/sdk/graphics/) · [UI widget toolkit](https://naejel.github.io/DuneOS/dev/sdk/ui-toolkit/) · [Input & intents](https://naejel.github.io/DuneOS/dev/sdk/input-intents/) · [Sensors & battery](https://naejel.github.io/DuneOS/dev/sdk/sensors-battery/)

**Build system — `dbt`**

- [dbt overview](https://naejel.github.io/DuneOS/dev/dbt/overview/) · [Build and flash](https://naejel.github.io/DuneOS/dev/build-and-flash/) · [System images & profiles](https://naejel.github.io/DuneOS/dev/dbt/system-images/) · [Testing & gates](https://naejel.github.io/DuneOS/dev/dbt/testing/)

**Kernel & contributing**

- [Architecture](https://naejel.github.io/DuneOS/dev/architecture/) · [Kernel / userspace boundary](https://naejel.github.io/DuneOS/dev/kernel-userspace-boundary/) · [Kernel internals](https://naejel.github.io/DuneOS/dev/kernel-internals/)
- [Adding a driver](https://naejel.github.io/DuneOS/dev/adding-a-driver/) · [Adding a board](https://naejel.github.io/DuneOS/dev/adding-a-board/) · [Adding an architecture](https://naejel.github.io/DuneOS/dev/adding-an-architecture/) · [Contributing](https://naejel.github.io/DuneOS/dev/contributing/)

## The dbt tool

Everything you do to a DuneOS tree goes through **`dbt`** — the DuneBuild Tool (`tools/dbt.py`). One command drives the kernel firmware, the userspace apps, the board BSP, the on-flash system images, and the test gates; there is no second tool to learn. Run it with **no arguments** and it opens a full-screen **TUI** — board/port/profile pickers, a profile editor, and one-key build / flash / deploy / monitor / test actions, each mapping to a CLI verb.

<p align="center"><img src="docs/assets/screenshots/dbt-dashboard.png" alt="The dbt TUI dashboard" width="700"></p>

| Area | Verbs | What it does |
| --- | --- | --- |
| **Kernel** | `flash kernel` | Regenerate the BSP, build the firmware, flash it, optionally monitor |
| **Apps** | `new` · `build` · `info` · `deploy` · `buildall` | Scaffold, build (`libdune.a` + the needed SDK libs), inspect and deploy `.dap` apps |
| **System images** | `system list/use/check/build/flash/deploy/size/diff` | Compose an on-flash LittleFS image from a `profiles/<name>/profile.yaml` recipe |
| **Boards** | `bspgen` · `setup` | Turn `board.yaml` into `board_config.h` / `sdkconfig.board` / `partitions.csv`; first-time wizard |
| **Testing** | `test` · `qemu` | Run the pytest / fuzz / QEMU gates; boot a hardware-free image under QEMU |
| **Assets** | `img convert/splash` | Convert images to the `.dr` format and build splash screens |

The TUI is the quickest way in — `python tools/dbt.py tui` (or just `dbt`). Full reference: [dbt overview](https://naejel.github.io/DuneOS/dev/dbt/overview/), [Build and flash](https://naejel.github.io/DuneOS/dev/build-and-flash/), [System images & profiles](https://naejel.github.io/DuneOS/dev/dbt/system-images/), [Testing & gates](https://naejel.github.io/DuneOS/dev/dbt/testing/).

## Quick start

This path is for developers: it builds from source. A clone *with submodules* and ESP-IDF v6.0.1 are the prerequisites (`git submodule update --init third_party/cjson third_party/littlefs`).

Prefer a menu over the command line? Just run **`python tools/dbt.py tui`** (or `dbt` with no arguments) and drive everything below from the dashboard above. The equivalent CLI path:

```bash
echo m5stack-cardputer > .duneos_board           # gitignored, per-developer
echo /dev/ttyACM0      > .duneos_port
python tools/dbt.py flash kernel                 # build + flash the firmware
python tools/dbt.py system use cardputer-default && python tools/dbt.py system flash
```

→ Full guide: [Build and flash](https://naejel.github.io/DuneOS/dev/build-and-flash/). Generated files (`board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`) are never hand-edited — change `board.yaml` and re-run bspgen.

## Status

DuneOS is well past proof-of-concept: it boots from flash with or without an SD card, loads apps from `/bin` and `/sd/apps`, exposes a stable typed ABI (**v7**) via `libdune.a`, and ships a shell, a coverflow launcher, a WiFi daemon, and USB MTP + CDC on native-USB boards. **Phase 26** (OSAL + scheduler portability) is in progress and **Phase 27** (native VFS + networking) is not started in-tree (two draft pull requests are held). The phase-by-phase plan lives in [`ROADMAP.md`](ROADMAP.md); the legacy-audit debt is recorded in [`project/legacy-audit.md`](project/legacy-audit.md).

## Boards

| Board | SoC | Role |
| --- | --- | --- |
| **M5Stack CardPuter** | ESP32-S3FN8 (Xtensa) | Primary — keyboard + ST7789, native USB |
| **LilyGo T-Embed CC1101** | ESP32-S3 (Xtensa) | Primary — rotary + buttons, CC1101 sub-GHz radio |
| **M5Stack Core** | ESP32 (Xtensa), 16 MB flash, no PSRAM | 320x240 display, three buttons, IP5306 battery, WiFi; shell on its CP2104 USB-UART port |
| ESP32-S3-DevKitC | ESP32-S3 (Xtensa) | Reference |
| **Guition JC4880P443C** | ESP32-P4 + ESP32-C6 (RISC-V) | 4.3″ MIPI-DSI touchscreen, SD card and WiFi through its ESP32-C6 companion; touch and sound still to come |

Also supported: ESP32-S3-QEMU (hardware-free test bench) and Kincony-A16 (ESP32, Ethernet).

## License

DuneOS is licensed under the **GNU Lesser General Public License v3.0 or later** ([`LICENSE`](LICENSE)). Copyright © 2026 Jean Le Quellec. LGPL for a concrete reason: an app merely linking `libdune.a` is **not** a derivative work and may choose its own license, while changes to the kernel, the loader, or libdune themselves stay LGPL ([`NOTICE`](NOTICE) records the reasoning and the third-party terms).

## Contributing

See [`CONTRIBUTING.md`](CONTRIBUTING.md) — setup, the gate commands to run before a pull request, and the house rules. Design intent lives in the [Architecture Decision Records](docs/adr/); exhaustive conventions and hard-won lessons in [`CLAUDE.md`](CLAUDE.md).
