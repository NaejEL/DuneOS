# ADR 065 — The SDK boundary: a neutral boot core, a per-SDK directory, a dispatching build root

**Status:** Proposed · 2026-12-17 — accepted once the Phase 28.5 board run passes on both boards (AC18).

## Context

Until Phase 28.5 the kernel's boot (the ESP-IDF `main` component) was both the SDK's entry point and the sequence that starts DuneOS: it called ESP-IDF for the reset reason, the boot stack size and the USB-Serial-JTAG console, and the root `CMakeLists.txt` included ESP-IDF's project file directly. `dbt` carried ESP-IDF's install wizard, root discovery and flashing in its generic files. A port to another SDK would have had to edit the boot, the build root and dbt itself.

## Decision

1. **The boot sequence is SDK-neutral.** `kernel/duneos_boot/duneos_boot.c` exposes `void duneos_boot_run(void)` (`duneos/boot.h`). It includes no SDK header and no FreeRTOS header, and it reaches the platform only through `duneos/platform.h`. It is compiled in place by the SDK's entry component, the way `lib/elf` is: the directory has no `CMakeLists.txt`, so ESP-IDF does not see a component there. Order, log text, heap use and stack use are those of the old `main.c`. The stack mark keeps its meaning: `total` is the real task stack.
2. **The platform interface is four functions** (`duneos/platform.h`): `duneos_platform_early_console()` (before the VFS; the USB-Serial-JTAG driver on ESP-IDF), `duneos_platform_reset_cause()` (task watchdog, interrupt watchdog, panic or other), `duneos_platform_boot_stack_bytes()` and `duneos_platform_console_backend()`. The first three are called by the boot core; the last is called by the VFS.
3. **One directory per SDK: `platform/<sdk>/`.** For ESP-IDF it holds `setup.cmake` and `duneos_entry/` (the entry component: `app_main`, the four hooks, the console passthrough). The component is `WHOLE_ARCHIVE`, so the kernel's reference to `duneos_platform_console_backend` resolves without link groups. `main/` is gone.
4. **The console passthrough moved out of `kernel/`.** `vfs/vfs_esp.c` and its `__real_*` declarations are now in `platform/esp_idf/duneos_entry/` (since replaced by `console_dev.c`, ADR 062, last addendum). The core VFS (`vfs/vfs_console.c`) mounts whatever backend the platform returns at `/dev/console`, `/dev/uart`, `/dev/usbserjtag`, `/dev/secondary` and `/dev/cdcacm`; with none, they are unknown `/dev` names. This moves ADR 062's decision 9 residue; it does not replace it.
5. **The root `CMakeLists.txt` dispatches.** It reads the board, takes the `sdk:` line of its `board.yaml` (default `esp-idf`, as dbt's plugin lookup does; dashes become underscores) and includes `platform/<slug>/setup.cmake` before `project()`. The setup file owns the SDK's configuration fragments, component directories and project file. A missing setup file is a configure error naming the expected path. `sdkconfig.defaults` is labelled as ESP-IDF's.
6. **The kernel and loader source lists are neutral** (`kernel/duneos_kernel/sources.cmake`, `kernel/duneos_loader/sources.cmake`). The component files keep only what is ESP-IDF's: `idf_component_register`, the `--wrap` link list and the requirements. The arch modules still append to `DUNEOS_KERNEL_SRCS` and `DUNEOS_KERNEL_REQUIRES` from `sources.cmake`.
7. **The dbt plugin contract is enforced.** `tools/dbt/toolchain/__init__.py` holds `REQUIRED_MEMBERS` (name and parameter names); `check_plugin()` reports a missing or mis-shaped member by name, and the module docstring is generated from the tuple. New members cover what `dbt` used to do itself: `SDK_SLUG`, `TOOLCHAIN_MARKER`, `version`, `write_toolchain_path_marker`, `build_env`, `setup_wizard`, `setup_cmake`, `flash_partition`, `read_kernel_version` and `image_kernel_version`. The ESP-IDF install logic lives in `toolchain/_esp_idf_env.py` (a leading underscore marks a helper, not a plugin); the marker file is still `.duneos_idf`. `setup.py`, `tui.py`, `kernel.py`, `flashimg.py` and `cli.py` name no ESP-IDF tool.
8. **The port inventory follows.** `platform/` is scanned in place of `main/`, the root `CMakeLists.txt` is scanned, and the action `defer-28.5` is renamed `defer-29`.

## Consequences

- A second SDK adds `platform/<sdk>/`, `toolchain/<sdk>.py` and an arch directory, and edits no core file.
- The boot path is deeper by one call frame (`app_main` → `duneos_boot_run`). Host builds and QEMU cannot see stack depth, so the board run is the gate; the boot-stack figures are recorded in the spec and the roadmap.
- The kernel's configuration and compile commands are unchanged on the bench boards (the PR records the `sdkconfig` and source-list diffs against the parent commit). No ABI change.
- `loader.h` still includes `esp_err.h` and `vfs.h` pulls an SDMMC header; the host test stubs them. Neutralising those headers belongs to the first non-ESP-IDF target.

## Alternatives considered

- **A `kernel/duneos_kernel/src/duneos_main.c` inside the kernel component** (the old roadmap sketch). Rejected: the kernel component then compiles the entry's callee while the entry is another component, and every SDK would link the core twice or order link groups, which ESP-IDF does not offer.
- **Keep ESP-IDF's install logic in `setup.py`.** Rejected: `dbt setup` must delegate to the active SDK or a second SDK edits generic files.
