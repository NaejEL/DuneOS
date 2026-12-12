# DuneOS

!!! note "Draft"
    This documentation is an early draft prepared ahead of the public launch.
    The landing-page pitch and positioning below are placeholders — the project
    owner will write the final wording. Everything in the **Developer guide** is
    written to be technically accurate against the current tree; the
    **User guide** pages are honest stubs to be expanded.

DuneOS is a minimalist operating system for ESP32-S3 microcontrollers. It is
built on ESP-IDF and FreeRTOS, and its defining feature is that it loads
separately-compiled applications (`.dap` files) from storage **at runtime** —
the same idea as the Flipper Zero's `.fap` apps. Apps are not baked into the
firmware image; the kernel reads them from flash or an SD card and relocates
them into RAM when you launch them.

There is **no MMU** on the ESP32-S3, so DuneOS does not pretend to offer
hardware memory protection. Instead it draws a clear line between a small kernel
and a userspace reached through a stable function-pointer ABI, exposes a POSIX
subset (files, threads, time) through PicoLibc and ESP-IDF's VFS, and describes
each board declaratively in YAML that a generator turns into C.

## Where to go next

- **[Developer guide](dev/architecture.md)** — the architecture, the
  kernel/userspace boundary, the ABI, and step-by-step guides for writing an
  app, adding a driver, bringing up a new board, porting to a new architecture,
  and building and flashing.
- **[User guide](user/what-is-duneos.md)** — flashing a board and running apps.
  These pages are currently stubs.

## At a glance

- **Target:** ESP32-S3 (Xtensa). RISC-V Espressif parts and a non-ESP-IDF port
  are on the roadmap.
- **Toolchain:** ESP-IDF v6.0.1, CMake, `xtensa-esp32s3-elf-gcc`, and the
  `dbt` Python tool for apps and system images.
- **App format:** ET_REL ELF (relocatable object), ISA-specific, carrying a JSON
  manifest in a dedicated ELF section.
- **ABI:** a versioned function-pointer table, not CPU syscalls — see
  [The ABI](dev/abi.md).
