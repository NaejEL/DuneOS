# DuneOS

**A small operating system for Espressif microcontrollers — ESP32-S3, ESP32 and ESP32-P4 — that loads its apps at runtime. Like a Flipper Zero, but POSIX underneath, for handhelds and robots.**

DuneOS is a minimalist OS for Espressif microcontrollers (Xtensa and RISC-V) whose defining trait is
that applications are not baked into the firmware. You compile an app
separately, drop the resulting `.dap` file onto flash or an SD card, and the
kernel relocates and runs it on demand — the same idea as the Flipper Zero's
`.fap` apps. Add a tool, remove a tool, sideload a friend's app: no firmware
rebuild, no reflash.

Underneath that app model is a real system — a POSIX subset (files, threads,
time, sockets) through PicoLibc and `libdune.a`, a small kernel reached through
a versioned typed function-pointer ABI, and boards described declaratively in
YAML that a generator turns into C. No Linux. No MMU. FreeRTOS schedules;
everything else is DuneOS.

**[Apps and commands](apps/index.md)** - everything you can run on a DuneOS device, one page each.

## Choose your track

!!! tip "I want to use a DuneOS device"
    Flash a board, copy apps onto it, and drive it from the shell and the
    launcher — no kernel knowledge required.

    - **[What is DuneOS](user/what-is-duneos.md)** — the device, in plain terms
    - **[Flash from your browser](user/web-flash.md)** — the fastest way onto a CardPuter or T-Embed
    - **[Flashing a device](user/flashing.md)** — release files, offline flashing and `dbt`
    - **[Running apps](user/running-apps.md)** — launch and sideload apps
    - **[Apps and commands](apps/index.md)** — what each one does
    - **[The launcher](user/the-launcher.md)** — the on-screen menu, categories, navigation

!!! abstract "I want to write apps for DuneOS"
    Use the SDK — the POSIX layer, graphics, the UI toolkit, input, sensors — to
    build portable `.dap` apps.

    - **[The SDK](dev/the-sdk.md)** — `libdune.a`, the POSIX layer, how apps link
    - **[Writing an app](dev/writing-an-app.md)** · **[The ABI](dev/abi.md)** · **[App manifest & capabilities](dev/sdk/app-manifest.md)**
    - **[SDK libraries](sdk-libraries/index.md)** — graphics, UI toolkit, input, sensors, LEDs, networking

!!! example "I want to build images and flash boards"
    The `dbt` tool builds the kernel, apps and system images, and runs the gates.

    - **[dbt overview](dev/dbt/overview.md)** — the tool, its verbs, the state files
    - **[Build and flash](dev/build-and-flash.md)** — kernel + apps, and the TUI
    - **[System images & profiles](dev/dbt/system-images.md)** — `dbt system`, LittleFS images
    - **[Testing & gates](dev/dbt/testing.md)** — `dbt test`, QEMU, fuzzing

!!! note "I want to work on the kernel"
    Add a driver, bring up a board, port to a new architecture, or change the
    kernel itself.

    - **[Architecture](dev/architecture.md)** · **[Kernel / userspace boundary](dev/kernel-userspace-boundary.md)** · **[Kernel internals](dev/kernel-internals.md)**
    - **[Adding a driver](dev/adding-a-driver.md)** · **[Adding a board](dev/adding-a-board.md)** · **[Adding an architecture](dev/adding-an-architecture.md)**
    - **[Contributing](dev/contributing.md)** — the pre-PR gates, house rules, where design intent lives

## At a glance

- **Target:** Espressif ESP32-S3 (Xtensa) today — the M5Stack CardPuter and the
  LilyGo T-Embed CC1101. Next up is **ESP32-P4 (RISC-V)** on the Guition
  JC4880P443C touchscreen board; the architecture seams (OSAL, HAL,
  `arch.cmake`) aim further still — the Cortex-M family (STM32, RP2040,
  nRF52, …) and eventually x86_64.
- **Toolchain:** ESP-IDF v6.0.1, CMake, `xtensa-esp32s3-elf-gcc`, and the `dbt`
  Python tool for apps and system images.
- **App format:** ET_REL ELF (relocatable object), ISA-specific, carrying a JSON
  manifest in a dedicated ELF section.
- **ABI:** a versioned function-pointer table, not CPU syscalls —
  see [The ABI](dev/abi.md).
- **No MMU:** the kernel/userspace split is enforced by convention and
  syscall-boundary pointer validation, and apps declare the capabilities they
  use as a permission bitmask the loader checks at load time.
