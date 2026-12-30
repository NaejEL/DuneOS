# Adding an architecture

DuneOS is built so that supporting a new CPU architecture (or a new SDK/
toolchain) takes **zero changes to the kernel component's `CMakeLists.txt`**.
The kernel discovers architecture modules by globbing `arch/*/arch.cmake`, and a
new toolchain is a single Python plugin. This page covers the four pieces and the SDK directory.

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

`hal_spi.c` gives a bus one owner at a time and drives the chip selects itself
(`duneos/hal_spi.h`). With it and `hal_gpio.c`, a card in an SPI slot works: the
card's protocol (`sd_card.c`, `sd_spi.c`, `sd_slot_spi.c`) names no chip.

`hal_adc.c` must provide `duneos_hal_adc_read_mv()`: the voltage at the pin in
calibrated millivolts (the S3 uses ESP-IDF ADC calibration), `-ENOTSUP` when the
chip has no calibration. The battery driver builds on it and carries no
full-scale constant.

(The tree also carries optional HAL seams used by some boards —
`hal_wifi.h`/`.c` (also the raw 802.11 transmit), `hal_lwip.h` (the lwIP start), `hal_eth.h` (with the portable PHY driver of `eth_phy.h` for a MAC that has MDIO), `hal_i2s.h`, `hal_ir.h`,
`hal_encoder.h`, `hal_logic.h` — add the ones your target needs.) The headers
follow the kernel error convention: `int`, `0` on success, `-errno` on failure
([ADR 001](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/001-error-model.md)).

### HAL files written on the vendor's register headers

A HAL file can drive a peripheral through the vendor's low-level register
headers (on Espressif chips, `hal/<x>_ll.h` and `soc/`) instead of the vendor's
driver. The PWM output, `hal_pwm.c`, and the GPIO, `hal_gpio.c`, are written this way. Those headers are not
a stable interface: they change between minor releases of the SDK, and their
functions take no lock. So:

- **One thin layer per SDK** sits under every such file. On ESP-IDF it is
  `arch/xtensa_esp32s3/hal/ll_idf.h`. It refuses to compile on any SDK version
  but the pinned one, and it is the only place that takes what the SDK still
  shares with DuneOS: the clock tree and the pad reservation.
- **What several drivers share has one owner in the image, and it is DuneOS's.**
  `ll_intr.c` hands out the interrupt lines, `ll_gates.c` the clock and reset
  gates, `ll_gdma.c` the DMA channels. The SDK code still linked asks the same
  files: the build sends the SDK's function names to them
  (`DUNEOS_ARCH_LINK_WRAPS`), and a name they do not serve is a link error. Two
  owners would each give the same line or channel away. A new chip family brings
  its own three files, or adds its lines to these.
- **The functions in use are a tracked list**, `project/hal-ll-surface.yaml`,
  with the chips whose header carries each. A change of SDK version re-reads
  exactly those names; `tools/dbt/tests/test_hal_ll_surface.py` keeps the list
  equal to the code.
- **Confinement is a test.** Register headers are included only under
  `arch/*/hal/`, and a file that includes one takes the clock lock, an interrupt
  or a DMA channel only from its owner
  (`tools/dbt/tests/test_hal_ll_confinement.py`).
- **The caller serialises.** The converted file takes no lock of its own; the
  one kernel driver above it holds its own mutex around every call.
- **The GPIO is the exception, because it has many callers.** `hal_gpio.c` takes
  a critical section of its own around every register sequence that has no
  write-one-to-set form (pulls, function select, interrupt type), and the RTC
  pad registers under the SDK's RTC lock. It is also the one owner of the GPIO
  interrupt: its own handler table behind one `ll_intr_alloc` on the GPIO
  source, and the SDK's three GPIO interrupt entry points linked to functions of
  that table, since a second owner of that interrupt would take the line from the
  first without a sound.
- **Pure arithmetic is a header with no SDK include** (`ll_pwm_div.h` for the
  PWM divider), so the host suite checks it against the vendor driver's
  formula.

The decision and what stays on the vendor's drivers are in
[ADR 085](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/085-hardware-layer-on-ll-headers.md).

## 3. Relocations

The loader needs to apply the app's relocations for your ISA. Add
`arch/<new_arch>/reloc/loader_reloc_<arch>.c` implementing the RELA `apply()`
function (compare `arch/xtensa_esp32s3/reloc/loader_reloc_xtensa.c` and
`arch/riscv32/reloc/loader_reloc_riscv.c`, the pure, host-tested arithmetic of the
RISC-V relocations that `loader.c` calls). ET_REL apps use RELA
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
| `SDK_SLUG` | `str` | directory and module name: `platform/<slug>/`, `toolchain/<slug>.py` |
| `TOOLCHAIN_MARKER` | `str` | file name, at the repo root, that saves the toolchain root |
| `version()` | `-> str` | the SDK version, as a label for prompts |
| `write_toolchain_path_marker(root)` | `-> None` | save the root found, where `find_toolchain_root()` looks first |
| `build_env()` | `-> dict` | the environment the SDK's tools run in |
| `setup_wizard(console)` | `-> bool` | the toolchain step of `dbt setup`; true when the SDK was found |
| `setup_cmake()` | `-> Path` | the file the root `CMakeLists.txt` includes for this SDK (`platform/<slug>/setup.cmake`) |
| `flash_partition(image, offset, partition, port, baud, reset)` | `-> int` | write an image at a partition offset (the sysbin) |
| `read_kernel_version(port, baud, app_offset, reset)` | `-> str \| None` | the kernel version on the device |
| `image_kernel_version(image)` | `-> str \| None` | the version recorded in a built kernel image |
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
`tools/dbt/toolchain/_esp_idf_env.py`, which additionally pins the required **v6.1.x** and
understands the version-namespaced installer layouts.

### A platform without an SDK

The RP2350 is built with no SDK under the kernel. A chip like it needs:

- `platform/<sdk>/kernel/`: the start of the cores, the answers to `duneos/platform.h` and `duneos/sys_backend.h`, the
  console, the link script;
- `arch/<chip>/kernel/`: the HAL files and `duneos_posix_heap_start()`, which gives the chip's memory to the heap; `arch/<isa>/`: the scheduler port, the relocations, the fault path;
- a `Platform` for `tools/dbt/toolchain/_kernel_image.py`, which compiles the kernel's own source list
  (`kernel/dsched_kernel.cmake`) with it.

`kernel/duneos_posix` gives what ESP-IDF would: pthreads, clocks, the heap, PicoLibc's system calls
([ADR 090](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/090-duneos-on-the-rp2350.md)).
`tests/qemu/m33/run_kernel.py` boots that kernel and its shell in QEMU.

### RISC-V and ESP32-P4 today

A "new architecture" does not always mean a new plugin. The ESP-IDF plugin
already lists `riscv32` in its `ARCH` and builds the whole ESP32 RISC-V family
(C2/C3/C5/C6/H2 and the dual-core **ESP32-P4**) — it selects the
`riscv32-esp-elf-` toolchain prefix from the board's `cpu:`. So a RISC-V ESP32
board needs only its `board.yaml`. A genuinely new SDK (a non-Espressif RISC-V or
an Arm core) is what calls for a new plugin file.

`arch/riscv32/` is the second architecture module:

- `arch.cmake` carries the three-signal guard. It compiles the HAL files of
  `arch/xtensa_esp32s3/hal/` that call only ESP-IDF peripheral APIs shared by
  every Espressif chip (UART, GPIO, time, flash, I²C, SPI, ADC), because those
  APIs are the same on a RISC-V chip; the directory name is a misnomer a later
  rename will fix. A file that needs a RISC-V register map or an instruction of
  that ISA would live in `arch/riscv32/hal/`; none does yet. `hal_wifi.c` is built
  only for a board that enables the native WiFi driver, which a chip with no
  radio does not.
- `reloc/loader_reloc_riscv.c` applies each relocation type and is covered by
  `tests/host/test_reloc_riscv.c`. `dbt build` refuses an app carrying a type
  outside that set, as the loader would.
- Loaded code runs from the app's data pool. On a chip with a data cache the
  loader writes it back and invalidates the instruction cache before the app
  starts.
- App float ABI = kernel float ABI, checked at build and load. A cpu whose ISA
  string has F and no D is built `-mabi=ilp32f` (apps, libdune, the app libc and
  libgcc alike), every other cpu `-mabi=ilp32`. `dbt build` fails an image whose
  `e_flags` float-ABI bits differ, and the loader refuses it with `-ENOTSUP`, so
  a function that apps call may take or return a `float` by value. A new cpu
  needs no flag: the ABI follows its `RISCV_MARCH` entry.
- The branch relocations (`BRANCH`, `JAL`, `RVC_BRANCH`, `RVC_JUMP`) that
  libgcc members carry are applied by the loader, which refuses a target out of
  range. A task that touches the FPU gets a 132-byte save area carved from the
  bottom of its stack, which the stack recommendation counts.
- Apps are built with `-msmall-data-limit=0`. The loader places only `.text`,
  `.rodata`, `.data` and `.bss`; a global GCC put in `.sdata` or `.sbss` would
  resolve to address 0. A new ISA whose compiler has a small-data section needs
  the same flag, or the loader has to place that section.
- A core without the A extension (the ESP32-C3, `rv32imc`) has no atomic
  instructions, so GCC compiles an atomic read-modify-write into an
  `__atomic_*` call. ESP-IDF implements those calls by masking interrupts, and
  the kernel exports them on such a core only; `dbt build` accepts them only
  for a cpu whose `-march` lacks the A extension.
- Not there yet: containing an app that faults (a fault panics and reboots the
  board) and the `duneos_arch_ops_t` registration.

## Summary

Adding an architecture is: one `arch.cmake` (with the three-way guard), a HAL
implementation, a reloc file, and one `dbt` toolchain plugin. Nothing in the
kernel component's `CMakeLists.txt` changes — it finds your `arch.cmake` by
glob.

## 5. The SDK's own directory

A new SDK also adds `platform/<sdk>/`, and the root `CMakeLists.txt` finds it by the
board's `sdk:` line (dashes become underscores; a board with no `sdk:` uses
`esp-idf`):

- `setup.cmake`: included before `project()`. It sets up everything the SDK needs
  first: its configuration fragments, component directories and project file.
- An entry component that calls `duneos_boot_run()` from the SDK's own entry point
  and implements the four hooks of `duneos/platform.h` (early console, reset
  cause, boot-stack size, console backend). The boot sequence itself,
  `kernel/duneos_boot/duneos_boot.c`, is SDK-neutral and compiled in place by it.

`dbt` refuses a plugin that lacks a member of the interface above, by name, and
the port inventory lists what is left to do in the shared code.
