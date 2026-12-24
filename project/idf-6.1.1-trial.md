# ESP-IDF v6.1.1 trial (study, closed)

Date: 2026-12-17. Base: `main` at 19681f79 (v6.0.1). Nothing ran on a board.

## Versions

| | v6.0.1 (current) | v6.1.1 (trial) |
| --- | --- | --- |
| ESP-IDF | v6.0.1 | v6.1.1 (`~/esp/esp-idf-v6.1.1`, tools in `~/.espressif-6.1.1`) |
| xtensa GCC | esp-15.2.0_20251204 | esp-15.2.0_20251204 (same crosstool-NG build, GCC 15.2.0) |
| PicoLibc | 1.8.10 (same toolchain archive) | 1.8.10 (`picolibc.h` `__PICOLIBC_VERSION__`) |
| esptool | - | 5.7.0 (IDF's own venv, Python 3.14) |
| esp_tinyusb / tinyusb | 2.2.0 / 0.19.0~3 | 2.2.0 / 0.19.0~3 (unchanged, no re-solve) |

The toolchain did not change, so no compiler or libc effect separates the two IDFs; the whole delta is in IDF components.

## How dbt was pointed at it (worktree only)

`.duneos_idf` (gitignored, per worktree) holds the new root; the shell exported `IDF_TOOLS_PATH`, `IDF_PATH` and sourced `export.sh` of the new tree, so `toolchain/_esp_idf_env._activation_env` falls back to `os.environ` (no `activate_idf_*.sh` exists for this layout). Nothing global was changed.

## Breakages: 1

| # | file:line | symptom | cause | fix |
| --- | --- | --- | --- | --- |
| 1 | `tools/dbt/toolchain/_esp_idf_env.py:39` `_check_idf_version` | dbt refuses the IDF ("ESP-IDF v6.0.x not found") | dbt accepts only 6.0 (`major == 6 and minor == 0`), by design | accept `minor in (0, 1)` |

No source file of the kernel, HAL, loader, libdune, sdk or apps needed a change. None of the listed 6.1 migration items hits this tree: no `ESP_INTR_FLAG_SHARED` on SPI, no `soc/uart_channel.h`, no gpio/uart deep-sleep wakeup API, no `esp_rom_gpio_*`/`gpio_matrix`, no esp-mqtt (grepped `arch/ kernel/ main/`).

## Results

| Step | Result |
| --- | --- |
| `flash kernel --build-only` m5stack-cardputer | OK, `duneos.bin` 1097808 B (6.0.1 build of the same era: 1063872 B, +3.2%) |
| `flash kernel --build-only` lilygo-t-embed-cc1101 | OK, 1145984 B (6.0.1: 1110832 B, +3.2%) |
| `flash kernel --build-only` kincony-A16 (esp32) | OK |
| `flash kernel --build-only` esp32s3-qemu | OK |
| `buildall` (T-Embed) | 86/87 OK, 1 skipped (jtag_shell, capability, as on main) |
| `system build` + `size` t-embed-full | 68/68 OK; kernel 72% of slot, sysbin 68% |
| `system build` + `size` cardputer-full | 60/60 OK; kernel 69%, sysbin 74% |
| `dbt test` (pytest + host C) | PASSED |

Size deltas compare against a build of `net-n3-02` (9fe356ee, same code to within the merge), not a controlled A/B.

## Component manager

Re-solved without complaint. The only change to `dependencies.lock` is `idf` `6.0.1` -> `6.1.1`; esp_tinyusb 2.2.0 and tinyusb 0.19.0~3 satisfy their `>=5.0` / `>=0.17.0~2` floors unchanged. (kincony/esp32 does not rewrite the lock.)

## New warnings

Zero compiler warnings (`warning:`) in any kernel or app build. Build-system noise that is new or IDF-side only:

- CMake `component_validation.cmake:106`: five "private include directory belongs to component ..." warnings between `esp_wifi` and `wpa_supplicant`. Both components are IDF's; DuneOS cannot fix them.
- CMake CMP0225 author warning for IDF's `bootloader` ExternalProject (host CMake newer than IDF expects).
- Kconfig: "hex literal '0' without '0x' prefix" deprecation notes, BT duplicate rename notes (IDF-side).
- Kconfig: `CONFIG_ESP_SYSTEM_MEMPROT_FEATURE` was replaced with `CONFIG_ESP_SYSTEM_MEMPROT`; the alias still maps, the option resolves to "not set" as intended. `tools/duneos-bspgen.py:2451` still emits the old name; renaming it would be ABI-neutral but would stop working on 6.0.1.
- `ESP_WIFI_CACHE_TX_BUFFER_NUM=8` is "not visible" (depends on SPIRAM_TRY_ALLOCATE_WIFI_LWIP); identical in 6.0.1's Kconfig.

Every `CONFIG_*` of `sdkconfig.defaults` plus `sdkconfig.board` was compared to the resolved `build-<board>/sdkconfig` for both ESP32-S3 boards: every `=y`/value survived; the only absentees are `=n` entries (stored as "is not set") and the invisible option above.

## Not verified (nothing ran)

- Any boot, Wi-Fi, USB (TinyUSB/MTP/MSC), SPI/SD, display or loader behaviour on a board: 6.1 changes that compile fine but act differently (SPI shared-interrupt refusal, FreeRTOS includes no longer leaking through peripheral headers only fail at compile time and did not fire) can only show at run time.
- RAM budget: `dbt system size` reports the RAM budget rows as "not measured"; the +3.2% image growth (+33-35 KB flash) says nothing about internal RAM, which is the tight resource (RAM-02, MEM-01 lessons). A board run reading `_heap_start` / largest free block is the check that matters.
- QEMU smoke run (`--qemu` gate) not executed; the esp32s3-qemu image only built.
- esp32p4 target not built (no esp32p4 board build was requested).
- dbt docs and messages still say "v6.0.x" (`toolchain/_esp_idf_env.py:22,50,55,231,241`, `toolchain/esp_idf.py:36,40`, CLAUDE.md, ADRs); a real bump needs a docs sweep.

## Effort estimate

Trivial for "does it build": one version-gate line. Real adoption is hours of work plus board runs: update the gate/docs, regenerate the lock, run the full "Pending board runs" set on both boards watching RAM headroom and the Wi-Fi/USB paths.

## Follow-up (2026-12-24)

The owner decided on 2026-12-24 to move to v6.1.1: `specs/SPEC-idf-611-01.md` carries the work. The
trial's remark that renaming `CONFIG_ESP_SYSTEM_MEMPROT_FEATURE` would break 6.0.1 was wrong: the
new name exists in both versions.

## SDMMC controller sequences (AC8)

DuneOS keeps no "controller created" flag since the `sdmmc_host_init` wrap went; `sd_sdmmc_host_ensure()` in `kernel/duneos_kernel/src/vfs.c` asks the driver each time and tracks only its own slot (`s_sdmmc_up`). An eject (`sd_card_release()`) only forgets the card: the slot, the controller and the LDO stay up, and `s_sdmmc_up` stays true. The slot is released at the **next bring-up**, by `sd_card_bring_up()`, because a slot that ran a card is rebuilt and not reset; the driver then tries to delete the controller too. Read from `esp_driver_sdmmc/legacy/src/sdmmc_host.c` (6.1.1) and the code, not run on a board (AC22 and AC21 run it):

| Step | SD first | WiFi first |
| --- | --- | --- |
| 1 | mount: `sdmmc_host_init()` creates the controller, `init_slot(0)` | `esp_hosted` `sdmmc_host_init()` creates the controller, slot 1 |
| 2 | WiFi up: `sdmmc_host_init()` answers with the controller it holds, slot 1 added | mount: `sdmmc_host_init()` returns the existing controller (`ESP_ERR_INVALID_STATE` is accepted), `init_slot(0)` |
| 3 | eject: the card is forgotten, nothing is released | the same |
| 4 | mount: `deinit_slot(0)`, and slot 1 keeps the controller; `sdmmc_host_init()` answers with it, `init_slot(0)` | the same |
| 4, WiFi never started | mount: `deinit_slot(0)` deletes the controller and the driver forgets it; `sdmmc_host_init()` creates a new one (a flag kept for ever would have skipped this and found none), `init_slot(0)` | - |

## One `esp_wifi_remote` on the Guition (AC9)

Built on 2026-12-24 with `dbt flash kernel --build-only`, read from `build-guition-jc4880p443c/duneos.map` and `nm duneos.elf`. `esp_hosted` resolves to 2.11.7 and the managed `esp_wifi_remote` to 1.6.5; option (a) of Q3 holds.

| Symbol | Definitions in the image | 6.0.1 | 6.1.1 |
| --- | --- | --- | --- |
| `esp_wifi_init` | 1 (weak, a call to `esp_wifi_remote_init`) | `libespressif__esp_hosted.a(esp_wifi_weak.c.obj)` | the same |
| `esp_wifi_remote_init` | 1 (strong) | `libespressif__esp_hosted.a(esp_hosted_api.c.obj)` | the same |
| `esp_wifi_internal_tx` | 1 (weak) | `libespressif__esp_wifi_remote.a(esp_wifi_remote_net.c.obj)` | `libesp_wifi.a(esp_wifi_remote_net.c.obj)`, ESP-IDF's copy |

The managed component contributes no object. ESP-IDF's `esp_wifi_remote_weak.c` (the "unsupported" stubs) and `esp_wifi_with_remote.c` are compiled and not linked. Resolved buffers, equal to what bspgen emits: `WIFI_RMT_STATIC_RX_BUFFER_NUM=4`, `WIFI_RMT_DYNAMIC_RX_BUFFER_NUM=8`, `WIFI_RMT_DYNAMIC_TX_BUFFER_NUM=8`, `WIFI_RMT_MGMT_SBUF_NUM=8`; `AMPDU_TX`, `AMPDU_RX`, `IRAM_OPT` and `RX_IRAM_OPT` off.

## Build proofs (2026-12-24)

- `dbt flash kernel --build-only` exits 0 for the ten boards of `boards/`, with no compiler warning. Both P4 boards also accept a second build of the same directory. ESP-IDF 6.1.1's own CMake adds one notice kind, about include paths between its `esp_wifi` and `wpa_supplicant` components.
- `dbt buildall` on the CardPuter, T-Embed, Core and Guition: 140, 147, 138 and 134 app images, every SHA-256 equal to the base commit's on 6.0.1. The compiler, assembler and linker files of the two ESP-IDF tool directories are the same (GCC 15.2.0). Going back to 6.0.1 therefore needs only the kernel.
- `dbt qemu` passes its three payloads on `esp32s3-qemu` and `esp32s3-qemu-psram` with the pinned `esp_develop_9.2.2_20260417`.
- `dbt release` completes for `cardputer-release` and `t-embed-release`.
- The `sdkconfig` differences are in `project/idf-6.1.1-kconfig.md`, the RAM figures in `project/net-ram-ledger.md`.

## Where the tree still says 6.0 (AC18)

`git grep -nE "v?6\.0(\.1|\.x)?\b"`, without the numbers that are not a version (`65536.0`, `2.6.0`, `[0.6.0]`, `pyyaml==6.0.3`) and without `specs/`, dated contracts of their own time.

| Files | Why it stays |
| --- | --- |
| `firmware/esp_hosted_slave_c6/{recipe.yaml,dependencies.lock}`, `docs/dev/dbt/overview.md`, ADR 076 | the companion image is still built with 6.0.1 |
| `tools/dbt/tests/test_idf_611_toolchain.py`, `tools/dbt/companion.py`, `docs/dev/dbt/overview.md` | the version gate names what it refuses, or a parameter's form |
| `CHANGELOG.md`, `ROADMAP.md`, `project/roadmap/**`, `project/roadmap-archive.md`, `project/legacy-audit.md`, this file, `project/net-ram-ledger.md`, `project/wifi-blob-inventory.md` | dated records and before/after figures |
| ADR 008, 016, 039, 060, 062, 078 | the decision as it was read on 6.0.1; each has a 6.1.1 addendum |
| `boards/m5stack-*/ram_budget.yaml` | the basis of a dated figure |
| `docs/audit-ble-cost-2026-12.md`, `project/psram-app-exec-study.md`, `docs/dev/psram-app-exec.md`, `docs/dev/usb-msc-shared-spi.md`, `docs/qemu-test-bench.md:362`, `docs/backlog.md` | measurements and source readings with 6.0.1 line numbers |
| `kernel/duneos_kernel/src/osal_freertos.c:660`, `tools/dbt/tests/test_select_error_no_spin.py`, `tools/dbt/tests/test_riscv_float_abi.py`, `tools/dbt/constants.py` | a source reading that names the version it was made on; `task_wdt.c` is unchanged in 6.1.1 |
| `tools/dbt/tests/test_qemu.py` | captured boot logs used as test input |
| `sdkconfig.defaults`, `tests/host/test_console_log.c`, `platform/esp_idf/duneos_hosted/idf_component.yml`, `tests/board/idf-611-*.yaml` | say what changed from 6.0 |
