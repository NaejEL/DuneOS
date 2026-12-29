# SPEC — Land our own NOR flash driver on `main` alone, in one commit

Status: APPROVED (owner, 2026-12-29)
Blocking questions: none
Priority: 3
Decisions: option A. Q1 to Q4, Q6 and Q7 at their default. Q5: the T-Embed run (AC10) belongs to this campaign.
Files scope: `arch/xtensa_esp32s3/hal/{hal_flash.c,hal_flash_idf.c,hal_flash_start.c,hal_flash_check.h,hal_cache.c,ll_flash.h,ll_flash_s3.h}`, `arch/xtensa_esp32/hal/ll_flash_esp32.h`, `arch/xtensa_esp32s3/arch.cmake`, `arch/riscv32/arch.cmake`, `lib/norflash/**`, `kernel/duneos_kernel/CMakeLists.txt`, `tests/host/{Makefile,.gitignore,fake_flash/**,fake_cache/**,nor_sim.h,test_hal_flash.c,test_nor_chip.c,test_hal_cache.c}`, `tests/board/flash-own-*.yaml`, `tools/dbt/tests/test_nor_flash_mutations.py`, `docs/adr/085-hardware-layer-on-ll-headers.md`, `project/hal-ll-ledger.md`, `project/hal-ll-surface.yaml`, `project/port-inventory.md`, `project/roadmap/board-runs-pending.md`, `ROADMAP.md`
Delivered when: the board runs AC7–AC10 passed (Core read-only, Core writing, CardPuter, T-Embed)

## Context

`ROADMAP.md:49` lists "Our own flash driver on the ESP32-S3 and the ESP32" as open. The driver is on `factory/flash-own` (tip 602a1e4dd, 64 commits, 192 behind main, built on the unmerged `factory/s3-own-sched`). Main today reads and writes the flash through ESP-IDF: `arch/xtensa_esp32s3/arch.cmake:30` compiles `hal_flash.c` on `esp_partition` (`:423`), the same file serves the ESP32 and, through `arch/riscv32/arch.cmake:29`, the P4. The measurement kernel wraps ESP-IDF's flash calls itself (`kernel/duneos_kernel/CMakeLists.txt:270-280`, `src/diag/measure.c:266-320`). No `platform/esp_idf/sched/`, no `lib/norflash/`, no `tools/dbt/iramcheck.py` on main. Not a network feature: no `ram_budget.yaml network:` row. Predicted internal RAM: about 600 B of internal heap taken once at the first partition opened (`s_table` + `s_part`, `hal_flash.c:91-139`), none per unit; the image without Espressif's driver gains 12 720 B (branch figure, computed from the image, never measured on a board). `ram-ledger static --check` and `dbt system size` must stay green (AC5).

## What the branch holds

- Flash-only, 27 files: the chip commands `lib/norflash/include/duneos/nor_chip.h` (163 lines, no chip include), the table `lib/norflash/nor_table.c` + `nor_table.h` (MD5-summed table, list of writable partitions), the transports `arch/xtensa_esp32s3/hal/ll_flash.h`, `ll_flash_s3.h`, `arch/xtensa_esp32/hal/ll_flash_esp32.h`, the driver `hal_flash.c` (376 lines), `hal_flash_idf.c` (the old file, renamed), `hal_flash_start.c`, the check builds `hal_flash_check.h`, `hal_cache.c` (`__wrap_esp_cache_msync`, S3), 3 board scripts, 11 host-test files, `test_nor_flash_mutations.py` (29 mutants). Three of the 27 are `platform/esp_idf/sched/esp_partition/*`: built only when `DUNEOS_SCHED=dsched` adds that directory to `EXTRA_COMPONENT_DIRS` (`platform/esp_idf/setup.cmake:134-135` on the branch).
- Shared with the scheduler branch, flash hunks to re-apply by hand: `arch/xtensa_esp32s3/arch.cmake` (source choice `_hal_flash_idf`, `DUNEOS_HAL_FLASH_BACKEND=idf`, measurement kernel kept on IDF; REQUIRES `spi_flash`, `esp_mm`), `arch/riscv32/arch.cmake` (two renames to `hal_flash_idf.c`), `kernel/duneos_kernel/CMakeLists.txt` (wraps `esp_flash_read/write/erase_region`, `esp_cache_msync` on the S3, the five start-up names, `FLASH_READ_ONLY`, `FLASH_COMPARE_IDF`, `FLASH_SCRATCH`, `FLASH_IDF_PARTITIONS`), `tests/host/Makefile` (five binaries), `project/hal-ll-surface.yaml` (LL rows), `project/hal-ll-ledger.md` (three rows, Flash section), ADR 085 addendum, `project/port-inventory.md` (generated).
- Scheduler-only, to drop: everything under `platform/esp_idf/sched/` (freertos adapter, `flash_stop.c`, `esp_partition_duneos.c`, `ledger.yaml`), `arch/*/sched/`, `lib/sched`, ADR 089/092, `kconfig/sdkconfig.{dsched,size}`, `tools/dbt/{iramcheck,rtos_ledger,qemu_shell,kernel}.py`, the conformance flash-kills test (active only under `OSAL_BACKEND_DSCHED_ESP_IDF`, returns true on FreeRTOS), `apps/user/test_fault` deletion, `third_party/tinyusb` pointer, `.knowledge`.

Evidence that the CardPuter images of 27 December were FreeRTOS images: the branch's `build-m5stack-cardputer/build.ninja` (27 Dec 05:49) carries `FLASH_IDF_PARTITIONS=1`, no `FLASH_READ_ONLY`, the five start-up wraps, `--wrap=esp_cache_msync`, and the map holds `hal_flash.c.obj` and `hal_flash_start.c.obj`. The check script's expected text ("driver 0 differ") exists only under `FLASH_COMPARE_IDF`, defined only when `DUNEOS_SCHED` is not `dsched`.

## What the driver needs

| Need | Branch | Main today | Verdict |
| --- | --- | --- | --- |
| Chip commands, writable list, bounded waits, reset of a silent chip | `nor_chip.h` | nothing | take |
| Partition table with sum, overlap and range checks | `nor_table.c` | IDF's `esp_partition` parser | take |
| SPI1 transport, S3 and ESP32, MMU window from the high end | `ll_flash.h`, `ll_flash_s3.h`, `ll_flash_esp32.h` | nothing | take |
| Stop the other core and both caches around a command (`ll_flash.h:35-36`) | macro on `spi_flash_disable_interrupts_caches_and_other_cpu()`; on dsched replaced by `flash_stop.c` | ESP-IDF's own (`esp-idf/components/spi_flash/cache_utils.c:122-182`: `vTaskSuspendAll`, `esp_ipc_call_nonblocking`, `esp_intr_noniram_disable`); its lock is made by `spi_flash_init_lock()` inside `esp_flash_init()` (`esp_flash_spi_init.c:633`), which still runs since only five other names are wrapped | **already in main**; ADR addendum already says "With FreeRTOS the stop is still ESP-IDF's" |
| `esp_partition` for NVS | `esp_partition_duneos.c` (dsched only) | IDF's `esp_partition`: `esp_partition_*` → `esp_flash_*` → wrapped into `hal_flash.c:339-376`; its table read goes through `spi_flash_mmap` (`esp-idf/components/esp_partition/partition.c:134`), which needs `flash_mmap_lock_init()` — that is what `FLASH_IDF_PARTITIONS` keeps in `hal_flash_start.c:39-42` | **already in main**; drop `esp_partition_duneos.c` |
| `esp_cache_msync` on the S3 by address | `hal_cache.c:21` + wrap | IDF's `esp_mm/esp_cache_msync.c`, same answers | take; the wrap covers the whole S3 image, T-Embed PSRAM exec included (`kernel/duneos_loader/src/loader.c:352,359,2001,2008`, `hal_usb_otg.c:121`, `ll_idf.h:128-140`) |
| ESP-IDF's driver not started | `hal_flash_start.c` + five wraps | nothing | take |
| Read-only / compare guards | `hal_flash_check.h` (`/run/flash-check`, `hal_flash.c:123` log line) | nothing | take |
| Backend switch | `DUNEOS_HAL_FLASH_BACKEND=both\|idf` | the `_hal_wifi_idf` / `_hal_chip_idf` convention, recorded in the cache (`arch.cmake:38-48`, `:158-163`) | take; record it like the others (Q3) |
| OSAL used: `osal_critical_*_safe`, `osal_spinlock_t`, `osal_mem_*`, `osal_task_*`, `osal_delay_ms` | — | all on main | already in main |
| Host tests | 5 binaries, fakes, mutation test (reads `kernel/duneos_kernel/src/osal_pthread.c`, on main) | Makefile `TESTS +=` pattern | take; Makefile hunk by hand (main's moved 237 lines) |
| Proof that nothing in flash runs while the caches are off | `tools/dbt/iramcheck.py` (scheduler branch, roots are dsched names, `:18-27`) | absent | to write or to take (Q2) |
| Conformance flash-kills test | dsched only | returns true on FreeRTOS | drop |

## Options

- **A. Flash pieces only, on main's FreeRTOS.** 24 flash-only files + 8 hunks by hand. The stop is ESP-IDF's, `esp_partition` is ESP-IDF's, as in the images the CardPuter ran on the 27th. Cost: a day; no new code. Risk: lowest; every difference from the tested image is a main-side change (see Risks).
- **B. Flash pieces with a slice of the scheduler branch** (`flash_stop.c`, `rtos_flash.h`, the `parked` hunk of `rtos_port.c`, `iramcheck.py`, `linker.lf`, `ledger.yaml`). These need `dsched_xtensa.h`, `dsched_port_ipi`, `rtos_internal.h`, the component named `freertos` and `spi_flash`: it is the adapter, i.e. the scheduler. Cost: a week; risk: an unproven port on every board, and a new stop of our own under a driver whose write on the ESP32 never ran.
- **C. Land the scheduler first (2.1 before 1.6).** Reorders the roadmap and needs the owner's board session first; the flash driver would wait for it.

## Recommendation

A. The ledger row "the stop of the other core around a flash command, on FreeRTOS → our scheduler's `rtos_flash_stop()`" already names it as temporary; it becomes true with 2.1, which will find `esp_partition_duneos.c` and the dsched hunks on `factory/flash-own`.

## Work

1. Branch from main 3ac3f1736. Copy the 24 flash-only files verbatim (the 27 minus `platform/esp_idf/sched/esp_partition/*`).
2. Re-apply by hand, taking main's version of each file: `arch/xtensa_esp32s3/arch.cmake` (`hal_flash_idf.c` for the measurement kernel and `DUNEOS_HAL_FLASH_BACKEND=idf`; `hal_flash.c` + `hal_flash_start.c` + `lib/norflash/nor_table.c` + `hal_cache.c` on the S3 otherwise; REQUIRES `spi_flash`, `esp_mm`; record the backend in the cache as `:158-163` does, with the WARNING); `arch/riscv32/arch.cmake:29,349`; `kernel/duneos_kernel/CMakeLists.txt` after the MEASURE block (wraps and `FLASH_*` defines, the `DUNEOS_SCHED` tests removed: `FLASH_IDF_PARTITIONS` always, `FLASH_COMPARE_IDF` in a read-only build); `tests/host/Makefile`; `tests/host/.gitignore` only if a binary name needs it.
3. Docs, re-applied: ADR 085 addendum (reworded for main: NVS reaches the driver through ESP-IDF's `esp_partition` until our scheduler lands); `project/hal-ll-ledger.md` rows and Flash section; `project/hal-ll-surface.yaml` rows; `project/port-inventory.md` regenerated with `dbt port-inventory`; a row in `project/roadmap/board-runs-pending.md`; `ROADMAP.md:49` ticked only when AC7–AC9 pass.
4. Drop everything scheduler-only listed above, `.knowledge`, the `test_fault` deletion.
5. Host gates, builds (AC2–AC5), then the board campaign in the order of AC7–AC10; one commit, one PR.
6. `factory/flash-own` stays until 2.1 lands (Q7).

## Acceptance criteria

- [x] AC1 — Nothing of the old branches' history is published: `git diff --stat origin/main...HEAD` lists no path under `platform/esp_idf/sched/`, `arch/*/sched/`, `lib/sched/`, `kconfig/`, `tools/dbt/{iramcheck,rtos_ledger,qemu_shell,kernel}.py`; `git diff origin/main...HEAD -- . ':!specs' | grep -c '^+.*dsched'` is 0. The `.knowledge` caches change in the commits, as on every commit of this repository while they are tracked.
- [x] AC2 — `make -C tests/host test` passes and builds `test_nor_chip`, `test_hal_flash`, `test_hal_flash_esp32`, `test_hal_flash_esp32_none`, `test_hal_cache`.
- [x] AC3 — `python3 -m pytest tools/dbt/tests/test_nor_flash_mutations.py` passes: 1 shipped-source test and 29 mutants, each caught.
- [x] AC4 — `python3 tools/dbt.py test` passes (includes `test_hal_ll_surface.py`, `test_port_inventory.py`, `test_hal_ll_confinement.py`, `test_osal_confinement.py`, `test_ram02_static_ram.py`); `python3 tools/dbt.py test --qemu` boots.
- [x] AC5 — `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for `m5stack-cardputer`, `m5stack-core`, `lilygo-t-embed-cc1101`, `guition-jc4880p443c`; in each Xtensa image `nm` shows `__wrap_esp_flash_init_main` (from `hal_flash_start.c.obj`) and `__wrap_esp_flash_read` (from `hal_flash.c.obj`), `esp_cache_msync` wrapped on the S3 only, no `hal_flash_idf.c.obj`; the P4 image has `hal_flash_idf.c.obj`; a `DUNEOS_HAL_FLASH_BACKEND=idf` image still links with `hal_flash_idf.c.obj`, and a measure build still configures with it (that kernel does not link on main, for a reason outside this change: `measure.c` calls `open_memstream`); `ram-ledger static --check` and `dbt system size` green.
- [x] AC6 — Build proof of a check image: with `DUNEOS_FLASH_READ_ONLY=1` the configure prints the `DUNEOS_FLASH_READ_ONLY` WARNING and the image's boot log contains `this kernel never writes to the flash (read-only build)` before any service starts.
- [x] AC7 — M5Stack Core, read-only image (fresh build dir): `python3 tools/dbt.py shell script tests/board/flash-own-check-esp32.yaml --port <port>` passes (every partition "driver 0 differ; 0 reads failed", `window on 'sysbin'` right on both cores) and the verdict has the "a read of ... by our commands ... on N lines" line (the fast read of e2dd8b7ac ran; N and the "reads on 4 lines are wrong" line, if any, are reported to the owner).
- [x] AC8 — M5Stack Core, normal kernel: `tests/board/flash-own-write.yaml` passes (first write with our driver on an ESP32), then 3 cold boots with `/data` intact and no klog alert.
- [x] AC9 — CardPuter, normal kernel (Espressif's driver out of the image): `flash-own-write.yaml` passes, 3 cold boots, `/data` intact, no klog alert; `free` largest block not lower than main's.
- [x] AC10 — T-Embed (system image `t-embed-full`): `flash-own-check.yaml` with a read-only image, then `flash-own-write.yaml` with the normal kernel, 3 cold boots, `/data` intact, no klog alert.
- [x] AC12 — A write asked of the driver for a range that leaves its partition is refused before the first byte is written, as ESP-IDF's `esp_partition_write` refuses it; `__wrap_esp_cache_msync` answers ESP-IDF's code for an unaligned range outside the caches. Both have their host test.
- [x] AC11 — Docs as in Work step 3; `ROADMAP.md:49` is `[x]` only once AC7–AC9 passed.

## Open questions for the owner

- Q1 — Should `esp_partition_duneos.c` land now, unbuilt, or stay on `factory/flash-own` for 2.1?
  Default: stays on the branch; nothing on main builds it.
- Q2 — Does the IRAM check of the linked image (`tools/dbt/iramcheck.py`, a scheduler-branch tool with dsched roots) come with this landing or with 2.1?
  Default: with 2.1, then pointed at our flash path; on FreeRTOS the stop is ESP-IDF's, whose path ESP-IDF keeps in IRAM.
- Q3 — Record `DUNEOS_HAL_FLASH_BACKEND` and `DUNEOS_FLASH_READ_ONLY` in the CMake cache with a WARNING, as `arch.cmake:38-48` and `:158-163` do for the WiFi and chip backends; and do check builds get their own build directory through a new `dbt` flag?
  Default: recorded and warned like the others; no new `dbt` flag (the first runs use a build directory deleted first, and AC6's boot line is the proof).
- Q4 — On the plain ESP32, is our driver the default from this landing (as the branch has it), or does `esp32` stay on `idf` until AC8 passes?
  Default: as the branch, ours on both chips; the first Core image flashed is read-only.
- Q5 — The T-Embed run (AC10): in this campaign or a later session?
  Default: later, with the owner; not required for the merge.
- Q6 — Is rewording the ADR 085 addendum for main (ESP-IDF's `esp_partition` stays until 2.1) acceptable without a new ADR?
  Default: yes.
- Q7 — Is `factory/flash-own` deleted after the landing?
  Default: kept until 2.1 lands; it holds what Q1 keeps.

## Risks

- **The image differs from the ones of 27 December.** Main moved 192 commits (hosted WiFi, lwIP glue, Linux names, SPI, SD, Ethernet); the scheduler branch's non-dsched changes are absent (main's TWDT record, no boot guard, no fault record); on the Core the write never ran and the fast read never ran; the T-Embed never ran. Hence the order Core read-only → Core normal → CardPuter → T-Embed. A board left silent is recovered by the owner: G0 held at power on for the CardPuter, download mode over USB for the T-Embed.
- **T-Embed PSRAM.** The `esp_cache_msync` wrap replaces IDF's for the loader's exec-pool flushes (`loader.c:352-359,2001-2008`) on a PSRAM board; never exercised.
- **ESP32 window.** 4 MiB data window for the whole image; the rest by commands; MMU entries taken from the high end while ESP-IDF's mmap fills from the low end; `FLASH_IDF_PARTITIONS` lost by mistake means NVS panics at boot (no mmap lock).
- **A stale configure.** Env-var builds share a build directory: a read-only build believed normal, or the reverse. AC6 and Q3.
- **Boot-path stack**: `table_read` runs once under the root mount on main's 3584 B stack; the read chain loses `esp_partition_read` (shallower), but the Core's `BootStackPeak` must not rise (AC8 log).
- **IRAM.** `LL_FLASH_IRAM` functions add IRAM text on both Xtensa chips; the Core's `_iram_end` is tight.
- **12 720 B** is a computed figure, not a measurement; AC9's `free` is the first one.
- **No IRAM proof on main** (Q2): our IRAM functions rely on `flatten`/`noinline` by construction only.

Could not determine: where the Core's read-only image of 27 December was built; whether the CardPuter "QIO write" run used the normal image; the IRAM cost per chip.
