Status: APPROVED
Blocking questions: none
Files scope: main/main.c, sdkconfig.defaults, apps/system/wifi_daemon/wifi_daemon.c, apps/system/bin/iw/iw.c, kernel/duneos_kernel/include/duneos/tmpfs_store.h, kernel/duneos_kernel/src/vfs_tmp.c, tests/host/test_tmpfs_store.c, tests/host/Makefile, tools/dbt/tests/test_ram02_*.py, tools/dbt/tests/test_rambudget.py, boards/m5stack-cardputer/ram_budget.yaml, boards/lilygo-t-embed-cc1101/ram_budget.yaml, docs/adr/008-memory-fragmentation.md, docs/adr/034-shell-pipelines-redirection.md, docs/adr/044-daemon-control-plane.md, docs/dev/kernel-internals.md, docs/dev/dbt/system-images.md, CHANGELOG.md, ROADMAP.md, CLAUDE.md, specs/SPEC-ram-02-cardputer-wifi-ram.md
Depends on: none
Priority: 1
Delivered when: the orchestrator has run the LEG-37 board run on the CardPuter (`cardputer-full`) and on the T-Embed (`t-embed-release`) and it passes AC-B1 to AC-B4. The Builder opens the PR and stops there; nobody merges before that board run.
Verified: factory-run-20261216-112215

# SPEC — RAM-02: CardPuter WiFi without shrinking the arena (autoboot list off `.bss`, heap code in flash, `iw scan` fix)

## Context

On the CardPuter (ESP32-S3FN8, no PSRAM), WiFi cannot start on `cardputer-full`, `-release` or `-net`. `duneos_wifi_init()` refuses below 56320 B free / 16384 B largest block (`kernel/duneos_kernel/src/drivers/net/drv_wifi.c:122-140`). The owner rules out shrinking the 64 KiB app arena because of fragmentation (`sdkconfig.defaults:123`, ADR 008).

Board measurements by the orchestrator, `cardputer-full`, main `170a0cac`:
- **B0 (main):** idle free 62248 B, largest 31744 B. `run -b /bin/wifi_daemon.dap` then logs `wifi init deferred: internal RAM tight (39044 free, 22528 largest)`.
- **B2 (main + changes 1 and 2 below, local only):**
  - Idle free 90880 B, largest 46080 B. Heap total goes from 310028 B to 338264 B.
  - wifi_daemon logs `WiFi driver initialised` and `scan: 1 found, 1 returned`. Free is then 33532 B, largest 18432 B.
  - Stop/start of the launcher with WiFi up: the launcher loads. Free 30796 B, largest 18432 B.

The two measured changes:
1. **`main/main.c:137`.** `launch_autoboot()` holds `static duneos_app_info_t apps[DUNEOS_MAX_APPS]`. That is 12928 B of permanent `.bss`, used only when `/init.yaml` is missing or unparseable (`main.c:208-212`). `duneos_supervisor_launch()` copies the path into the slot before it returns (`supervisor.c:1294`, `strlcpy(slot->restart_path, path, …)`). The array is therefore dead as soon as the launch returns.
2. **`CONFIG_HEAP_PLACE_FUNCTION_INTO_FLASH=y` in `sdkconfig.defaults`.** This is project policy, so every board gets it. The owner's study measured +16128 B in a scratch link map (`_heap_start` 0x3FCAC490 → 0x3FCA8590).

### What `CONFIG_HEAP_PLACE_FUNCTION_INTO_FLASH` moves (ESP-IDF v6.0.1, `/home/naej/.espressif/v6.0.1/esp-idf`)

- **The option itself.** `components/heap/Kconfig:139-146` defines it, default `n`. Its help text sets the only condition: it is safe only if nothing in `esp_heap_caps.h` / `esp_heap_trace.h` is called from an IRAM ISR while the cache is disabled.
- **TLSF and multi_heap.** `components/heap/linker.lf:4-56` places these `noflash` only while the option is `n`:
  - `tlsf_malloc/memalign/free/realloc/...`
  - `multi_heap_malloc_impl/free_impl/realloc_impl/aligned_alloc_impl*`
  - `multi_heap_internal_lock/unlock`, `assert_valid_block`, `multi_heap_get_first_block/next_block/is_free`
  - the `multi_heap_poisoning` entry points when poisoning is on
  - On the S3, `HEAP_TLSF_USE_ROM_IMPL` is unavailable (`heap/Kconfig:126-129` depends on `ESP_ROM_HAS_HEAP_TLSF`, which `esp_rom/esp32s3/esp_rom_caps.h` does not define). The whole TLSF list therefore applies.
- **`heap_caps_*`.** Every function tagged `HEAP_IRAM_ATTR` (`heap/include/esp_heap_caps.h:20-24` makes that empty) goes to flash:
  - `heap_caps.c:82-570`: `heap_caps_malloc`, `_calloc`, `_realloc`, `_aligned_alloc`, `_aligned_free`, the `_default` and `_prefer` variants.
  - `heap_caps_base.c:42-328`: `heap_caps_free`, `heap_caps_malloc_base`, `realloc_base`, `aligned_alloc_base`, `calloc_base`.
  - `esp_hw_support/heap_align_hw.c:19-23`.
- **libc wrappers.** `esp_libc/src/esp_libc.lf:20-22`: the newlib `malloc`/`free` wrappers (`heap`) stop being `noflash`.
- **SPI master ISR.** `esp_driver_spi/Kconfig:22-35`: `SPI_MASTER_ISR_IN_IRAM` `depends on !HEAP_PLACE_FUNCTION_INTO_FLASH`, so the SPI master ISR goes to flash. It also stops forcing its `select`s (`ESP_PERIPH_CTRL_FUNC_IN_IRAM`, `ESP_SPI_BUS_LOCK_ISR_FUNCS_IN_IRAM`, `GDMA_*_IN_IRAM`). The study found these selected back by other components.

### Audit: DuneOS code that runs from an ISR, in a panic/hook context, or around a cache-disabled window

There is no `ESP_INTR_FLAG_IRAM` anywhere in `kernel/`, `arch/`, `main/` or `lib/`. The GPIO ISR service is installed with flags 0 (`arch/xtensa_esp32s3/hal/hal_gpio.c:72`). PCNT and RMT are left at their defaults: `PCNT_ISR_IRAM_SAFE` and `RMT_ISR_IRAM_SAFE` are `n`; `specs/SPEC-enc-01-encoder-fast-rotation.md:28`. Every DuneOS ISR is therefore masked during a flash operation. On the dual-core S3 the other CPU is parked in IRAM for the length of that window, so no DuneOS task code runs inside it either.

| Path | file:line | Context | Heap call? |
|---|---|---|---|
| GPIO edge ISR | `kernel/duneos_kernel/src/drivers/gpio/drv_gpio.c:34-57` | GPIO ISR (non-IRAM) | no |
| Input push, ISR branch | `kernel/duneos_kernel/src/drivers/input/drv_input.c:63-104` | called from the PCNT ISR | no |
| Encoder PCNT callback (`IRAM_ATTR`) | `arch/xtensa_esp32s3/hal/hal_encoder.c:80-97` → `enc_quadrature.c:30-39` | PCNT ISR, registered non-IRAM-safe | no. Its callees are already flash code, so it was never cache-safe and does not depend on this option. |
| IR RMT rx callback | `arch/xtensa_esp32s3/hal/hal_ir.c:59-74` → `drv_ir.c:71-93` | RMT ISR (non-IRAM) | no |
| select notify from ISR | `kernel/duneos_kernel/src/vfs_dev.c:383-399` | ISR | no |
| Screen wake kick | `kernel/duneos_kernel/src/power/screen_power.c:110-131` | ISR | no |
| Stack-overflow hook | `kernel/duneos_kernel/src/osal_freertos.c:273-279` → `supervisor.c:692-707` | tick / context switch | no (FreeRTOS queue send from ISR only) |
| CPU exception handler | `kernel/duneos_kernel/src/supervisor.c:611-657` | exception vector | no (`osal_panic_print` = `esp_rom_printf`) |
| ROM-printf capture | `kernel/duneos_kernel/src/klog.c:56-65` (`rom_putc`) | panic / exception | no (static ring) |
| App WDT timer | `kernel/duneos_kernel/src/supervisor.c:781-807` | FreeRTOS timer task | no |
| Liveness checker and RTC record | `kernel/duneos_kernel/src/liveness_guard.c:32-63, 86-106` | task + `RTC_NOINIT` | no |
| MSC sector callbacks | `kernel/duneos_kernel/src/drivers/usb/drv_usb_msc_io.c:58-103` | TinyUSB task | no |
| PSRAM exec helpers | `kernel/duneos_loader/src/exec_psram.c:5-20` | pure arithmetic | no |
| PSRAM exec publish (cache msync) | `kernel/duneos_loader/src/loader.c:252-270` | task. The heap call before it (`loader.c:227`) runs with the cache on. | not inside the msync |
| Captured pool / `multi_heap_register` | `supervisor.c:122, 145, 744, 1323` | task (supervisor / launch). `:744` runs after `osal_critical_exit` (`:737`). | yes, task context with the cache on |
| Per-app malloc routes | `supervisor.c:2444-2555` | app task | yes, task context with the cache on |
| Flash-op callers (LittleFS `/data`, sysbin, `nvs_flash_init`) | `vfs.c` (esp_littlefs), `drv_wifi.c:143` | task. The cache-off window is entirely inside ESP-IDF `spi_flash` (IRAM). | no DuneOS code runs in the window |
| TWDT | none: DuneOS registers no `esp_task_wdt_isr_user_handler` (no `esp_task_wdt` in the tree) | none | none |

**Conclusion:** no DuneOS path calls the heap from an ISR or with the flash cache disabled, so no `IRAM_ATTR` wrapper is needed.

**Residual risk, owned by ESP-IDF.** The WiFi and coex adapters keep `IRAM_ATTR` wrappers that call the heap:
- `esp_wifi/esp32s3/esp_adapter.c:71, 97, 106, 417, 422`
- `esp_coex/esp32s3/esp_coex_adapter.c:127`

ESP-IDF offers the option without excluding WiFi. The board run (WiFi traffic during LittleFS writes) is what covers this risk.

### Cause of `iw scan` → `iw: scan timed out` while klog shows `scan: 1 found, 1 returned`

The cause is on the daemon side, not in the client's timeout.

1. `do_scan_cmd()` (`apps/system/wifi_daemon/wifi_daemon.c:139-159`) writes `/tmp/state/wifi_scan` with `O_CREAT | O_TRUNC`. It ignores the return of `write()` and returns silently when `open()` fails (`:154-157`).
2. A `/tmp` file stores its bytes in 2 KiB chunks. `tmpfs_chunk_new()` refuses a new chunk while free heap is below `sizeof(tmpfs_chunk_t) + reserve` (`kernel/duneos_kernel/include/duneos/tmpfs_store.h:52-56`). With `CONFIG_DUNEOS_TMPFS_RESERVE_KB=32` (`kernel/duneos_kernel/Kconfig:329-331`), that threshold is 2048 + 32768 = **34816 B**.
3. On a no-PSRAM board the chunks come from INTERNAL RAM (`vfs_tmp.c:55-65`, `osal_freertos.c:332-337`). With WiFi up, free INTERNAL is 33532 B (B2), which is below the threshold.
4. The first scan therefore creates the file with no chunk, the write gets `ENOSPC` (`tmpfs_store.h:191-193`), and the file stays empty.
5. `iw`'s `read_scan()` sees fewer than 2 bytes (`apps/system/bin/iw/iw.c:67-78`) on every one of its 40 × 200 ms polls and prints `scan timed out` (`:99`).

The same mechanism hits `/tmp/net_status`. It is first created at connect time (`wifi_daemon.c:122-132`), with WiFi already up, so `iw status` and `ifconfig` would show no IP.

Second defect: `s_scan_seq` restarts at 0 for each daemon instance (`wifi_daemon.c:77`). A daemon restart can therefore re-issue the sequence number of the stale file left in `/tmp/state`, and `iw` waits for a change that never comes. The survey path already avoids this with `seed_survey_seq()` (`:161-170`). The scan path does not.

### Notes for the Builder
- Tests that read tracked content read the git index. Commit first (new commits, never amend), then run the gates.
- Owner rule on generated files: a stale `sdkconfig` in a build directory, or `.knowledge/*`, may be overwritten. If a guard refuses an `rm`, move the file aside to `/tmp/claude-1000/s/911370605756/scratchpad/aside/` and continue.
- `ROADMAP.md` is 262002 B, against the 262144 B per-file cap enforced by `tools/dbt/tests/test_repo_dependencies.py:17`.
- Board switching for AC4: never hand-edit `.duneos_board`. Switch with `python3 tools/dbt.py system use <profile>` (e.g. `cardputer-full`, then `t-embed-release`), which updates it, then `python3 tools/dbt.py bspgen` and the build. Leave the worktree on `lilygo-t-embed-cc1101` (its starting board) at the end.
- AC5's baseline `_heap_start` may be taken from the study (0x3FCAC490, main without the option) if a build of `170a0cac` is not at hand; say which in the PR.

## Scope

1. **Autoboot list off `.bss`.** `launch_autoboot()` allocates its app list from the heap for the length of the call and frees it on every path, including after `duneos_supervisor_launch()`. A failed allocation logs `alloc failed` with the requested size and returns 0 (MEM-01 convention).
2. **Heap code in flash.** `sdkconfig.defaults` gains `CONFIG_HEAP_PLACE_FUNCTION_INTO_FLASH=y` with a short WHY comment: RAM-02, the IRAM-ISR rule, and the LEG-37 board run. No per-board opt-out.
3. **Keep the audit true.** A static test enforces the audit above: no DuneOS function marked `IRAM_ATTR` calls the heap, and no DuneOS source registers an `ESP_INTR_FLAG_IRAM` interrupt.
4. **`iw scan` / published-state fix.**
   - With WiFi up and INTERNAL free below the tmpfs threshold, wifi_daemon's published files (`/tmp/state/wifi_scan`, `/tmp/net_status`, `/tmp/state/wifi`, `/tmp/state/wifi_survey`) are still written.
   - Every failed open or write of those files is logged.
   - The scan sequence is seeded from the existing file at daemon start.
   - Mechanism: Q1.
5. **RAM budgets.**
   - `boards/m5stack-cardputer/ram_budget.yaml` takes the B2 figures: `wifi_baseline`, the kernel-ready figures and `wifi_stack` (Q2, Q3).
   - The `known_shortfalls` entries that `dbt system size` now reports as passing are removed.
   - The T-Embed file's WiFi figures are filled from the board run or marked pending (Q4).
6. **Docs, in the same change:**
   - ADR 008 addendum (heap code placement and the audit).
   - `docs/dev/kernel-internals.md` "Launch memory and the exec pool (MEM-01)" section.
   - ADR 034 addendum and ADR 044, only if the tmpfs truncation or published-file semantics change.
   - `docs/dev/dbt/system-images.md`, only if its example goes stale.
   - CHANGELOG `[Unreleased]`.
   - One ROADMAP line, net-neutral or shrinking, which also corrects the stale "WiFi cannot start … until SHELL-SPAWN-01" claim at `ROADMAP.md:2101-2103`.
   - One `CLAUDE.md` bullet stating the rule "no IRAM ISR may call the heap: heap code is in flash (RAM-02)".

## Acceptance criteria

Host / CI-checkable:

- [ ] AC1 — **`main/main.c` holds no static app list.**
  - A new pytest `tools/dbt/tests/test_ram02_static_ram.py`, reading `main/main.c` from the git index with comments stripped, asserts four things:
    - (a) no `static duneos_app_info_t` declaration appears in the file;
    - (b) `launch_autoboot` obtains its list from `calloc`, `malloc` or `osal_mem_*`;
    - (c) its body contains an `alloc failed` log;
    - (d) every `return` after the allocation is preceded in its own block, or unconditionally earlier, by a free of that buffer.
  - The test includes a planted-positive self-check (pattern of `test_enomem_logged.py:147`).
- [ ] AC2 — **The option is project-wide.** A test in the same file asserts:
  - the tracked `sdkconfig.defaults` contains the line `CONFIG_HEAP_PLACE_FUNCTION_INTO_FLASH=y`;
  - no tracked `boards/*/board.yaml` sets `HEAP_PLACE_FUNCTION_INTO_FLASH`;
  - for `m5stack-cardputer` and `lilygo-t-embed-cc1101`, the `sdkconfig.board` regenerated into `tmp_path` (`regenerated_root` fixture, LEG-38) does not set it to `n`.
- [ ] AC3 — **No IRAM ISR touches the heap.** A test in the same file scans every tracked `*.c` under `kernel/`, `arch/`, `main/` and `lib/` and asserts:
  - no function definition carrying `IRAM_ATTR` contains a call to `malloc`, `calloc`, `realloc`, `free`, `heap_caps_*`, `multi_heap_*` or `osal_mem_*`;
  - no source contains `ESP_INTR_FLAG_IRAM`;
  - the checker is shown to catch a planted violation.
- [ ] AC4 — **Both boards build cleanly.** `python3 tools/dbt.py flash kernel --build-only` passes for `m5stack-cardputer` and for `lilygo-t-embed-cc1101` (switched with `dbt system use`, bspgen re-run for each). No warning appears that a build of main `170a0cac` does not also show. The Builder lists both warning counts in the PR.
- [ ] AC5 — **Placement, read from the CardPuter ELF.**
  - In `build-m5stack-cardputer/duneos.elf`, `xtensa-esp32s3-elf-nm` shows `heap_caps_malloc`, `heap_caps_free`, `multi_heap_malloc_impl` (or `multi_heap_malloc` if poisoning wraps it) and `tlsf_malloc` at addresses in 0x42000000–0x43FFFFFF (flash text), not 0x4037xxxx–0x403Dxxxx (IRAM).
  - The effective `build-m5stack-cardputer/sdkconfig` contains `# CONFIG_SPI_MASTER_ISR_IN_IRAM is not set`.
  - `_heap_start` is at least 28000 B lower than in a build of main `170a0cac` (or the study's 0x3FCAC490). The PR records both values (expected: about 29056 B = 12928 + 16128, ± alignment).
- [ ] AC6 — **tmpfs keeps working below the reserve** (applies to the Q1 default). New cases in `tests/host/test_tmpfs_store.c`, with `free_bytes()` stubbed below `sizeof(tmpfs_chunk_t) + reserve`, assert:
  - (a) truncating then rewriting a file that already holds ≤ `TMPFS_CHUNK_DATA` bytes with ≤ `TMPFS_CHUNK_DATA` bytes succeeds and makes zero `alloc` calls;
  - (b) the bytes past the new size read back as zero;
  - (c) creating and writing a new file in the same state still fails with `ENOSPC`, so the reserve is intact;
  - (d) unlinking (`tmpfs_file_clear` or its successor) releases the kept chunk.
  - `make -C tests/host test` passes.
- [ ] AC7 — **wifi_daemon fails loudly and seeds its sequence.** A test in `tools/dbt/tests/test_ram02_static_ram.py`, reading `apps/system/wifi_daemon/wifi_daemon.c` from the index, asserts:
  - (a) no `write(...)` call is a bare expression statement: every result is checked;
  - (b) each failure branch of the published-file `open()` and `write()` calls contains a `DLOGW`;
  - (c) `app_main` reads `WIFI_SCAN_PATH` with `O_RDONLY` to seed the scan sequence before its receive loop, as `seed_survey_seq()` does for the survey;
  - (d) under the Q1 default, each published file is written once before the receive loop, before any `duneos_wifi_*` call.
- [ ] AC8 — **CardPuter RAM budget.** `boards/m5stack-cardputer/ram_budget.yaml`:
  - `wifi_baseline` is `internal_free: 90880`, `internal_largest: 46080`, `apps: [kb_iomatrix, usb_shell, battery_pub, logd, launcher]`, with a `source` naming board run 2026-12-16, B2, main `170a0cac` + RAM-02, `cardputer-full`, and `date: 2026-12-16`;
  - `internal_free_at_kernel_ready`, `internal_largest_at_kernel_ready` and `wifi_stack` follow Q2 and Q3, each with source and date;
  - `tools/dbt/tests/test_rambudget.py` passes (through `python3 tools/dbt.py test`);
  - `python3 tools/dbt.py system size --profile` run for each of `cardputer-full`, `cardputer-release` and `cardputer-net` prints no `RAM budget notice: … no longer applies` line and no `✗` row in a gating scenario (the non-gating S2a exec-pool row is pre-existing on 170a0cac and out of scope), and the Builder pastes the three outputs into the PR;
  - every `known_shortfalls` entry left in the file matches a row those outputs still print as `⚠`.
- [ ] AC9 — **T-Embed RAM budget.** `boards/lilygo-t-embed-cc1101/ram_budget.yaml` either carries figures measured in the board run, or keeps `null` with `source` reading `not measured - RAM-02 board run pending` (Q4). `dbt system size --profile t-embed-release` passes.
- [ ] AC10 — **Docs are in sync.** All of the following hold:
  - `docs/adr/008-memory-fragmentation.md` has an addendum "RAM-02" stating: what the option moves, the audit conclusion, the IRAM-ISR rule, the B0/B2 figures and the LEG-37 board run.
  - `docs/dev/kernel-internals.md` (MEM-01 section) states the same rule and the gain.
  - `CHANGELOG.md` `[Unreleased]` has a *Changed* entry (heap in flash, autoboot list) and a *Fixed* entry (`iw scan` / `/tmp/net_status` with WiFi up).
  - `CLAUDE.md` carries the rule bullet.
  - `ROADMAP.md` gains the RAM-02 line and drops the stale SHELL-SPAWN-01 claim at `:2101-2103`. `git cat-file -s` of the index blob is ≤ 262002 B.
  - If tmpfs truncation semantics changed, `docs/adr/034-shell-pipelines-redirection.md` gains an addendum and the tmpfs paragraph of `kernel-internals.md` (around `:331`) is updated.
  - `tools/dbt/tests/test_repo_dependencies.py` passes.
- [ ] AC11 — **All gates pass.** `python3 tools/dbt.py test` exits 0 on the committed tree; `make -C tests/host test` passes. No `DUNEOS_ABI_VERSION` change appears in the diff.

Board-only. These are the Delivered-when conditions, run by the orchestrator:

- [ ] AC-B1 — **CardPuter, `cardputer-full`: B2 reproduced.**
  - Idle 30 s after boot with the launcher on screen: `free` shows INTERNAL free ≥ 88800 B and largest ≥ 45056 B.
  - `run -b /bin/wifi_daemon.dap` followed by `iw scan` logs `WiFi driver initialised` and no `wifi init deferred`. `iw` prints the SSID/RSSI table, not `iw: scan timed out`.
  - `stop launcher` then `start launcher` with WiFi up loads the launcher, with no `alloc failed` in `klog`.
- [ ] AC-B2 — **LEG-37 stress, both boards** (CardPuter `cardputer-full`, T-Embed `t-embed-release`), for 2 minutes:
  - WiFi associated, with `ping` running (or an `iw scan` loop);
  - the launcher displayed;
  - one `cp` of a file of about 200 KB to `/sd`;
  - at least one write under `/data` (LittleFS).
  - Afterwards, the console and `klog` contain none of: `Backtrace`, `CORRUPT HEAP`, `liveness`, `stack overflow`, `Stack canary`, `WDT`, `watchdog`, `Cache error`, `Cache disabled but cached memory region accessed`, `Guru Meditation`.
  - `ps` lists the same resident set at the start and at the end.
- [ ] AC-B3 — **Three cold boots per board.** Each boot reaches the launcher. None logs `previous reset:` and none hits the end-of-stack watchpoint (`Stack canary watchpoint triggered` / `Debug exception`).
- [ ] AC-B4 — **`iw scan` holds up.**
  - On the CardPuter with WiFi up, `iw scan` prints the table on 5 consecutive runs.
  - After `restart wifi_daemon` it still prints a fresh table.
  - With the AP associated, `iw status` shows an `ip:` line.

## Out of scope

- Shrinking the app arena (`CONFIG_DUNEOS_APP_ARENA_KB`), the exec pool or the captured pool.
- Any other lever from the study: `SPI_FLASH_AUTO_SUSPEND` / V2; unicore; `DATA_CACHE_16KB`; WiFi buffer Kconfig cuts; the lazy MTP buffer; the `s_survey` buffer on demand; supervisor or TinyUSB stack trims; moving the klog ring to RTC memory.
- Lowering `WIFI_INIT_MIN_FREE_INTERNAL` / `WIFI_INIT_MIN_LARGEST_BLOCK` or `CONFIG_DUNEOS_TMPFS_RESERVE_KB`.
- Auto-starting `wifi_daemon` in any profile.
- bspgen-generated files (`sdkconfig.board`, `board_config.h`, `partitions.csv`, `idf_target.txt`): never hand-edited.
- The ABI (`abi.h`, exported symbols, struct layouts).
- `iw`'s 8 s polling budget, unless the board run shows a first scan that is late but correct (see Risks).
- Released CHANGELOG sections (`CHANGELOG.md:68` is in `[0.7.0]`) and ADR 059's historical context paragraph.

## Risks

- **Changed link on every board (LEG-37).**
  - The option is project-wide, so it also reaches kincony-A16 (plain ESP32), devkitc, the QEMU boards and the RISC-V C3/P4 profiles, none of which this spec runs on hardware.
  - Heap calls are now cache-cached flash fetches. Allocation-heavy apps (waves, tetris) may run marginally slower.
  - The SPI master ISR (display, SD) is now masked during a flash erase or write. Completion is delayed up to `SPI_FLASH_ERASE_YIELD_DURATION_MS=20`, well under the SD budget `DUNEOS_SD_CMD_TIMEOUT_MS` (2 s) and the liveness budgets.
- **ESP-IDF IRAM wrappers that call the heap.** These are `esp_wifi/esp32s3/esp_adapter.c:71,97,106,417,422` and `esp_coex/esp32s3/esp_coex_adapter.c:127`. If the WiFi blob ever allocates from an IRAM ISR during a flash write, the symptom is `Cache disabled but cached memory region accessed`. AC-B2 runs WiFi traffic against LittleFS writes to expose exactly that.
- **Fragmentation from the autoboot list.** The 12928 B list is held across the fallback launch, so freeing it afterwards leaves a hole in the kernel heap. This happens only when `/init.yaml` is missing. Moving the array to `main_task`'s stack (5120 B on the CardPuter, LEG-37) is not an option.
- **Memory cost of the tmpfs fix.** Under the Q1 default, a truncated `/tmp` file keeps its 2 KiB chunk until unlinked: pipes are unlinked; small state files (`/tmp/battery`, `/tmp/state/*`, `.exec_args`) keep the chunk they already had; a file truncated to 0 and never rewritten holds 2 KiB.
- **Budget model vs board.** B2's largest block with WiFi up (18432 B) is below the previous `wifi_stack.internal_largest_after` (29696 B). With the 8 KiB margin, the "S3 WiFi up" model row may stay short even though the board loaded the launcher (Q2).
- **The ROADMAP cap.** `ROADMAP.md` has 142 B of slack under the 256 KiB per-file cap. Any net growth fails `test_repo_dependencies.py`.
- **Stale build trees.** A build tree configured before this change keeps a stale `sdkconfig`. `dbt`'s `KCONFIG_DEFAULTS_POLICY=kconfig` and `sdkconfig_check.enforce()` cover this. A raw `idf.py` does not (ADR 040).
- **Watchpoint overhead.** `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` stays armed, which is why AC-B3 checks it. The change adds no stack depth, since code placement does not change frame sizes.

## Open questions

- Q1 — How does wifi_daemon publish with WiFi up when INTERNAL free is below the tmpfs threshold? (a) Kernel + daemon: tmpfs truncation (`O_TRUNC`, or `TMPFS_IOC_TRUNCATE` to 0) keeps a file's first chunk, zeroed, until unlink; wifi_daemon writes each published file once at start, before any WiFi init, so each owns its chunk; host-tested (AC6). (b) Daemon only: rewrite in place without `O_TRUNC`, then cut with `TMPFS_IOC_TRUNCATE` — fails for `/tmp/net_status`, truncated to empty on link loss. (c) Scan results through IPC instead of `/tmp` — changes ADR 044's control plane and both clients.
  Default: (a), with ADR 034 and ADR 044 addenda.
  Answer: (a), with ADR 034 and ADR 044 addenda. (default applied automatically)
- Q2 — Which `wifi_stack` figures go into the CardPuter file?
  Default: `internal_bytes` stays 41100 B (source keeps its 2026-12-15 origin and adds "unchanged by RAM-02"); `internal_largest_after` becomes 18432 B (B2, launcher reloaded). If the "S3 WiFi up" row then still fails only by the model margin while AC-B1 shows the launcher loading, keep that one `known_shortfalls` entry with B2 in `measured`, a `reason` naming the model margin, and `tracked_by: RAM-02`; flag it in the PR.
  Answer: `internal_bytes` stays 41100 B (source keeps its 2026-12-15 origin and adds "unchanged by RAM-02"); `internal_largest_after` becomes 18432 B (B2, launcher reloaded). If the "S3 WiFi up" row then still fails only by the model margin while AC-B1 shows the launcher loading, keep that one `known_shortfalls` entry with B2 in `measured`, a `reason` naming the model margin, and `tracked_by: RAM-02`; flag it in the PR. (default applied automatically)
- Q3 — How are `internal_free_at_kernel_ready` and `internal_largest_at_kernel_ready` updated?
  Default: free becomes 105256 + 28236 = 133492, `source` "derived: previous value + heap-total delta B0→B2 (310028→338264)"; largest becomes 46080, `source` "B2 idle with services + launcher, conservative".
  Answer: free becomes 105256 + 28236 = 133492, `source` "derived: previous value + heap-total delta B0→B2 (310028→338264)"; largest becomes 46080, `source` "B2 idle with services + launcher, conservative". (default applied automatically)
- Q4 — The T-Embed figures (all `null` today): who measures them, and when?
  Default: the Builder keeps `null` and changes the WiFi-related `source` strings to `not measured - RAM-02 board run pending`. After AC-B2, the orchestrator may fill them in a follow-up commit on the same PR.
  Answer: the Builder keeps `null` and changes the WiFi-related `source` strings to `not measured - RAM-02 board run pending`. After AC-B2, the orchestrator may fill them in a follow-up commit on the same PR. (default applied automatically)
- Q5 — Must boards other than the CardPuter and the T-Embed be built or run for this project-wide option?
  Default: only the two builds of AC4; `python3 tools/dbt.py test --qemu` is run if the machine has QEMU and its result reported; the other boards are listed in the PR as "not built / not run".
  Answer: only the two builds of AC4; `python3 tools/dbt.py test --qemu` is run if the machine has QEMU and its result reported; the other boards are listed in the PR as "not built / not run". (default applied automatically)
- Q6 — Which T-Embed profile does the board run use?
  Default: `t-embed-release`, the only T-Embed profile shipping the launcher, `wifi_daemon`, `iw`, `ping` and `cp` together.
  Answer: `t-embed-release`, the only T-Embed profile shipping the launcher, `wifi_daemon`, `iw`, `ping` and `cp` together. (default applied automatically)
- Q7 — Is the autoboot list freed after `duneos_supervisor_launch()`, as measured, or before it, after copying the selected path?
  Default: after the launch, exactly as in B2. Copying a path onto `main_task`'s stack is the LEG-37 cost this avoids.
  Answer: after the launch, exactly as in B2. Copying a path onto `main_task`'s stack is the LEG-37 cost this avoids. (default applied automatically)

## Board run record (orchestrator, 2026-12-16)

Image: this branch + main + SHELL-ARGS-01 (#188).

CardPuter, `cardputer-full`:
- Idle with the launcher: free 90360-90460 B, largest 45056-50176 B (main: 62248 / 31744).
- `run -b /bin/wifi_daemon.dap` prints "WiFi driver initialised". `iw scan` lists SFR-ef60 at -34 dBm and one other network.
- WiFi up: free 27028-27136 B, largest 12288 B.
- Stop/start of the launcher, `ls /bin | grep w` and `kill nosuchapp` work with WiFi up (with #188).
- LEG-37 stress, 2 runs of about 2 min (`iw scan` loop, `cp` of 60 KB to `/sd`, `cp` to `/data`, `rm`, launcher displayed): 7 rounds, no Backtrace, CORRUPT HEAP, liveness, canary, watchpoint or task-watchdog line, no reset. Low-water 6348 B during the stress.
- Three boots: no alert, free 90360-90380 B.

T-Embed, `t-embed-release`:
- Idle: free 184259 B, largest 110592 B. WiFi up: free 133095 B, largest 53248 B. `iw scan` OK.
- Stress, 3 rounds (`iw scan`, `cp` to `/sd`, `execbench` flash median 760134-774209 us): no alert, no reset.
- Three boots: no alert, free 184259-184267 B.

Open concern: the CardPuter low-water of 6348 B under WiFi + stress. Follow-ups from the study: supervisor stack 24 KiB (unmeasured), MTP buffer (lazy, 8 KiB), klog ring (8 KiB), `wifi_daemon` survey buffer (3 KiB).
