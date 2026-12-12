# Adding an architecture

DuneOS is built so that supporting a new CPU architecture (or a new SDK/
toolchain) takes **zero changes to the kernel component's `CMakeLists.txt`**.
The kernel discovers architecture modules by globbing `arch/*/arch.cmake`, and a
new toolchain is a single Python plugin. This page covers the four pieces.

## 1. The self-selecting `arch.cmake`

Create `arch/<new_arch>/arch.cmake`. It is included automatically by the kernel
build, so it must **return immediately** when the build is for a different
architecture. The guard checks three independent variables because ESP-IDF has
two build phases that expose the target differently:

```cmake
if(NOT CONFIG_IDF_TARGET_ARCH_XTENSA
   AND NOT IDF_TARGET_ARCH STREQUAL "xtensa"
   AND NOT DUNEOS_ARCH STREQUAL "xtensa_esp32s3")
    return()
endif()
```

(That is the real guard from `arch/xtensa_esp32s3/arch.cmake` — adapt the three
values for your architecture.) The three signals matter because:

- `CONFIG_IDF_TARGET_ARCH_XTENSA` comes from `sdkconfig.cmake`, available only
  in the **normal build phase**.
- `IDF_TARGET_ARCH` is the only arch signal during the ESP-IDF **requirements
  phase** (where `sdkconfig.cmake` is not loaded and the `CONFIG_*` vars are
  empty). Omit it from the guard and `DUNEOS_KERNEL_REQUIRES` is never populated
  during requirements resolution, so arch-specific headers go missing at compile
  time.
- `DUNEOS_ARCH` is set by the non-ESP-IDF toolchain plugins (`dbt`).

Once past the guard, `arch.cmake` appends its HAL source files to
`DUNEOS_KERNEL_SRCS` and any SDK dependencies to `DUNEOS_KERNEL_REQUIRES`.

## 2. The HAL surface

Implement the hardware-abstraction layer under `arch/<new_arch>/hal/`. The
public HAL headers live in `kernel/duneos_kernel/include/duneos/` and carry
**no** SDK-specific types — all the ESP-IDF (or other SDK) detail is confined to
the `.c` files. The core HAL surface a new architecture provides is:

- `hal_uart.c`, `hal_gpio.c`, `hal_i2c.c`, `hal_spi.c`, `hal_adc.c`,
  `hal_time.c`

(The tree also carries optional HAL seams used by some boards —
`hal_wifi.h`/`.c`, `hal_eth.h`, `hal_phy.h`, `hal_i2s.h`, `hal_ir.h`,
`hal_encoder.h`, `hal_logic.h` — add the ones your target needs.) The headers
follow the kernel error convention: `int`, `0` on success, `-errno` on failure
([ADR 001](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/001-error-model.md)).

## 3. Relocations

The loader needs to apply the app's relocations for your ISA. Add
`arch/<new_arch>/reloc/loader_reloc_<arch>.c` implementing the RELA `apply()`
function (compare `arch/xtensa_esp32s3/reloc/loader_reloc_xtensa.c` and
`arch/xtensa_esp32s3/reloc/loader_reloc_riscv.c`). ET_REL apps use RELA
relocations; the pure ELF32 reader they share with the loader is in `lib/elf/`
([ADR 043](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/043-shared-pure-units.md)).

## 4. The toolchain plugin

Drop one file, `tools/dbt/toolchain/<sdk>.py`, exporting the interface the
existing `esp_idf.py` plugin defines:

- module-level `SDK` (the SDK name) and `ARCH` (the list of ISA strings it
  builds),
- `cflags()`, `ldflags()`, `find_toolchain_root()`,
- `build_kernel()`, `flash_kernel()`, and a monitor entry point.

Toolchain-root discovery follows a fixed order: a `DUNEOS_<SDK>_ROOT`
environment variable, then a `.duneos_<sdk>` file at the repo root, then known
install paths, then a PATH scan.

## Summary

Adding an architecture is: one `arch.cmake` (with the three-way guard), a HAL
implementation, a reloc file, and one `dbt` toolchain plugin. Nothing in the
kernel component's `CMakeLists.txt` changes — it finds your `arch.cmake` by
glob.
