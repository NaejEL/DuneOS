# DuneOS

**A tiny operating system for ESP32-S3 handhelds that loads its apps at runtime — like a Flipper Zero, but POSIX underneath.**

DuneOS is a minimalist OS for ESP32-S3 microcontrollers whose defining trait is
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

## Choose your track

!!! tip "I want to use a DuneOS device"
    Flash a board, copy apps onto it, and drive it from the shell and the
    launcher — no kernel knowledge required.

    - **[What is DuneOS](user/what-is-duneos.md)** — the device, in plain terms
    - **[Flashing a device](user/flashing.md)** — get DuneOS onto a board
    - **[Running apps](user/running-apps.md)** — launch and sideload apps
    - **[The launcher](user/the-launcher.md)** — the on-screen menu, categories, navigation

!!! abstract "I want to build on DuneOS"
    Write an app, add a driver, bring up a board, or port the OS to a new
    architecture.

    - **[Architecture](dev/architecture.md)** — the layer stack, end to end
    - **[Kernel / userspace boundary](dev/kernel-userspace-boundary.md)** — what runs where, and why
    - **[The ABI](dev/abi.md)** — the typed function-pointer table apps call through
    - **[Writing an app](dev/writing-an-app.md)** · **[Adding a driver](dev/adding-a-driver.md)** · **[Adding a board](dev/adding-a-board.md)** · **[Adding an architecture](dev/adding-an-architecture.md)**
    - **[Build and flash](dev/build-and-flash.md)** — the `dbt` workflow in depth

## At a glance

- **Target:** Espressif ESP32-S3 (Xtensa) today — the M5Stack CardPuter and the
  LilyGo T-Embed CC1101. Next up is **ESP32-P4 (RISC-V)** on the Guition
  JC4880P433C touchscreen board; the architecture seams (OSAL, HAL,
  `arch.cmake`) aim further still — the Cortex-M family (STM32, RP2040,
  nRF52, …) and eventually x86_64.
- **Toolchain:** ESP-IDF v6.0.1, CMake, `xtensa-esp32s3-elf-gcc`, and the `dbt`
  Python tool for apps and system images.
- **App format:** ET_REL ELF (relocatable object), ISA-specific, carrying a JSON
  manifest in a dedicated ELF section.
- **ABI:** a versioned function-pointer table (currently v5), not CPU syscalls —
  see [The ABI](dev/abi.md).
- **No MMU:** the kernel/userspace split is enforced by convention and
  syscall-boundary pointer validation, and apps declare the capabilities they
  use as a permission bitmask the loader checks at load time.
