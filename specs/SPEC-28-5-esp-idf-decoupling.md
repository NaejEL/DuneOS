Status: APPROVED (owner, 2026-12-17: defaults, per-SDK directory platform/esp_idf/)
Blocking questions: none
Files scope: main/**, kernel/duneos_boot/**, platform/esp_idf/**, CMakeLists.txt, sdkconfig.defaults, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/*.cmake, kernel/duneos_loader/CMakeLists.txt, kernel/duneos_loader/*.cmake, kernel/duneos_kernel/src/vfs/**, kernel/duneos_kernel/include/duneos/**, kernel/duneos_loader/src/loader.c, tools/dbt/**, tests/host/**, project/port-inventory.md, docs/**, .github/workflows/ci.yml, CLAUDE.md, ROADMAP.md, CHANGELOG.md
Depends on: VFS-NATIVE-01 S5 (merged, #222; its board run passed on 2026-12-17, so the dependency is satisfied and a boot regression found here is attributable to this change). Boot-stack peaks measured in that run: 4468 of 5632 B on the CardPuter and 4456 of 5632 B on the T-Embed.
Delivered when: the board run (AC18) passes on the CardPuter and the T-Embed (LEG-37: the boot path and its stack depth change).

# SPEC — Phase 28.5: ESP-IDF decoupling of the entry point, the build root and dbt

## Context

Phase 28.5 belongs to the Finished Xtensa product milestone (owner decision of 2026-12-17, `ROADMAP.md:1835-1863`). It gates Phase 28 and Phase 29. The ROADMAP's own text for the phase (`ROADMAP.md:2138-2190`, audit dated 2026-05-19) lists five fronts. This spec re-measures each one against origin/main `c9ac1fcb`.

**What `main/main.c` (246 lines) does today, in order.** These sixteen steps are the behaviour this spec keeps:
1. `duneos_meminfo_mark(0)` (`:178`).
2. `klog_capture_rom_output()` (`:182`).
3. `duneos_liveness_guard_start()` (`:184`).
4. USB-Serial-JTAG `console_init()` under `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG` (`:186-188`, body `:43-58`).
5. Raise the peripheral rail under `DUNEOS_BOARD_PWR_EN_PIN`, then wait 50 ms (`:190-196`).
6. `duneos_vfs_init()`; on failure, log and go idle (`:201-205`).
7. The banner (`:207`).
8. `log_previous_reset()` (`:208`, body `:62-80`).
9. The liveness test hook under `CONFIG_DUNEOS_LIVENESS_TEST_HOOK` (`:209-211`).
10. `duneos_loader_init()` (`:213`).
11. `duneos_supervisor_init()`; on failure, go idle (`:215-219`).
12. `duneos_meminfo_mark(1)` (`:223`).
13. `launch_from_init_yaml()`, falling back to `launch_autoboot()` (`:225-229`).
14. `publish_boot_stack_mark()` (`:235`, body `:120-138`).
15. If nothing was launched, log "nothing to run" and go idle (`:237-241`).
16. Return. ESP-IDF then deletes `main_task` (`:243-245`, RAM-03).

There is **no wait step**: since RAM-03 the entry returns. The ROADMAP's `wait_all → kernel_idle` sequence (`ROADMAP.md:2146`) is stale.

**What in `main/main.c` is ESP-IDF or FreeRTOS today.** `port_inventory.scan_text` reports `inc` at 1, 10-14, 16, 17; `api` at 47-49, 65, 76, 166, 168, 169, 215; `rtos` at 122 and 195; `cfg` at 15, 43, 186. The scan misses five more:
- `gpio_set_direction`/`gpio_set_level` (`:193-194`);
- `ESP_RST_*` (`:66-68`, `:76`);
- `ESP_TASK_MAIN_STACK` (`:123`);
- `StackType_t` through `uxTaskGetStackHighWaterMark` (`:122`);
- the `app_main` symbol itself (`:175`).

Two stale types also remain:
- `esp_err_t err = duneos_supervisor_launch(...)` with `!= ESP_OK` and `esp_err_to_name` (`:166-170`);
- `duneos_supervisor_init() != ESP_OK` (`:215`).

Both functions have returned `int`/-errno since OSAL S3 (`supervisor.h:121,125`). This is not a bug (`ESP_OK` is 0), but it must not be carried over. `main/CMakeLists.txt` is an `idf_component_register` with `REQUIRES duneos_kernel duneos_loader esp_driver_usb_serial_jtag` (`:1-8`).

**Why the core cannot simply move into `kernel/duneos_kernel/src/` (the ROADMAP's target).** The boot calls `duneos_loader_init`, `duneos_loader_scan` and `duneos_loader_select`. The kernel never includes `duneos/loader.h`: CLAUDE.md "Circular dependency", `api.c:47`, `supervisor.h:57`. The loader component REQUIRES the kernel (`duneos_loader/CMakeLists.txt` `REQUIRES duneos_kernel heap esp_mm`). Today `main/` depends on both, and so must whatever replaces it.

**Why the entry should not live under `arch/xtensa_esp32s3/entry/` (the ROADMAP's target).** The entry is specific to the SDK, not to the ISA. The ESP32-P4 is RISC-V and stays on ESP-IDF (Phase 28), so an entry under the Xtensa arch would be copied into `arch/riscv32/`.

**The build root.** The root `CMakeLists.txt` (87 lines) mixes generic and ESP-IDF code:
- Generic: it reads `.duneos_board` (`:6-17`, defaulting to `esp32s3-devkitc`) and keeps a board-switch stamp (`:21-35`).
- ESP-IDF: everything from `:37` on.
  - The `sdkconfig.board` check (`:39-46`).
  - `SDKCONFIG_DEFAULTS` (`:51-54`).
  - The `sdkconfig.ble-probe` and `kconfig/sdkconfig.no-psram-exec` overlays, chosen by environment variable (`:59-68`).
  - `IDF_TARGET` from `idf_target.txt` (`:72-79`).
  - `EXTRA_COMPONENT_DIRS` (`:84`).
  - `include($ENV{IDF_PATH}/tools/cmake/project.cmake)` (`:86`).
  - The board-switch message, which names `idf.py fullclean` (`:29-30`).

The port inventory deliberately leaves the root `CMakeLists.txt` and `sdkconfig.defaults` out of its scan, "(Phase 28.5 front 2)" (`project/port-inventory.md:5-7`).

**The kernel and loader build files are ESP-IDF components.** `kernel/duneos_kernel/CMakeLists.txt` builds an SDK-neutral source list (core `:28-75`, arch glob `:153-158`, driver gates after it). It then registers it with `idf_component_register` (`:323`), together with ESP-IDF REQUIRES (`:90-126`) and `--wrap` links (`:353-384`). The loader does the same. A second SDK can only reuse the source list by editing these files.

**The console passthrough.** `kernel/duneos_kernel/src/vfs/vfs_esp.c` is the last `esp_vfs` residue (the ESP-IDF console devices). The core VFS mounts it by name at five points (`vfs_posix.c:27-29`, `:44`), inside a lazy build (`:37-48`). That build exists because the first VFS use can come before the entry, for example from ESP-IDF's stdio init. ADR 062 decision 9 hands this residue to Phase 28.5. The port inventory marks it `defer-28.5` (`project/port-inventory.md`, "Network stack" section).

**dbt.** The ROADMAP front-3 counts date from 2026-05-19. Measured now (lines matching `idf|esptool`, case-insensitive / lines of the inventory's `tool` kind):

| File | `idf\|esptool` lines | `tool`-kind lines |
| --- | --- | --- |
| `setup.py` | 79 | 37 |
| `tui.py` | 56 | 24 |
| `flashimg.py` | 21 | 20 |
| `cli.py` | 6 | 5 |
| `kernel.py` | 6 | 0 |

The concrete couplings:
- **tui.py.** The TUI builds and flashes the kernel by running `idf.py` itself (`tui.py:1596-1606`, `_idf_cmd` `:1439`, `_kernel_target` `:1434`). This bypasses `plugin.build_kernel`/`flash_kernel`. It also displays hard-coded "ESP-IDF v6.0.x" labels (`:434`, `:457`, `:1364`, `:1414`).
- **flashimg.py.** It calls esptool directly to write the sysbin (`_find_esptool` `:208`, `:828-858`) and to read back the device's kernel version (`:136-161`).
- **kernel.py.** It writes `.duneos_idf` itself (`kernel.py:100-101`, through `setup._IDF_FILE`, `setup.py:14`).
- **The plugin depends on setup.py.** The ESP-IDF plugin imports `find_idf_root`, `build_idf_env` and `idf_python` from `setup.py` (`esp_idf.py:33,197,368,509`), and so do `tui.py:32,1427` and `libclayout.py:151`.
- **The plugin interface is a docstring.** It is listed in `tools/dbt/toolchain/__init__.py:14-26` and nothing enforces it.

**What the port inventory still lists for this phase.**
- `main/CMakeLists.txt` and `main/main.c` are `defer-28.5`.
- `osal_pthread.c` is `defer-28.5`.
- The prose names two more `defer-28.5` items: the console passthrough, and `third_party/lwip`.
- The action `defer-28.5` is defined as "only a non-ESP-IDF port needs it". After this phase that label names Phase 29, not 28.5.
- Rows touched here: `setup.py` (cfg, isa, tool; retarget), `tui.py` (cfg, tool), `flashimg.py` (isa, tool), `kernel.py` (cfg) and `cli.py` (cfg, isa, tool).

**Which boards build.** The CI kernel boards are `esp32s3-devkitc`, `kincony-A16`, `lilygo-t-embed-cc1101` and `m5stack-cardputer`. The QEMU boot boards are `esp32s3-qemu` and `esp32s3-qemu-psram`. `esp32c3-devkitc` and `esp32p4-devkitm` are excluded ("arch/riscv32/arch.cmake absent", `ci_matrix.discover()`). So ROADMAP front 5's "5 current boards incl. C3 and P4" cannot be the gate.

No tracked board has `console: usb_jtag` or `usb.mode: jtag` (`duneos-bspgen.py:1236-1246`). `console_init` is therefore compiled on no CI board today.

**LEG-37.** `main_task` runs the whole boot. Both bench boards declare `main_task_stack: 5120`, so the real stack is 5632 B. The floor is 844 B free (`tools/dbt/tests/test_main_task_stack_floor.py:14`); `WORST_PEAK` there is 4388 (M) and 4392 (T), from 2026-12-13. ROADMAP §6 cites 4404 (M) and 4472 (T) as the S5 references. The figures given for this spec, 4468 (M) and 4456 (T), are not recorded in the tree. With a 4468 B peak the CardPuter has 1164 B free, 320 B above the floor. Every extra frame on the deepest path (the init.yaml launch) costs some of that margin.

## Scope

1. **A neutral boot core.** One SDK-neutral C17 source holds the sixteen steps above, in the same order and with the same log lines. It exposes one entry function for the SDK entry to call.
2. **A platform interface.** The core gets everything SDK-specific through one small declared interface:
   - an early-console hook, at step 4's position;
   - the previous reset cause, as one of task watchdog / interrupt watchdog / panic / other (step 8);
   - the boot task's real stack size in bytes (step 14);
   - the console VFS backend, under Q3.
3. **An ESP-IDF entry.**
   - It defines `app_main`, which calls the core and returns.
   - It implements the platform interface: USB-Serial-JTAG console init, `esp_reset_reason()` mapping, `ESP_TASK_MAIN_STACK`.
   - It carries its own ESP-IDF component registration. `main/` is removed.
4. **Root CMake dispatch.**
   - The root `CMakeLists.txt` keeps the generic part: the board choice and the board-switch stamp.
   - It reads the board's `sdk:` and includes that SDK's setup file. A missing file fails with a message that names the expected path.
   - Everything ESP-IDF-specific (`:37-86`) moves into the ESP-IDF setup file.
   - `sdkconfig.defaults` stays at the root and gains a header saying it is the ESP-IDF Kconfig fragment.
5. **Neutral kernel and loader source lists (Q4).** Each component's source list is enumerated in an SDK-neutral CMake file. The ESP-IDF component files include it, so the list of compiled sources is identical.
6. **The console passthrough (Q3).** `vfs_esp.c` leaves `kernel/` and joins the ESP-IDF directory. The core VFS mounts whatever console backend the platform provides, with no change in behaviour.
7. **dbt delegation.**
   - The plugin interface becomes one enforced list. The ROADMAP's front-4 members are `SDK_SLUG`, `version()`, `setup_wizard()`, `build_env()`, `write_toolchain_path_marker()`, `flash_partition()` and `setup_cmake()`. Any extra member that flashimg's read-back needs joins the same list.
   - `setup.py`, `tui.py`, `flashimg.py`, `kernel.py` and `cli.py` reach ESP-IDF, esptool and `idf.py` only through the plugin.
   - The ESP-IDF install-wizard logic moves into the ESP-IDF plugin, or a helper module beside it.
8. **Gates and inventory.**
   - New tests (AC1, AC4, AC7, AC9-AC11, AC13).
   - The tests that read `main/` are retargeted.
   - `project/port-inventory.md` and `port_inventory.py` follow the new layout and the Q9 vocabulary.
9. **Docs.** A new ADR 065, addenda to ADR 050 and ADR 062, the dev wiki, CLAUDE.md, ROADMAP.md and CHANGELOG.md.

### Decided (from the code and the ROADMAP, not up for review here)

- **Behaviour.** Boot order, log text (except AC17's one line), heap and stack use, and every board's Kconfig stay as they are. This is a move, not a redesign.
- **ABI.** No exported symbol or struct changes. `DUNEOS_ABI_VERSION` stays as it is.
- **The neutral core keeps the real stack total.** Its stack mark keeps today's meaning: `total` is the real task stack (`ESP_TASK_MAIN_STACK` on ESP-IDF), not the Kconfig value (`main.c:113-119`).
- **On success the core returns; on failure it never does.** What a return means belongs to each SDK's entry: on ESP-IDF, `main_task` is deleted. The failure paths idle forever, as today.
- **`.duneos_idf` keeps its name and lookup order** (Q8). The toolchain-root discovery order stays: marker file, `IDF_PATH`, `idf.py` on PATH, known install paths.
- **Raw `idf.py` and the VS Code extension keep working from the repo root**, under the same Full Clean rule CLAUDE.md states.

## Acceptance criteria

- [ ] **AC1 — The boot core is SDK-neutral.** A pytest (for example `tools/dbt/tests/test_boot_core_is_sdk_neutral.py`) reads the core boot source from the git index and checks four things:
  - (a) Every `#include` names a `duneos/*.h` header, `board_config.h`, or a standard C/POSIX header from a fixed allowlist in the test.
  - (b) `port_inventory.scan_text` returns an empty result for it.
  - (c) It contains none of these identifiers: `\besp_\w+`, `\bESP_\w+`, `\bgpio_set_\w+`, `\b(x|v|ux|pv)Task\w*`, `\bpd[A-Z]\w*`, `StackType_t`, `CONFIG_ESP\w*`, `CONFIG_IDF\w*`, `app_main`.
  - (d) A negative case is refused: the same file with `#include "esp_system.h"`, and again with a `vTaskDelay(` line.
- [ ] **AC2 — One `app_main`.**
  - Under `kernel/`, `arch/`, `lib/` and `libdune/`, no file defines a function named `app_main` (a pytest on the index).
  - Exactly one file of the ESP-IDF directory defines it. Its body calls the core's entry function and none of `duneos_vfs_init`, `duneos_loader_init`, `duneos_loader_scan`, `duneos_supervisor_init`, `duneos_supervisor_launch`, `duneos_init_load` or `duneos_init_run`.
- [ ] **AC3 — `main/` is gone.**
  - `git ls-files main/` is empty.
  - The ESP-IDF entry component's REQUIRES contain `duneos_kernel`, `duneos_loader` and `esp_driver_usb_serial_jtag`, each with a consumer comment that `tools/dbt/tests/test_cmake_requires.py` resolves. That test passes with its `main/` special case retargeted.
- [ ] **AC4 — Host build with a fake SDK.** `tests/host/test_boot_core.c` is in `TESTS` in `tests/host/Makefile`. It compiles the **unmodified** core boot source with `-std=c17 -Wall -Wextra -Werror`, without `ESP_PLATFORM`, against a fake platform and fake kernel/loader functions, and checks eight cases:
  - (a) **Nominal.** With init.yaml present, the recorded call order equals steps 1-16 of the Context. The function returns and never enters idle.
  - (b) **VFS failure.** `duneos_vfs_init` returns `-EIO`: "VFS init failed" is logged, idle is entered, and `duneos_loader_init` is never called.
  - (c) **Supervisor failure.** `duneos_supervisor_init` returns `-ENOMEM`: idle is entered, and `duneos_meminfo_mark(1)` is never called.
  - (d) **Autoboot fallback.** `duneos_init_load` returns `-ENOENT`: the autoboot path runs scan, select, then launch.
  - (e) **Failed autoboot launch.** The launch returns `-ENOENT`: the stack mark is still published, then "nothing to run" is logged and idle is entered.
  - (f) **Stack mark.** With a fake total of 5632 and a fake high-water of 1164, the published record is `{total 5632, peak 4468}`. With a high-water above the total, the peak is 0.
  - (g) **Reset causes.** Each of the four causes produces today's `klog_w` text (`main.c:74-79`). A pending liveness section takes precedence, and the task-watchdog report line is used only for the task-watchdog cause.
  - (h) **No stray writes.** The test writes nothing outside its own temporary directory.

  `make -C tests/host test` passes.
- [ ] **AC5 — Kernel builds and boots.**
  - `python3 tools/dbt.py flash kernel --build-only` passes with no new warning on `esp32s3-devkitc`, `kincony-A16`, `lilygo-t-embed-cc1101` and `m5stack-cardputer` (the CI kernel job, matrix from `ci_matrix.discover()`).
  - The CI QEMU job (`dbt qemu`) boots `esp32s3-qemu` and `esp32s3-qemu-psram` and passes unchanged. These are `console: uart` boards, so the moved console passthrough is exercised.
- [ ] **AC6 — No configuration or source drift.** For `m5stack-cardputer` and `lilygo-t-embed-cc1101`, the PR records three things against the parent commit:
  - `diff` of `build-<board>/sdkconfig` is empty.
  - The sorted list of compiled sources in `build-<board>/compile_commands.json` differs only by the removal of `main/main.c` and `vfs_esp.c`'s old path, and by the files this spec adds or moves.
  - The same `sdkconfig` diff is empty for `flash kernel --build-only --no-psram-exec`, on the board that declares `psram_app_exec: true`.

  A third party can reproduce all three by building both commits.
- [ ] **AC7 — Root CMake dispatch.**
  - (a) `port_inventory.EXTRA_FILES` includes the root `CMakeLists.txt`. Its scan reports no `cfg` and no `tool` kind. An `isa` hit is allowed only for the default board name (Q12).
  - (b) A pytest builds a temporary tree containing the git-index copy of the root `CMakeLists.txt`, a `boards/fake/board.yaml` with `sdk: fake-sdk`, and a fake setup file that only records that it was included. A CMake configure includes the fake file.
  - (c) With `sdk: nosuch`, the configure fails with a message naming the expected setup-file path.
  - (d) A board with no `sdk:` field resolves to `esp-idf`, as `toolchain.get_board_plugin()` does.

  Where `cmake` is absent, the test reports "could not run" under the `dbt test` rule; it does not pass silently.
- [ ] **AC8 — `sdkconfig.defaults` is labelled.** Its first comment block states that it is the ESP-IDF Kconfig fragment, consumed only for `sdk: esp-idf` boards. The two overlays are applied by the ESP-IDF setup file, not by the root (AC7a holds).
- [ ] **AC9 — Plugin contract.**
  - `tools/dbt/toolchain/__init__.py` defines one tuple of required plugin members: the existing ones (`SDK`, `ARCH`, `find_toolchain_root`, `find_compiler`, `cflags`, `ldflags`, `linker_script`, `build_kernel`, `flash_kernel`, `monitor`, `run_qemu`) plus those listed in Scope 7. Its docstring is generated from, or checked against, that tuple.
  - A pytest imports every plugin module in `tools/dbt/toolchain/` and checks that each member exists, that callables have the documented parameter names, and that `esp_idf.setup_cmake()` returns a tracked path equal to the one the root CMake includes for `sdk: esp-idf`.
  - A fake plugin lacking `flash_partition` is reported by that name.
- [ ] **AC10 — No ESP-IDF tool names in the five dbt files.** `dbt port-inventory` reports no `tool` kind for `tools/dbt/setup.py`, `tui.py`, `flashimg.py`, `kernel.py` or `cli.py`. A pytest on the index finds no case-insensitive `idf` in `setup.py`, `tui.py` or `kernel.py`.
- [ ] **AC11 — dbt delegates, checked by behaviour.** Pytests enter through `dbt.cli.main()` with `PYTHONPATH=tools` (never the `tools/dbt.py` CLI), a fake plugin monkeypatched into `get_board_plugin`, and a temporary root. They check four things:
  - (a) `system flash` calls `plugin.flash_partition` once, with the built image, the offset read from that board's `partitions.csv`, the partition name and the port. Its kernel-version read-back goes through the plugin. No subprocess naming esptool is started.
  - (b) `flash kernel --build-only` with no marker file calls `write_toolchain_path_marker` once, with the root found.
  - (c) `setup` calls `setup_wizard`.
  - (d) The TUI's kernel build and flash actions call `plugin.build_kernel` and `plugin.flash_kernel`.
- [ ] **AC12 — ESP-IDF behaviour kept in dbt.**
  - A pytest checks the ESP-IDF plugin's root discovery order (marker, `IDF_PATH`, PATH, known locations) and that its marker file is `.duneos_idf`.
  - `python3 tools/dbt.py test` is green, including the existing suites for the plugin, flashimg, kernel and setup.
- [ ] **AC13 — Console passthrough out of `kernel/`.**
  - No file under `kernel/` defines the console passthrough backend or names `__real__open_r`.
  - `tools/dbt/tests/test_esp_vfs_allowlist.py` allows the new path only, and its `SCAN_ROOTS` include the ESP-IDF directory (the same for `test_lwip_confinement.py`).
  - A host test shows that the core VFS mounts the platform's console backend at `/dev/console`, `/dev/uart`, `/dev/usbserjtag`, `/dev/secondary` and `/dev/cdcacm`. With no platform backend, opening `/dev/console` fails as any unknown `/dev` name does.
- [ ] **AC14 — Port inventory follows.** `dbt port-inventory --check` and `tools/dbt/tests/test_port_inventory.py` pass, and:
  - `ROOTS` includes the ESP-IDF directory, and the root `CMakeLists.txt` is scanned.
  - No `main/` row and no row with action `defer-28.5` remains (vocabulary per Q9, with the test's vocabulary checks updated).
  - The header no longer excludes the root `CMakeLists.txt`.
  - The "Network stack" prose names the console passthrough's new place.
- [ ] **AC15 — Existing gates retargeted, not dropped.**
  - `tools/dbt/tests/test_ram02_static_ram.py`'s main-file checks read the core boot source and pass: no static app list, the autoboot list comes from the heap, and it is freed on every return.
  - `test_builder_source_prefix.py` no longer names `main/main.c`.
  - CI's pytest count floor in `.github/workflows/ci.yml` is raised by the number of tests added, with the usual comment line.
- [ ] **AC16 — ABI unchanged.** `git diff <parent> -- kernel/duneos_kernel/include/duneos/abi.h kernel/duneos_kernel/include/duneos/api.h kernel/duneos_kernel/include/duneos/libdune.h kernel/duneos_kernel/src/symbols.c` is empty.
- [ ] **AC17 — Log lines kept.** AC4's host test asserts the exact text of today's boot lines:
  - the banner;
  - "VFS init failed — see the error above; kernel idle";
  - "supervisor init failed";
  - "no init.yaml — using autoboot fallback";
  - "init.yaml load error: …";
  - "autoboot: launching …";
  - "no apps found in /bin, /sd/bin or /sd/apps";
  - "nothing to run";
  - the "previous reset" lines.

  One line changes: "launch failed: %s" now prints `strerror(-rc)`, not `esp_err_to_name`. The CHANGELOG says so.
- [x] **AC18 — Board run (LEG-37).** Passed 2026-12-17 (boots by flash and `reboot`; a cold boot by power cut needs the owner): peaks M 4500/4452/4420, T 4488/4552/4504 of 5632. Build the release profile of each board from the branch, then flash the kernel and sysbin on the CardPuter and on the T-Embed. Do three cold boots per board. Each boot must:
  - (a) reach the launcher;
  - (b) show, in `free`, a boot-stack free figure ≥ 844 B. All six peaks are recorded in this spec and in ROADMAP §6. `WORST_PEAK` in `test_main_task_stack_floor.py` is raised to the worst one if it is higher;
  - (c) on the T-Embed, mount `/sd` at the first boot (the power rail), with `ls /sd` listing the card;
  - (d) answer `usb_shell` over CDC, and show in `klog` the banner with the branch's version and ABI, with no "previous reset" line after a cold boot or after `reboot`;
  - (e) show no stack-canary, end-of-stack-watchpoint or watchdog report in `klog`.
- [ ] **AC19 — Docs in the same change, no internal IDs in `docs/`.**
  - **ADRs.** A new `docs/adr/064-…` records the SDK boundary: the neutral boot core, the platform interface, the per-SDK directory, root dispatch and the enforced plugin contract. ADR 050 gets an addendum (`main.c` no longer on raw FreeRTOS, `:34`). ADR 062 gets an addendum to decision 9 (the console residue moved, not replaced, under Q3).
  - **Wiki.** `docs/dev/kernel-internals.md` (boot section, `:21`, `:36`, `:54`, `:258`, `:300`) and `docs/dev/adding-an-architecture.md` are updated, plus a section on adding an SDK. `tools/dbt/tests/test_wiki_is_product_docs.py` passes.
  - **CLAUDE.md.** Repository Structure (`main/`), step 5 of "Adding a new target architecture" (the plugin's members), the Phase 28.5 row, the ADR count (64 to 65) and "first call in `main.c`" are updated.
  - **ROADMAP.md.** Phase 28.5 boxes; front 1's sequence and paths; front 5's board list (C3 and P4 do not build); `:1743` per Q10.
  - **CHANGELOG.md.**
  - `git grep -n "main/main.c"` returns no hit outside `CHANGELOG.md`, `specs/` and `project/legacy-audit.md`.

## Out of scope

- A second SDK plugin (`pico_sdk.py`, Zephyr, NuttX) or any `arch/arm_cortex_m/`.
- `dbt sim` and wiring `osal_pthread.c` into a kernel target, unless Q10 says otherwise; a kernel libc from `third_party/picolibc` (ADR 063 stage E); vendoring lwIP (ADR 013 addendum). All three belong to the first non-ESP-IDF target.
- The loader `duneos_arch_ops_t` and exception-handler extractions (Phase 28), and the `arch/riscv32/` port.
- Moving the ESP-IDF-specific files that sit under `arch/xtensa_esp32s3/hal/` (`hal_lwip_glue.c`, `lwip_start_idf.c`, the ESP-IDF driver HALs). These are Phase 28 `port` rows.
- Removing ESP-IDF from the other core files (`klog.c`, `liveness_guard.c`, `vfs.c` SD bring-up, USB drivers, `api.h`'s `esp_restart` member). They keep their inventory rows.
- Making the ESP-specific dbt modules plugin-driven: `qemu.py`, `serial_ports.py`, `board_reset.py`, `capabilities.py`, `sdkconfig_check.py`, `system.py`, `release.py`, `libclayout.py`. The only exception is an import the move forces, such as `libclayout.py:151`.
- Replacing the console VFS drivers with a native backend (Q3 b).
- Any ABI change, bspgen-generated file, `board.yaml` value or `main_task_stack` value. If AC18 measures the floor broken, that is a separate STACK change.

## Risks

- **LEG-37.** The `app_main` → core call adds at least one frame (Xtensa windowed ABI, a few tens of bytes) on the deepest path, and so do any hooks called from it. On the CardPuter the stated margin over the floor is 320 B. Host builds and QEMU cannot see this. AC18 is the only gate.
- **Ordering of the console backend.** The first VFS use can come before `app_main`, from ESP-IDF's stdio init (hence the lazy build in `vfs_posix.c:37-48`). A console backend that becomes available only when the entry runs would leave the console points unmounted. AC5's QEMU boot (`console: uart`) is the gate.
- **CMake.**
  - The root must keep a literal `project()` call and `cmake_minimum_required`. Otherwise CMake injects an implicit `project()` before ESP-IDF's toolchain is set.
  - ESP-IDF's `project.cmake` must still be included before that call.
  - The included neutral source-list files run in ESP-IDF's script-mode requirements phase, where `CONFIG_*` is empty. They must use `CMAKE_CURRENT_LIST_DIR`, not `CMAKE_SOURCE_DIR` (CLAUDE.md lessons).
- **ESP-IDF component discovery.** The entry component must be discovered (`EXTRA_COMPONENT_DIRS`), and `app_main` must reach the link. Dropping the special `main` component (which implicitly REQUIRES everything) could drop a dependency that only `main` pulled in. AC6's source-list diff and AC5 catch this.
- **The power rail on the T-Embed (Q7).** `duneos_hal_gpio_set_dir` goes through `gpio_config` (pulls cleared) where today's code uses `gpio_set_direction`. The SD mount at first boot (AC18 c) is the check.
- **A compiled-nowhere path.** The USB-Serial-JTAG console init is built by no tracked board (Q13), so a compile error in it would go unseen.
- **TUI regressions.** The TUI's kernel actions are thinly tested. AC11 (d) is the floor.
- **Gate hygiene (LEG-38, "Commit before you measure").** The new tests read the git index, must not shell out to `tools/dbt.py`, and must not read gitignored artefacts. Commit before running the gates.
- **A stale stack peak.** The recorded `WORST_PEAK` may already be below reality (4388 recorded against a measured 4468; `WORST_PEAK` now holds the 2026-12-17 peaks, 4468 and 4456). Record the AC18 peaks, not the old ones.

## Open questions

- **Q1 — Where the ESP-IDF entry and its glue live.**
  - (a) `arch/xtensa_esp32s3/entry/`, as the ROADMAP says. It would be copied for the RISC-V ESP32-P4.
  - (b) One directory per SDK, independent of the ISA (`platform/esp_idf/`). It holds the entry component, the setup CMake file and the console passthrough.
  - (c) Keep `main/` as the ESP-IDF entry component, containing only the entry.

  Default: (b). A second SDK then adds `platform/<sdk>/`, and the P4 reuses the ESP-IDF entry unchanged. The directory name is the reviewer's call.
- **Q2 — Where the neutral boot core lives.**
  - (a) A directory with no build file of its own (`kernel/duneos_boot/`), compiled in place by each SDK's entry component, as `lib/elf/` is (ADR 043).
  - (b) Inside the loader component.
  - (c) Inside the kernel, with loader calls through registered pointers.

  Default: (a). It keeps the kernel↛loader rule without adding pointers on the boot path. ESP-IDF does not treat a subdirectory without `CMakeLists.txt` as a component.
- **Q3 — The console passthrough, which ADR 062 decision 9 hands to this phase.**
  - (a) Move it into the ESP-IDF directory; the core mounts what the platform provides.
  - (b) Replace it with a native console backend over the UART and USB-Serial-JTAG HALs.
  - (c) Leave it in `kernel/`.

  Default: (a). It has no effect on behaviour, while (b) changes console behaviour and needs a board run on a `console: uart`/`usb_jtag` board, so it is its own slice.
- **Q4 — The kernel and loader CMake files.**
  - (a) Extract the neutral source enumeration into include-able files, keeping the compiled source list identical.
  - (b) Leave them as they are and record them for Phase 29.

  Default: (a). Without it, a second SDK must edit the core build files, which defeats the phase's goal. AC6 proves the build did not change.
- **Q5 — How the root CMake learns the SDK.**
  - (a) A line match of `sdk:` in `board.yaml`, as `toolchain._read_board_yaml`'s fallback does (missing → `esp-idf`).
  - (b) A new file generated by bspgen.

  Default: (a). It adds no generated artefact, and AC7 (d) ties it to the Python resolution.
- **Q6 — The SDK-specific steps in the middle of the sequence (console at step 4, reset cause at step 8, stack size at step 14).**
  - (a) Hooks the core calls at today's positions.
  - (b) The entry does the console init before calling the core. This changes the order on `usb_jtag` boards: before the ROM-output capture and the meminfo baseline.

  Default: (a). It keeps the order and the meminfo baseline.
- **Q7 — The power-rail step.**
  - (a) The core uses `duneos_hal_gpio_set_dir`/`set_level` and `osal_delay_ms(50)`.
  - (b) A platform hook that keeps `gpio_set_direction`.

  Default: (a). The pin is a board fact and the HAL is portable. AC18 (c) checks the T-Embed.
- **Q8 — The marker file and `SDK_SLUG`.** The ROADMAP's slug `esp_idf` would imply `.duneos_esp_idf`, but `.duneos_idf` exists on every developer machine and is named in CLAUDE.md.

  Default: each plugin declares its own marker file name. ESP-IDF keeps `.duneos_idf`, and `SDK_SLUG` is `esp_idf`, used for directory and module names.
- **Q9 — The inventory action `defer-28.5`, defined as "only a non-ESP-IDF port needs it".**
  - (a) Rename it `defer-29` and re-judge `osal_pthread.c`, the lwIP and kernel-libc prose.
  - (b) Keep the name.

  Default: (a). After this phase the label names the wrong phase.
- **Q10 — `dbt sim`.** `ROADMAP.md:1743` puts wiring `osal_pthread.c` into a real target in 28.5; `:2216` lists `dbt sim` under Phase 29.

  Default: Phase 29. This spec only builds the boot core on the host inside a test (AC4), and `:1743` is amended.
- **Q11 — ESP-specific dbt modules outside the ROADMAP's five files.**

  Default: out of scope, apart from forced imports. Their rows stay `keep` and Phase 29 meets them with a real second SDK.
- **Q12 — The root CMake with no `.duneos_board`.**
  - (a) Keep the `esp32s3-devkitc` default.
  - (b) Fail with a message naming `dbt setup`.

  Default: (a). No behaviour change; the only inventory hit is the board name (`isa`).
- **Q13 — Compiling the USB-Serial-JTAG console path, which no tracked board builds.**
  - (a) The PR records one local `--build-only` of an untracked copy of the CardPuter board with `usb: {mode: jtag}`.
  - (b) Add a CI-only board.

  Default: (a). Today the path is compiled nowhere either, and a CI board widens the matrix for one function.
- **Q14 — The `idf.py` mention in the board-switch FATAL_ERROR text (root `:29-30`).**

  Default: the message moves into the ESP-IDF setup file, and the root keeps a neutral message pointing at `dbt flash kernel`. AC7 (a) holds.
