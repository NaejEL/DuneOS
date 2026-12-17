# Adding an architecture

DuneOS is built so that supporting a new CPU architecture (or a new SDK/
toolchain) takes **zero changes to the kernel component's `CMakeLists.txt`**.
The kernel discovers architecture modules by globbing `arch/*/arch.cmake`, and a
new toolchain is a single Python plugin. This page covers the four pieces.

`python3 tools/dbt.py port-inventory` lists every ESP-IDF, FreeRTOS and Xtensa
touchpoint a port must deal with, file by file.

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

`hal_adc.c` must provide `duneos_hal_adc_read_mv()`: the voltage at the pin in
calibrated millivolts (the S3 uses ESP-IDF ADC calibration), `-ENOTSUP` when the
chip has no calibration. The battery driver builds on it and carries no
full-scale constant.

(The tree also carries optional HAL seams used by some boards —
`hal_wifi.h`/`.c` (also the raw 802.11 transmit), `hal_lwip.h` (the lwIP start), `hal_eth.h`, `hal_phy.h`, `hal_i2s.h`, `hal_ir.h`,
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

Drop one file, `tools/dbt/toolchain/<sdk>.py`, exporting the interface defined at
the top of `tools/dbt/toolchain/__init__.py`. The reference implementation is
`tools/dbt/toolchain/esp_idf.py` — read it alongside this section.

### How a board picks its plugin

`get_board_plugin()` in `tools/dbt/toolchain/__init__.py` reads `.duneos_board`,
loads `boards/<board>/board.yaml`, and dispatches on the board's **`sdk:`** field:
`load_plugin("esp-idf")` imports `toolchain/esp_idf.py`, `load_plugin("pico-sdk")`
imports `toolchain/pico_sdk.py`, and so on (the SDK name's `-` becomes `_` for the
module name). A board that names an SDK with no matching plugin file gets a clear
error telling you which file to create. Boards that omit `sdk:`/`arch:` default to
`sdk=esp-idf` with the arch inferred from `cpu:`.

`get_board_plugin()` returns `(plugin, arch, cpu, board_cfg)`, and every build
verb threads those four values into the plugin's functions.

### The plugin interface

A plugin module must export:

| Symbol | Kind | Purpose |
| --- | --- | --- |
| `SDK` | `str` | matched against `board.yaml`'s `sdk:` field |
| `ARCH` | `list[str]` | the ISA strings the plugin builds (e.g. `["xtensa-esp32s3", "riscv32"]`) |
| `find_toolchain_root()` | `-> Path \| None` | locate the SDK install root |
| `find_compiler(arch, cpu)` | `-> dict` | resolve the cross-toolchain binaries: `{cc, ld, objcopy, readelf, nm, ar}` |
| `cflags(board_cfg, tc=None)` | `-> list[str]` | compile flags for an app build |
| `ldflags(board_cfg)` | `-> list[str]` | link flags for the ET_REL app output |
| `linker_script(board_dir)` | `-> Path \| None` | app linker script, or `None` when `-r` needs none |
| `build_kernel(board_dir, build_dir, port, sdkconfig=None)` | `-> int` | build the kernel, returning an exit code |
| `flash_kernel(build_dir, port, baud, reset, sdkconfig=None)` | `-> int` | flash the kernel, returning an exit code; `reset` is the list of esptool global options the resolved port needs (`--before no-reset --after watchdog-reset` on a ROM download port, `[]` otherwise) |
| `monitor(port, build_dir=None, sdkconfig=None)` | `-> None` | open the SDK's serial monitor on the board's own build directory |
| `run_qemu(build_dir, flash_image, timeout_s, consume, …)` | `-> (status, returncode)` | boot the image under an emulator for the QEMU bench ([ADR 039](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/039-qemu-test-bench.md)) |

`find_compiler()` returns a dict of `Path`s so callers can invoke
`readelf`/`nm`/`objcopy` for `dbt info` and for packaging; `cflags()` takes the
toolchain dict so it can, for example, add the toolchain's bundled PicoLibc
include path. `run_qemu()`'s `consume(chunk)` callback is fed every piece of
serial output and returns a stop reason (or `None` to keep going); its status is
one of `complete`, `panic`, `eof`, `timeout`, `unavailable` (emulator not
installed) or `no-sdk` (the SDK itself is missing).

### Toolchain-root discovery

Root discovery follows a fixed order so a plugin works whether or not the SDK's
own environment script has been sourced: a `DUNEOS_<SDK>_ROOT` environment
variable, then a `.duneos_<sdk>` file at the repo root, then known install paths,
then a `PATH` scan. The ESP-IDF plugin delegates to `find_idf_root()` in
`tools/dbt/setup.py`, which additionally pins the required **v6.0.x** and
understands the version-namespaced VSCode-installer layouts.

### RISC-V and ESP32-P4 today

A "new architecture" does not always mean a new plugin. The ESP-IDF plugin
already lists `riscv32` in its `ARCH` and builds the whole ESP32 RISC-V family
(C2/C3/C5/C6/H2 and the dual-core **ESP32-P4**) — it selects the
`riscv32-esp-elf-` toolchain prefix from the board's `cpu:`. So a RISC-V ESP32
board needs only its `board.yaml`, a HAL that compiles for that target, and the
RISC-V reloc path in the loader; no toolchain plugin work. A genuinely new SDK
(a non-Espressif RISC-V or an Arm core) is what calls for a new plugin file.

## Summary

Adding an architecture is: one `arch.cmake` (with the three-way guard), a HAL
implementation, a reloc file, and one `dbt` toolchain plugin. Nothing in the
kernel component's `CMakeLists.txt` changes — it finds your `arch.cmake` by
glob.
