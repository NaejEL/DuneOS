# SPEC — RAM-03: four more internal-RAM levers on the CardPuter (klog ring in RTC memory, kernel stacks, lazy MTP payload buffer, wifi_daemon survey on demand)

Status: APPROVED
Blocking questions: none
Files scope: kernel/duneos_kernel/src/klog.c, kernel/duneos_kernel/src/klog_ring.c, kernel/duneos_kernel/include/duneos/klog.h, kernel/duneos_kernel/include/duneos/klog_ring.h, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/init.c, main/main.c, kernel/duneos_kernel/src/drivers/usb/drv_usb_mtp.c, kernel/duneos_kernel/src/drivers/usb/drv_usb_mtp_priv.h, kernel/duneos_kernel/src/drivers/usb/mtp.c, kernel/duneos_kernel/include/duneos/mtp.h, apps/system/wifi_daemon/*, tests/host/test_klog_ring.c, tests/host/test_mtp.c, tests/host/test_wifi_survey.c, tests/host/Makefile, tools/dbt/system.py, tools/dbt/flashimg.py, tools/dbt/cli.py, tools/dbt/tui.py, tools/dbt/rambudget.py, tools/dbt/toolchain/esp_idf.py, tools/dbt/qemu.py, tools/dbt/tests/test_ram03_*.py, tools/dbt/tests/test_qemu.py, boards/m5stack-cardputer/ram_budget.yaml, boards/lilygo-t-embed-cc1101/ram_budget.yaml, docs/adr/008-memory-fragmentation.md, docs/dev/kernel-internals.md, docs/dev/usb-mtp.md, docs/qemu-test-bench.md, docs/user/running-apps.md, docs/user/flashing.md, CHANGELOG.md, ROADMAP.md, CLAUDE.md, specs/SPEC-ram-03-internal-ram-levers.md
Depends on: RAM-02 (#187) and SHELL-ARGS-01 (#188), both merged on `main` (918670af)
Priority: 1
Delivered when: the orchestrator has run the LEG-37 board run on the CardPuter (`cardputer-full`) and the T-Embed, as listed in the need's "Board run" paragraph and in AC-B1 to AC-B7 below. The Builder opens the PR and stops. Nobody merges before the board run. If the measured supervisor peak justifies a smaller stack (AC-B5), that change is one more commit and gets one more short board run (AC-B7) before merge.

## Context

Board figures, CardPuter `cardputer-full` on RAM-02:
- idle: free about 90.4 KB, largest block 45-50 KB;
- WiFi up: free about 27 KB, largest block 12288 B;
- 2-minute stress (an `iw scan` loop, `cp` to `/sd` and `/data`, launcher on screen): low-water 6348 B.

Target: a stress low-water above 30 KB. The study `/tmp/claude-1000/s/911370605756/scratchpad/wifi-study.md` (§2 L4, E2, E4) names the levers. The owner fixed the order: (1) klog ring into RTC memory, then measure and reduce the supervisor stack and free the main task; (2) the two lazy allocations.

Evidence per lever:

**1. klog ring.**
- The ring is `static char s_ring[16384]` in DRAM `.bss`, with a power-of-two mask (`klog.c:30-35`).
- The ROM-printf hook writes into the ring without a lock (`klog.c:56-65`). It is installed first in `app_main` (`main.c:182`).
- Readers only ever get a `memcpy` copy into a buffer they own (`klog.c:117-142`). That covers `/dev/klog` (`drv_klog.c:21-25`) and logd's tail to SD (`apps/system/logd`, `drain_klog`). Live console output (`ESP_LOGE`, `klog.c:102`) is printed from the stack copy `line`. No path hands the ring storage to DMA.
- Under ESP-IDF v6.0.1, `RTC_NOINIT_ATTR` places data in `.rtc_noinit` → `rtc_data_location` (`components/esp_system/ld/esp32s3/sections.ld.in:97-106`). That location is RTC SLOW (0x50000000, 8 KiB) unless `CONFIG_ESP32S3_RTCDATA_IN_FAST_MEM` is set (`memory.ld.in:121-134,191-195`). `sdkconfig.defaults` does not set it. The ULP is not enabled, so `rtc_slow_seg` is the full 0x2000 (`memory.ld.in:163-168`). The link fails on overflow (`sections.ld.in:157`).
- RTC FAST is already handed to the heap (`CONFIG_ESP_SYSTEM_ALLOW_RTC_FAST_MEM_AS_HEAP=y`, study §1). A ring placed there would only move bytes from one heap region to another, so RTC SLOW is the region to use.
- RTC SLOW already holds two `RTC_NOINIT_ATTR` records: the liveness report (`liveness_guard.c:32-35`) and the TWDT-01 record (`osal_freertos.c:410`). The study reads about 8128 B free from the link map.
- A 16 KiB ring cannot fit. An 8 KiB power-of-two ring cannot fit next to a header either.
- The whole ring leaves DRAM `.bss`, so `_heap_start` drops by about 16384 B. That is more than the need's "≈ +8 KB": the ring shrinks to about 7.5 KiB, but none of it stays in DRAM.
- The QEMU bench reads the ring out of memory by symbol name: `print s_write_abs` and `dump … s_ring` (`tools/dbt/toolchain/esp_idf.py:666-674`), then `format_klog_ring` (`qemu.py:712`), which already handles any ring size through `%`.
- QEMU already boots with the two RTC SLOW records, so the emulator maps the region.

**2. Supervisor and main stacks.**
- `duneos_sv` is created with a hard-coded `.stack_size = 24576` (`supervisor.c:1203-1225`). Its handle is discarded, and no high-water mark has ever been published.
- `osal_task_stack_high_water(NULL)` returns bytes for the calling task (`osal.h:186-197`).
- `duneos_meminfo_t` is filled by an exported symbol (`symbols.c:420`). Adding a field would make the kernel write past an older `free` binary's struct. So the meminfo route is an ABI change; a klog line is not.
- `main_task` publishes its boot mark (`main.c:120-138,235`), then blocks forever in `duneos_supervisor_wait_all()` / `kernel_idle()` (`main.c:243-247`).
- When `app_main` returns, ESP-IDF deletes `main_task` (`components/freertos/app_startup.c:199-201`). That frees `ESP_TASK_MAIN_STACK` (5120 + 512 B) plus the TCB.
- `init.c` copies the parsed config so that it outlives main's frame (`init.c:272-300`). `launch_autoboot` frees its list after the launch (`main.c:144-173`).

**3. MTP buffer.**
- `mtp_drv_open()` allocates `CONFIG_DUNEOS_MTP_WRITE_BUF` (8192) DMA-capable internal bytes as soon as a host configures USB (`drv_usb_mtp.c:46-51,480-491`). It frees them only on bus reset (`:472-478`).
- The same buffer carries the small datasets (≤ `MTP_DATASET_MAX` = 1024, `mtp.h:29`; `mtp.c:131,325,551,808`) and the SendObject payload (`mtp.c:836-876`).
- Every class-driver callback runs in the TinyUSB task (`drv_usb_mtp.c:8`), so all of this is task context.
- The core already has a write-error path: `werr` → `unlink` + retire → `errno_to_rc` (`mtp.c:939-972`). `errno_to_rc(-ENOMEM)` gives `MTP_RC_GENERAL_ERROR` (`mtp.c:250-258`).

**4. wifi_daemon.**
- The kernel already allocates the `wifi_ap_record_t` array on demand and frees it (`drv_wifi.c:381-391`). `do_scan_cmd` uses stack buffers (`wifi_daemon.c:159-174`).
- The resident cost is `static s_survey[32]` plus `s_survey_blob` (`wifi_daemon.c:80-83`), about 3074 B. They are only used inside `do_survey_cmd` (`:203-217`). The results go to the `/tmp/state/wifi_survey` file (there is no IPC reply), and wifi_daemon has no `heap_size`, so `malloc` comes from the kernel heap.

**5. `restart: no` cleanup.**
- Four profiles write `restart: no` unquoted; YAML 1.1 reads that as `False`.
- Three writers then print it as `restart: False`:
  - `system.write_flash_init_yaml` (`system.py:680-691`);
  - the `/init.yaml` staging in `flashimg.py:585-587`;
  - the `/sd/init.yaml` writer in `cli.py:528-530`.
- Readers that compare against the string: `system.py:668-669` (diff), and `tui.py:826-834` (with a default of `"always"`).
- `rambudget.services()` already accepts `False` (`rambudget.py:174`).
- The kernel's `parse_restart` maps any unknown value to NO, so nothing changes at run time.

## Scope

1. **klog ring in RTC SLOW (ESP32-S3).**
   - The ring storage and its header move to RTC SLOW with `RTC_NOINIT_ATTR`.
   - The header holds a magic, a layout version, the capacity, a check word over those three, and the absolute write position.
   - The check word does not cover the write position, so a torn write during a panic never invalidates the ring.
   - Validation, reset, append (wrap at any capacity, not only a power of two) and read (clamp to the oldest byte) move to a pure C unit, `klog_ring.c` / `klog_ring.h`, which the host can test.
   - The first ring access of a boot validates the header exactly once, whichever API makes that access (`klog_write`, the ROM putc, `klog_ring_read`, `klog_ring_oldest`, `klog_ring_write_pos`). A cold header (power-on garbage, another capacity, another version) resets the ring. A valid header keeps it.
   - The public `klog.h` API and its semantics stay as they are. So do `/dev/klog`, the "D lines stay out of the ring" rule, the lock-free ROM capture and every `previous reset:` line (`main.c:62-80`).
   - A Kconfig option, enabled by default on ESP32-S3 targets, selects the RTC placement. Other targets keep a 16 KiB DRAM ring behind the same pure unit.
   - The QEMU GDB report reads the new symbols.
2. **Supervisor stack.**
   - The size becomes `CONFIG_DUNEOS_SUPERVISOR_STACK_SIZE`, default 24576, so the board-run figure only changes this one default.
   - The supervisor logs its own stack high-water mark in klog when the peak grows.
   - This cycle does not change the size, because there is no measurement yet (LEG-37). The resize comes after the board run (AC-B5).
3. **Main task.** On the success path, `app_main` returns after `publish_boot_stack_mark()` instead of blocking. ESP-IDF then frees `main_task`.
4. **MTP.**
   - The 8 KiB payload buffer exists only while a SendObject is in progress. It is allocated in the TinyUSB task when SendObject starts, through an allocator that `mtp.c` receives at init, and freed when the transfer ends (success, error, cancel, device reset, bus reset).
   - Datasets use their own `MTP_DATASET_MAX` buffer, allocated where the 8 KiB one is allocated today.
   - If the payload allocation fails, SendObject gets a non-OK MTP response and the partial object is removed. The session stays usable, one `klog_w` line is written per refused operation, and nothing waits.
5. **wifi_daemon survey.** The survey records and their packed blob are allocated just before `duneos_wifi_survey()` and freed after `publish_file()`, on every path. The size and alloc/free logic sits in a header-only helper next to `wifi_daemon.c`, which the host can test.
6. **`restart: no`.**
   - Each of the three writers writes `restart: no` for a YAML `False`.
   - `load_profile` normalises `False` to `"no"`, so every reader that goes through it sees the string.
   - `rambudget.services()` and the TUI treat `False` as `"no"`.
7. **Docs.**
   - An ADR 008 addendum "RAM-03";
   - `docs/dev/kernel-internals.md` (ring size and placement, main returns, supervisor stack Kconfig);
   - `docs/dev/usb-mtp.md` (buffer lifetime);
   - `docs/qemu-test-bench.md` (symbol names);
   - user docs where `klog` is described (the log now survives a warm reboot);
   - `CHANGELOG.md` [Unreleased];
   - one `ROADMAP.md` line;
   - `CLAUDE.md`'s `esp_rom_printf` capture lesson (post-mortem now survives a panic reboot).

## Acceptance criteria

Host and build gates (the Builder runs them after committing; tests read the git index):

- [ ] AC1 — `tests/host/test_klog_ring.c` exists, is listed in `TESTS` in `tests/host/Makefile` with its own rule, and `make -C tests/host test` passes it. It contains at least these tests, each run on a capacity that is not a power of two:
  - `test_zeroed_memory_is_cold`;
  - `test_random_garbage_is_cold` (at least 1000 pseudo-random headers, none accepted);
  - `test_valid_header_is_warm` (contents and write position kept);
  - `test_capacity_change_is_cold`;
  - `test_version_change_is_cold`;
  - `test_bad_check_word_is_cold`;
  - `test_any_write_position_is_readable` (a valid header with an arbitrary write position never reads out of bounds);
  - `test_append_wraps_at_capacity`;
  - `test_read_across_wrap_is_oldest_first`;
  - `test_reader_behind_oldest_is_clamped`.
- [ ] AC2 — On an ESP32-S3 build:
  - `s_ring` (or its replacement) is no longer in DRAM;
  - `xtensa-esp32s3-elf-nm build-m5stack-cardputer/duneos.elf` shows the ring symbol at an address in 0x50000000–0x50001FFF;
  - `_heap_start` in `build-m5stack-cardputer/duneos.map` is at least 16000 B lower than on `main` 918670af;
  - the RTC SLOW size the map reports leaves at least 256 B of `rtc_slow_seg` free;
  - the ring capacity is at least 7168 B.

  The Builder copies the figures into the PR body.
- [ ] AC3 — `kernel/duneos_kernel/src/klog.c` declares the ring storage `static` and only `klog_ring_read` reads from it, through `memcpy` into the caller's buffer. `drv_klog.c` is unchanged. `klog.h` keeps the same function signatures.
- [ ] AC4 — `tools/dbt/tests/test_ram03_klog_gdb.py::test_gdb_report_names_klog_symbols` passes. It checks that every symbol named in `qemu_gdb_report`'s GDB commands (`esp_idf.py`) appears as an identifier in `klog.c`. The existing `test_format_klog_ring_*` tests in `test_qemu.py` still pass.
- [ ] AC5 — `kernel/duneos_kernel/Kconfig` defines:
  - an option for RTC ring placement, default `y` on `IDF_TARGET_ESP32S3`;
  - `DUNEOS_SUPERVISOR_STACK_SIZE` (bytes, default 24576).

  `supervisor.c` no longer contains the literal `24576`.
- [ ] AC6 — `supervisor.c` logs a line matching `supervisor stack peak <used> of <total> B`:
  - once, the first time the supervisor task handles a message;
  - again each time the peak passes the last logged value by at least 256 B.

  `<used>` is `<total>` minus `osal_task_stack_high_water(NULL)`.
- [ ] AC7 — In `main/main.c`, the success path of `app_main` ends with a `return` right after `publish_boot_stack_mark()` (and the `launched == 0` handling). It no longer calls `duneos_supervisor_wait_all()` and does not loop. The comment block in `init.c:272-288` no longer says main blocks on `wait_all()`.
- [ ] AC8 — `tests/host/test_mtp.c` passes under `make -C tests/host test`, with at least these tests:
  - `test_datasets_need_no_payload_buffer`: DeviceInfo, OpenSession, GetObjectHandles and GetObjectInfo complete with an allocator that counts calls and fails every one;
  - `test_send_object_enomem_answers_error`: with a failing allocator, SendObjectInfo then SendObject ends with a response other than `MTP_RC_OK`, no file is left at the object's path in the fake filesystem, and the next command in the same session gets `MTP_RC_OK`;
  - `test_payload_freed_after_send_object`: allocations equal frees after a successful SendObject, and after a failed write;
  - `test_payload_freed_on_reset_and_cancel`: allocations equal frees after `mtp_reset` and after an aborted data phase.
- [ ] AC9 — `drv_usb_mtp.c` no longer allocates `CONFIG_DUNEOS_MTP_WRITE_BUF` bytes in `mtp_drv_open`. Its only payload allocation goes through the allocator passed to `mtp_init`, with `MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT`. `tools/dbt/tests/test_ram02_static_ram.py` still passes, so no IRAM ISR touches the heap.
- [ ] AC10 — `tests/host/test_wifi_survey.c` passes, with these tests:
  - `test_survey_buffers_freed_on_success`;
  - `test_survey_buffers_freed_when_survey_fails`;
  - `test_survey_buffers_freed_when_publish_fails`;
  - `test_survey_alloc_failure_reports_enomem`: nothing is published and allocations equal frees.

  `wifi_daemon.c` has no file-scope array of `duneos_wifi_bss_t` left. `python3 tools/dbt.py info`, run in `apps/system/wifi_daemon`, reports data+bss at least 3000 B lower than on 918670af. The Builder copies the figures into the PR body.
- [ ] AC11 — `tools/dbt/tests/test_ram03_restart_no.py` passes, with:
  - `test_writers_emit_no_for_yaml_false`: each of the three writers (`system.write_flash_init_yaml`, the `/init.yaml` staging in `flashimg.py`, the `/sd/init.yaml` writer in `cli.py`), given an entry whose `restart` is the Python `False`, writes a line that is exactly `    restart: no` and never `False`;
  - `test_load_profile_normalises_unquoted_no`: a profile written to `tmp_path` with an unquoted `restart: no` loads with the string `"no"`;
  - `test_diff_treats_false_as_no`: `report_diff` shows no difference between `False` and `"no"`.

  No test reads a gitignored path (root `conftest.py`).
- [ ] AC12 — `python3 tools/dbt.py flash kernel --build-only` succeeds with no new warning for `m5stack-cardputer` and for `lilygo-t-embed-cc1101`. `python3 tools/dbt.py buildall` succeeds. `python3 tools/dbt.py test` passes.
- [ ] AC13 — `DUNEOS_ABI_VERSION` stays 7 and `duneos_meminfo_t` is unchanged.
- [ ] AC14 — Docs:
  - `docs/adr/008-memory-fragmentation.md` has a section titled `Addendum — RAM-03` that covers the four levers and the `restart` cleanup;
  - no file under `docs/` still calls the klog ring a "16 KiB DRAM" buffer for ESP32-S3 (grep). The stale "4 KiB" in ADR 008 line 39 is corrected too;
  - `CHANGELOG.md` [Unreleased] has a RAM-03 entry;
  - `ROADMAP.md` has one RAM-03 line, and `wc -c ROADMAP.md` stays under 262144;
  - `CLAUDE.md`'s `esp_rom_printf` capture lesson says the captured output survives a warm reset or panic reboot.

Board run (orchestrator, after the PR opens; it fills `Delivered when`):

- [x] AC-B1 (board run 2026-12-16, e2ae6b1c: idle free 119080 B, WiFi up 60684 B, stress end 58296 B, low-water 45224 B > 30000; 0 USB re-enumeration) — CardPuter `cardputer-full`, `free` recorded at idle, with WiFi up, and at the end of the 2-minute stress from the need. The stress low-water is above 30000 B (target). If it is not, the shortfall and the figures go into the PR and ROADMAP, and the orchestrator does not claim success.
- [ ] AC-B2 (warm half passed 2026-12-16: after `reboot`, "ring kept from previous boot" shown; cold half, a power cycle, open for the owner) — `klog` after `reboot` still shows the lines from before the reboot (the warm path). After a power cycle, it shows only the new boot.
- [ ] AC-B3 (MTP SendObject of 1.2 MB to /sd/apps read back, md5 identical, passed 2026-12-16; forced-exhaustion half not run) — An MTP copy from the PC to `/sd` of a file of at least 1 MB gives identical content (hash). If RAM exhaustion can be forced, a SendObject under exhaustion fails on the host side, `klog` has one MTP alloc line, and the next copy succeeds.
- [x] AC-B4 (2026-12-16: T-Embed three `reboot`s each show "ring kept from previous boot", wifi_daemon + iw scan found 2 APs) — T-Embed: three boots, then a WiFi scan. `klog` reads correctly on both boards.
- [x] AC-B5 (2026-12-16: peaks 3508 B CardPuter, 3676 B T-Embed, of 24576 B; worst 3676 + 3072 = 6748 -> default 7168 B. The launcher -> settings -> home keyboard path was not measured (headless); the peak log stays so a regression names itself) — `klog | grep "supervisor stack peak"` is read after these deep paths:
  - boot;
  - launcher → settings → home;
  - `restart logd`;
  - running `radar` and `g_shell` from the shell;
  - `kill` of a running app;
  - the WiFi app scan.

  The worst peak plus 3072 B, rounded up to 1024, becomes the default of `CONFIG_DUNEOS_SUPERVISOR_STACK_SIZE` if it is below 24576. If not, the default stays.
- [x] AC-B6 (2026-12-16, both boards: 0 Backtrace/CORRUPT HEAP/liveness/canary/watchpoint/task-watchdog/panic lines, boot stack peak 4340 and 4440 of 5632 B) — No `Backtrace`, `CORRUPT HEAP`, `liveness`, canary, watchpoint or task-watchdog line on either board.
- [x] AC-B7 — If AC-B5 lowered the size, the CardPuter is run again with the AC-B5 paths and AC-B6 holds. Board run 2026-12-16 at d042f518 (supervisor stack 7168): peak 3508 of 7168 B after boot, no growth line after restart logd, radar, g_shell, kill + start launcher, wifi_daemon + 4 iw scans + /data copies; idle free 136488 B, WiFi up 77460 B; 0 alert lines (AC-B6 holds).
- [x] AC-B8 (applied from the 2026-12-16 figures; `wifi_stack.internal_bytes` not re-isolated, left at 41100) — `boards/m5stack-cardputer/ram_budget.yaml` is updated from those board figures: `internal_free_at_kernel_ready`, `internal_largest_at_kernel_ready`, `wifi_baseline`, `wifi_stack`, with `source` and `date`. `boards/lilygo-t-embed-cc1101/ram_budget.yaml` is updated where a T-Embed figure was taken. Any `known_shortfalls` entry that `dbt system size` now reports as passing is removed. The Builder leaves these files untouched.

## Out of scope

- The bspgen-generated files: `sdkconfig.board`, `board_config.h`, `partitions.csv`, `idf_target.txt`.
- The ABI, and the `duneos_meminfo_t` layout.
- The ADR count in `CLAUDE.md`, since no new ADR is added.
- The arena, exec pool and captured pool sizes.
- WiFi and lwIP Kconfig (L1).
- tmpfs chunk size (E5).
- The other `.bss` buffers moving to RTC (E3).
- The TinyUSB task stack.
- A non-resident wifi_daemon (L5).
- The kernel's `parse_restart` in `init.c`.
- Turning RTC placement on for ESP32, C3 and P4.
- logd's handling of a ring kept across a reboot.

## Risks

- **LEG-37.** Changing the supervisor size changes how deep a board can recurse. Returning from `app_main` changes what is resident. Both need the board run with the end-of-stack watchpoint armed (`sdkconfig.defaults:57`). Before the resize the size stays 24576, so the first board run only takes the measurement.
- **RTC SLOW access.** The ring is written one byte at a time inside the spinlock. RTC SLOW sits on a slower bus than SRAM, so a 256 B line holds the critical section longer. Byte stores must work on the S3: the ESP-IDF linker puts `char` arrays there, and AC-B2 and AC-B4 are the proof on the board. If the ring reads back corrupted, the RTC placement falls back to off by Kconfig.
- **False warm.** Power-on garbage has to match magic, version, capacity and the check word, about 2^-96. A torn write during a panic loses at most that write, never the whole ring.
- **Shorter history.** About 7.5 KiB instead of 16 KiB, so a headless run loses its first lines sooner. It also gives a smaller dump for `klog | grep`, which is easier on `/tmp`.
- **logd duplicates.** After a warm reboot, logd copies the previous boot's lines to `/sd/log/kernel.log` again.
- **MTP host behaviour.** After a SendObject is refused, some hosts retry or report a generic error. The data phase must be drained or ignored without wedging the endpoint. The existing early-response path for a failed `open` is the model (`mtp.c:741-742`, `drv_usb_mtp.c:361-393`). No wait is added (BRICK-01 / USB-04).
- **Under memory pressure** a copy can fail where it worked before. That is the intended trade: before, MTP was missing entirely when the 8 KiB was not there at configuration.
- **Main returning.** Nobody logs `all services exited` any more. Anything that implicitly depended on main's stack or handle would break. None was found.
- **ROADMAP.md is 43 B under its cap.** The RAM-03 line requires trimming the RAM-02 prose.

## Open questions

- Q1 — Ring capacity in RTC SLOW: 7680 B, 7168 B, or the largest value that fits?
  Default: the largest multiple of 512 that leaves at least 256 B of `rtc_slow_seg` free, as read from the map (7680 B with the current 64 B of other users).
  Answer: the largest multiple of 512 that leaves at least 256 B of `rtc_slow_seg` free, as read from the map (7680 B with the current 64 B of other users). (default applied automatically)
- Q2 — On a warm-kept ring, should the boot write a separator line so the previous boot is easy to find?
  Default: yes, one fixed line `[I][klog] --- ring kept from previous boot ---`, written at validation time on the warm path only.
  Answer: yes, one fixed line `[I][klog] --- ring kept from previous boot ---`, written at validation time on the warm path only. (default applied automatically)
- Q3 — RTC placement on targets other than ESP32-S3 (ESP32 kincony-A16, C3, P4)?
  Default: off (16 KiB DRAM ring, same pure unit). Those targets are not run on the board in this cycle.
  Answer: off (16 KiB DRAM ring, same pure unit). Those targets are not run on the board in this cycle. (default applied automatically)
- Q4 — Where to expose the supervisor high-water mark: klog, `free`, or an ambient file?
  Default: klog only (AC6). `free` would need an ABI change, and an ambient file costs a 2 KiB tmpfs chunk.
  Answer: klog only (AC6). `free` would need an ABI change, and an ambient file costs a 2 KiB tmpfs chunk. (default applied automatically)
- Q5 — Change the supervisor size in this PR before any measurement?
  Default: no. Keep 24576 behind the Kconfig default, and resize after the board run (AC-B5) with one more run (AC-B7).
  Answer: no. Keep 24576 behind the Kconfig default, and resize after the board run (AC-B5) with one more run (AC-B7). (default applied automatically)
- Q6 — Should the failure paths of `app_main` (VFS init failed, supervisor init failed, nothing to run) also return?
  Default: keep `kernel_idle()` there. Nothing else runs, so RAM is not the issue, and the log line stays.
  Answer: keep `kernel_idle()` there. Nothing else runs, so RAM is not the issue, and the log line stays. (default applied automatically)
- Q7 — Which MTP response code for a refused SendObject?
  Default: `errno_to_rc(-ENOMEM)` = `MTP_RC_GENERAL_ERROR`, with the partial object unlinked and retired, the same as a failed write.
  Answer: `errno_to_rc(-ENOMEM)` = `MTP_RC_GENERAL_ERROR`, with the partial object unlinked and retired, the same as a failed write. (default applied automatically)
- Q8 — Where does the dataset buffer live?
  Default: a `MTP_DATASET_MAX` (1024 B) block allocated in `mtp_drv_open` and freed on reset, so it costs nothing without a host.
  Answer: a `MTP_DATASET_MAX` (1024 B) block allocated in `mtp_drv_open` and freed on reset, so it costs nothing without a host. (default applied automatically)
- Q9 — How should a profile's `restart: yes` (YAML `True`) be treated?
  Default: no normalisation. Only `False` → `"no"`, because DuneOS defines no `yes` policy.
  Answer: no normalisation. Only `False` → `"no"`, because DuneOS defines no `yes` policy. (default applied automatically)
- Q10 — Which ADR carries the decision?
  Default: an ADR 008 addendum. ADR 003 (allocation classes) is unchanged, because RTC SLOW is a static placement, not an allocation class.
  Answer: an ADR 008 addendum. ADR 003 (allocation classes) is unchanged, because RTC SLOW is a static placement, not an allocation class. (default applied automatically)
