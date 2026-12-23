# SPEC — RAM-05: use the ESP32-S3's idle 48 KB so WiFi stops splitting the main heap

Status: APPROVED (owner 2026-12-23, Q1 (a): the 32 KB region served first, the 16 KB region reserved for /tmp)
Blocking questions: none
Files scope: specs/SPEC-ram-05-s3-heap-map.md, arch/xtensa_esp32s3/hal/hal_heap_map.c, arch/xtensa_esp32s3/hal/hal_heap.c, arch/xtensa_esp32s3/arch.cmake, arch/xtensa_esp32/arch.cmake, arch/riscv32/arch.cmake, kernel/duneos_kernel/include/duneos/hal_heap_map.h, kernel/duneos_kernel/include/duneos/heap_map.h, kernel/duneos_kernel/include/duneos/chunk_pool.h, kernel/duneos_kernel/include/duneos/tmpfs_store.h, kernel/duneos_kernel/src/vfs_tmp.c, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/Kconfig, kernel/duneos_boot/duneos_boot.c, tests/host/Makefile, tests/host/.gitignore, tests/host/test_heap_map.c, tests/host/test_chunk_pool.c, tests/host/test_tmpfs_store.c, tools/dbt/tests/test_ram05_heap_map.py, tools/dbt/tests/test_ram02_static_ram.py, tests/board/ram05_heap_map.yaml, tests/board/ram05_flash_load.yaml, apps/user/test_audio/test_audio.c, boards/m5stack-cardputer/ram_budget.yaml, boards/lilygo-t-embed-cc1101/ram_budget.yaml, docs/adr/003-memory-caps.md, docs/adr/008-memory-fragmentation.md, docs/adr/034-shell-pipelines-redirection.md, docs/dev/internal-ram.md, project/net-ram-ledger.md, project/roadmap/board-runs-pending.md, ROADMAP.md, CHANGELOG.md, .github/workflows/ci.yml
Depends on: NET-SVC-01 on main (the "before" figures were taken on its branch, and the AP scripts use its `hostapd`). PWR-03 is not a dependency; see Risks.
Delivered when: the verifier approves AC1-AC9, and the orchestrator's headless runs AC10-AC15 pass on the CardPuter, T-Embed, M5Stack Core and Guition. Nothing is merged before those runs pass.
Verified: factory-run-20261223-181410


## Context

**Problem (CardPuter, 2026-12-23).** After the first WiFi use, the largest free internal block falls from 114688 to 71680 B and stays there. About 27 small permanent blocks sit above the memory the WiFi driver gives back: the lwIP stack (3584 B), fourteen 84 B semaphores, a 2048 B `/tmp` chunk, a 608 B supervisor slot and others. Meanwhile 48 KB stays unused until the main heap is full.

**The two regions** (ESP-IDF v6.0.1, `components/heap/port/esp32s3/memory_layout.c:98-103`):

| Region | Exists when | What it is | May hold | Must never hold |
| --- | --- | --- | --- | --- |
| 32 KB, `0x3FCF0000` | data cache is 16 or 32 KB | SRAM bank the cache does not use, on the ordinary data bus; inside `SOC_DRAM_*` and `SOC_DMA_*` (`soc.h:163-164,193-194`) | data, stacks, DMA buffers | code, retention-DMA data (no such capability) |
| 16 KB, `0x3C000000` | data cache is 16 KB (`dcache_kb: 16`, CardPuter only) | half of a 32 KB cache, pinned by `Cache_Occupy_Addr` (`cpu_start.c:784-787`; `Kconfig.cache:84-85`); reached **through the data cache** | data that only task code touches | stacks, DMA buffers, ISR data, anything read during a flash write |

**Why they stay idle.** Both have type `DRAM`, whose capabilities are at medium priority. The main `DIRAM` type is at high priority (`memory_layout.c:70-71`), and the allocator tries each priority in turn (`heap_caps_base.c:142-199`).

**Existing hazard (read from the code, not reproduced).** The 16 KB region advertises `INTERNAL` and `DMA`.
- FreeRTOS and `osal_freertos.c:51-55` ask for stacks with `INTERNAL|8BIT`, so with a full main heap a stack can land at `0x3C00xxxx`. The next flash operation from that task then fails `assert(esp_task_stack_is_sane_cache_disabled())` (`cache_utils.c:55-64,126`), because `esp_ptr_in_dram` is false there.
- A DMA request can also be served from that region, although `esp_ptr_dma_capable` rejects the address (`esp_memory_utils.h:236-239`).

**Prototype B** (32 KB region first, `/tmp` chunks in the 16 KB region), largest block in bytes:

| State | Before | Prototype B |
| --- | --- | --- |
| idle | 114688 | 143360 |
| AP up | 65536 | 108544 |
| AP down | 71680 | 114688 |
| station up (default profile) | 62464 | 108544 |
| station down | 67584 | 114688 |

Every board script passed; the boot-stack margin was 1088-1152 B. Prototype B uses only public headers, but it has three weak points:
- hardcoded addresses;
- a private capability bit (`1<<28`);
- "served first" depends on `heap_caps_add_region_with_caps()` inserting at the list head (`heap_caps_init.c`, `SLIST_INSERT_HEAD`), which is not documented.

It also keeps the hazard, because the 16 KB region remains an `INTERNAL|DMA` last resort.

**DuneOS today.**
- `/tmp` allocates 2048 B chunks from `OSAL_MEM_EXTERNAL`, which is internal RAM without PSRAM (`vfs_tmp.c:58-61`, `osal_freertos.c:570-575`). It refuses a chunk when heap free would fall below `CONFIG_DUNEOS_TMPFS_RESERVE_KB` (32) (`tmpfs_store.h`, `tmpfs_chunk_new`).
- The app arena and the exec pool are 64 KB blocks taken at boot (`supervisor.c:141-159`, `loader.c:1422-1427`). They are too large for the 32 KB region, so they stay in the main heap.
- Reserving a range with `SOC_RESERVE_MEMORY_REGION` already has a precedent: `arch/xtensa_esp32/hal/hal_exec_ram.c:13`.

**Other boards.**
- T-Embed (PSRAM, 32 KB cache by default): has the 32 KB region only.
- Plain ESP32 (M5Stack Core, kincony-A16) and ESP32-P4 (Guition): have neither region.

## Scope

1. **32 KB region first.** On an ESP32-S3 with a 16 or 32 KB data cache, reserve `0x3FCF0000-0x3FCF8000` at link time. Add it back at the very start of `duneos_boot_run()` through `heap_caps_add_region_with_caps()`, with the `DRAM` type's own capabilities at high priority. Never add `EXEC` or `RETENTION`.
2. **16 KB region out of the heap.** On a 16 KB data cache, reserve `0x3C000000-0x3C004000` and never give it back to ESP-IDF. It becomes a fixed pool of 8 chunks of 2048 B, owned by tmpfs, with its free list inside the free chunks. No capability bit is involved, and no other code can obtain this memory.
3. **When a region is full.**
   - 32 KB region full, or request too large for it: the allocator goes on to the main heap, as today.
   - Chunk pool full: `/tmp` falls back to the general heap under the unchanged reserve and exec-args floor rules, then returns `ENOSPC` as today.
   - Pool chunks do not consult the reserve, because they are not heap. They are used first and are reused once freed.
   - `/tmp` keeps its 16 files and gains up to 16320 B of data capacity.
4. **Checks that fail loudly when ESP-IDF changes.**
   - Build time: `#error` when `ESP_IDF_VERSION` is not 6.0.1, with a message naming what to re-verify; static assertions on `SOC_MEMORY_TYPE_NO_PRIOS`, `SOC_DIRAM_DRAM_HIGH`, `SOC_DRAM_HIGH`, `SOC_DMA_HIGH` and `SOC_DROM_LOW`.
   - Boot time: see AC4.
5. **Expressed by chip and cache size only.** The choice follows the target and the existing `dcache_kb`. There is no new board key. Any other chip, or an S3 with a 64 KB cache, gets an empty implementation.
6. **Records.** Addenda to ADR 008, 003 and 034; `docs/dev/internal-ram.md`; both S3 `ram_budget.yaml` files; the ledger; CHANGELOG; ROADMAP. The calibration build's region dump (`hal_heap.c`, `caps_of`) must report the real capabilities of the re-added region.

**Effect on `free`.** The 16 KB leave the INTERNAL total, so INTERNAL free drops by 16384 B less the `/tmp` chunks that move out of the heap. That space was only a last resort, and unsafe for stacks. The WiFi pre-flight (`drv_wifi.c`, 44144 B) stops counting it.

**Launcher + iconcache: no help.** `dbt system size` reports that stage short of **exec pool**, a fixed 64 KB block with the `EXEC` capability. Neither region has that capability and the pool size does not change. A larger main block might allow a larger pool later; that is another spec with its own measurements.

## Acceptance criteria

Host and build (Builder):

- [ ] AC1 — `tests/host/test_heap_map.c` passes on the pure policy. Given a target, a cache size and a region table:
  - S3/16 KB gives both regions; S3/32 KB gives the 32 KB region only; S3/64 KB, ESP32, ESP32-P4 and an unknown chip give none;
  - a table whose address, size or type differs gives none, plus a named reason;
  - the 32 KB plan carries no `EXEC` or `RETENTION`.
- [ ] AC2 — `tests/host/test_chunk_pool.c` passes: exactly 8 chunks from 16384 B; the 9th is refused; a freed chunk is reused; a foreign pointer, a misaligned pointer and a double free are refused without corrupting the list.
- [ ] AC3 — `tests/host/test_tmpfs_store.c` passes with new cases: a pool chunk is granted while heap free is below the reserve; with the pool full, the reserve, the exec-args floor and `ENOSPC` behave as before; each chunk is released to its origin; with no pool, every existing case passes unmodified.
- [ ] AC4 — Boot self-check. Each boot prints one info line with the two regions and the pool size, or one error line `heap map check failed: <reason>`. It verifies that:
  - ESP-IDF's region table matches the constants, and the region was added;
  - a 64 B `INTERNAL` probe lands in `0x3FCF0000-0x3FCF8000`;
  - a DMA probe satisfies `esp_ptr_dma_capable`;
  - no ESP-IDF heap overlaps `0x3C000000-0x3C004000`;
  - a pattern written to the pool reads back.

  If a pool check fails, the pool stays off and `/tmp` uses the heap. If a 32 KB check fails, boot continues. AC1 covers each table-mismatch reason. Boards with neither region print nothing.
- [ ] AC5 — `tools/dbt/tests/test_ram05_heap_map.py` passes. It reads the git index and fails on a planted violation of each rule: the version guard and static assertions are present; only `hal_heap_map.c` and `exec_psram.h` name `0x3C000000`; only `vfs_tmp.c` calls the chunk pool; no private capability bit is defined. `test_ram02_static_ram.py` still passes.
- [ ] AC6 — `python3 tools/dbt.py flash kernel --build-only` exits 0 with no new warning for m5stack-cardputer, lilygo-t-embed-cc1101, m5stack-core, guition-jc4880p443c and kincony-A16. `python3 tools/dbt.py buildall` exits 0.
- [ ] AC7 — Static cost, read with `size -A` before and after and recorded in the spec: `.dram0.data` + `.dram0.bss` grows by at most 128 B on the CardPuter and at most 64 B on every other board; `.iram0.text` does not grow on any board.
- [ ] AC8 — `python3 tools/dbt.py test` passes. `python3 tools/dbt.py test --qemu` passes where it can run; otherwise the hand-back says so. `abi.h` and `meminfo.h` are unchanged (empty `git diff`).
- [ ] AC9 — The records of Scope 6 are written. `test_wiki_is_product_docs.py` passes. The S2a exec-pool row of `dbt system size --profile cardputer-full` is identical before and after, and is quoted in the spec.

Board (orchestrator, headless, base and branch built from the same tree, medians of 3 boots):

- [ ] AC10 — CardPuter, `cardputer-default`, `tests/board/ram05_heap_map.yaml`: `free` in each state, repeated after 6 AP cycles. The script's `expect` patterns encode the minimum largest block, which is prototype B less 4096 B:

  | State | Minimum largest block |
  | --- | --- |
  | idle | 139264 B |
  | AP up | 104448 B |
  | AP down | 110592 B |
  | station up | 104448 B |
  | station down | 110592 B |

  INTERNAL free in each state is at least the base figure less 16384 B less 512 B. After the sixth cycle, free is within 1024 B of the first AP-down reading.
- [ ] AC11 — CardPuter `/tmp`: with the pool in use, writing an 8 KB file changes INTERNAL free by less than 256 B and it reads back intact. A file larger than the pool continues in the heap, then stops with `ENOSPC` at the reserve. After `rm`, free returns to within 256 B.
- [ ] AC12 — CardPuter, `tests/board/ram05_flash_load.yaml`, with the AP up and then with the station up: 5 rounds of a 200 KB write to `/data` and read back, while `/tmp` files in the pool are written, read and compared. In the same run:
  - the display is redrawn;
  - I2S is opened and fed **zero samples only** (no sound; add a `silence` command to `test_audio` if none exists);
  - a file is copied to `/sd` and back.

  No `assert`, `Backtrace`, `CORRUPT HEAP`, `Cache disabled but cached memory region accessed`, `Guru Meditation`, `watchdog`, `Stack canary` or `heap map check failed` appears. AC4's no-overlap check on that boot proves that no stack or DMA buffer from the heap is in the cache-backed region.
- [ ] AC13 — T-Embed, `t-embed-full`: idle, AP up and AP down. Largest block is at least the base figure and INTERNAL free at least base less 256 B in each state; the AC12 load passes. A failure here is settled by Q4 before merge.
- [ ] AC14 — M5Stack Core and Guition: idle INTERNAL free and largest block within 256 B of the base; `smoke.yaml` 8/8; the Core's `exec pool: iram-only` figure is unchanged.
- [ ] AC15 — LEG-37 and regressions:
  - 3 boots on each of the four bench boards reach the shell or launcher with no `previous reset:` line, no watchpoint report, and a boot-stack margin of at least 844 B;
  - on the CardPuter, the residue script, the 20-cycle kill loop, the station script and `smoke.yaml` pass with the prototype's counts (37/37, 96/96, 18/18, 8/8);
  - kincony-A16 gets a "not on the bench" row.

## Out of scope

- Option C (lwIP started first, slots pre-grown, locks created early): 4-6 KB more for about 2 KB at idle, tied to ESP-IDF internals. A follow-up at most.
- Exec pool, arena, captured pool and `/tmp` reserve sizes; WiFi thresholds; `dcache_kb` on any board; patches to ESP-IDF.
- `abi.h`, `duneos_meminfo_t`, exported symbols, bspgen-generated files.
- Moving anything other than `/tmp` chunks into the 16 KB region.

**Builder rules.** Never run `git reset`, `git restore`, `git checkout -- <path>`, `git stash` or `git commit --amend`. Never create or remove a worktree or a clone. Never commit or restore `dependencies.lock`. Every cycle runs with `--no-ship`. Commit before running tests that read the index. `docs/` is product documentation: no ticket IDs. No builds under `/tmp`. No serial port.

## Risks

- **ESP-IDF upgrade.** The build stops on purpose until someone re-verifies the map. A changed insertion order is caught by the AC4 probe.
- **Light sleep.** `rtc_cntl_hal.c:97,101` invalidates the whole data cache after a CPU power-down when tag retention is off, which would wipe the pool. Nothing on `origin/main` enters light sleep. The ADR 008 addendum must say that a light-sleep change has to clear or retain the pool.
- **Cache-off access.** A tmpfs access from an ISR, or a pool pointer handed to a driver, would fault only during a flash write. Chunks are only copied by task code under the tmpfs mutex; AC5 keeps the pool private to `vfs_tmp.c`, and AC12 exercises it.
- **Carry-over of the prototype figures.** The map differs from prototype B by removing the 16 KB last resort. The largest-block figures are expected to hold, but AC10 decides.
- **Less last-resort memory.** With an empty `/tmp`, up to 16 KB is unavailable to anything else. A workload that today survives only by using it would get `ENOMEM` earlier.
- **LEG-37.** Every image changes (boot sequence and tmpfs), including boards with neither region.

## Open questions

- Q1 (**blocking**, owner) — Is this memory map approved: the 32 KB region served first on every ESP32-S3 with a 16 or 32 KB cache, and the 16 KB region reserved for `/tmp`?
  - (a) Yes, as specified. Recommended: it gives the large-block gain and removes the stack hazard. INTERNAL free shows up to 16 KB less.
  - (b) Prototype B unchanged: `free` stays the same, the hazard stays.
  - (c) The 32 KB region only: the hazard stays, and `/tmp` chunks still sit in the general heap.
- Q2 — Should the unused part of the 16 KB pool be lent to plain `malloc` when everything else is full (never to stacks or DMA)?
  Default: no. It needs a private capability bit and a heap control block (7 chunks instead of 8), for memory reached only at exhaustion.
- Q3 — Should `free` show the pool?
  Default: no. A new field would change the ABI struct; the boot line and `docs/dev/internal-ram.md` state it.
- Q4 — What if the T-Embed does worse with the 32 KB region first?
  Default: restrict the rule to boards without PSRAM and record the figures. The T-Embed's largest block is not its limit.
- Q5 — Build before NET-SVC-01 merges?
  Default: no. Otherwise AC10's minimums do not apply, and both the scripts and the base figures must be redone with `ap_smoke`.

## Orchestrator note (2026-12-23)
- Owner approved Q1 (a). Every other default is kept, except Q5: this branch starts from e1c8afcf, the integration base that already holds NET-SVC-01 with the whole unmerged chain, so AC10's scripts exist here. "The base" in the board criteria is that commit.
- Prototype to read, not to copy: `/home/naej/repos/DuneOS.harness-wt/_tmp/heapfrag/patches/`, given here as `.harness/rec/heapfrag/` (git-ignored).
- `/tmp` on this base is served by the attribute and tmpfs code LINUX-04 and LINUX-02 touched: read it as it stands here, not on main.
- FLASH-LOOKUP-01 and LINUX-03 are built on the same base at the same time: keep diffs in shared files small, and stay out of `vfs_lfs.c` and `apps/system/`.
- The CardPuter is out of reach until the owner is back: AC10 to AC12 wait for it. Never create or remove a worktree or a clone. Board runs are the orchestrator's.

## Builder record (2026-12-23)

- **AC7, static cost (CardPuter, from the objects of `build-m5stack-cardputer`).** `hal_heap_map.c.obj` holds 9 B of `.bss` (`s_flags`, `s_error`, `s_added_caps`, 12 B aligned) and no `.data`; `vfs_tmp.c.obj` gains `s_pool`, 16 B of `.bss`. Growth of `.dram0.data` + `.dram0.bss`: 28 B on the CardPuter (bound 128 B). The same code on the other boards adds the 12 B of `hal_heap_map.c` only plus the 16 B pool header: 28 B (bound 64 B). `.iram0.text` does not grow: every new function is `.text.<name>` of a normal component (flash), none is `IRAM_ATTR`. No before/after `size -A` of the whole image could be taken: the baseline tree was not built before the first edit, and only the CardPuter can be built under this cycle's rules (`.duneos_board` is not touched).
- **AC9, S2a exec-pool row of `dbt system size --profile cardputer-full`, apps built by `buildall`:** `exec pool need 66868 B of 61440 B, short by 5428 B in S2a background (launcher + iconcache)`, largest contributors `usb_shell 23344 B, launcher 20244 B, iconcache 19108 B`. Nothing that feeds it changed: `boards/m5stack-cardputer/ram_budget.yaml` differs by comment lines only (`exec_pool.value` is 65536 before and after) and no app other than `test_audio` (not in that profile) was touched.
- **AC6/AC7, boards not built (unsatisfied here).** The T-Embed (`lilygo-t-embed-cc1101`), `m5stack-core`, `kincony-A16` and `guition-jc4880p443c` kernels were not built, and no whole-image before/after `size -A` exists for any board: `dbt flash kernel` has no board option, CMake and dbt read only `.duneos_board`, and editing it is forbidden in this cycle. `xtensa-esp32s3-elf-size` is not on the allowed PATH here, so the CardPuter whole-image `size -A` is not recorded either. Their builds, and the AC7 before/after, must run where the board can be selected.
- **AC8:** `abi.h` and `meminfo.h` are untouched. `test --qemu` was not run because `.duneos_board` names a physical board.
- **Note.** `test_net_core_02a` fails on the uncommitted `boards/` changes (the T-Embed and CardPuter `ram_budget.yaml` comments); no code change.
- **INTERNAL free.** ESP-IDF 6.0.1 already counts the 32 KB bank in INTERNAL (DRAM type, medium priority) and `heap_caps_get_free_size` ORs every priority, so re-adding it at high priority changes the order, not the total. Only the CardPuter's 16 KB half-cache changes the INTERNAL total (down). The T-Embed's INTERNAL free is unchanged.
- **Deviations.** (1) `heap_map.h` takes the two window addresses from its caller, so `0x3C000000` appears in `hal_heap_map.c` and `exec_psram.h` only, as AC5 asks. (2) Files outside the Files scope that had to change for a gate: `project/port-inventory.md` (two new rows, `dbt port-inventory --check`), `tools/dbt/tests/test_riscv_arch_cmake.py` (the headless HAL set gains the empty `heap_map`), `tests/host/stubs/hal_heap_map_none.c` and the Makefile rules of the four host suites that compile `vfs_tmp.c` or the boot core, `docs/dev/kernel-internals.md` (one table cell). (3) `ops()` of `test_tmpfs_store.c` names its two new fields (`NULL, NULL`) because `-Wextra -Werror` refuses a positional initializer that leaves them out; the existing cases are untouched. (4) The T-Embed, Core, Guition and kincony-A16 kernels were not built here (only the CardPuter board can be selected); the empty implementation was compiled for the plain ESP32 and RISC-V case with `gcc -fsyntax-only` against an empty `sdkconfig.h`.

## Orchestrator record (2026-12-23), tree cbaaeac5
- AC6: the five kernels build (CardPuter, T-Embed, M5 Core, Guition: 0 warnings; kincony-A16: 3, the ones main has).
- AC7: static RAM of the CardPuter against the base's build: objects +33 B, heap start +16 B; no IRAM change.
- AC8: host suites rc 0, pytest 4479 passed, 0 failed.
- AC14, M5Stack Core, three boots each: `MemFreeBytes` 151872 against 151888 on the base (-16 B), largest block 108 kB on both, exec pool unchanged. The boot-stack peak is 4292 B against 4164 (margin 1340 B): 128 B more on every board, to be watched on the CardPuter.
- Open: AC10 to AC13 and AC15 on the CardPuter and the T-Embed, the Guition.

## Board run, CardPuter (orchestrator, 2026-12-23), tree 8f2d5bfd

Profile: `cardputer-default` plus the test bins, station points on the saved network instead of `net-ram-peer`.

| state | base e1c8afcf, largest | minimum | RAM-05, largest |
| --- | --- | --- | --- |
| idle | 112 kB | 136 kB | 140 kB |
| AP up | 68 kB | 102 kB | 106 kB |
| AP down | 74 kB | 108 kB | 112 kB |
| station up | 61 kB | 102 kB | 108 kB |
| station down | 72 kB | 108 kB | 112 kB |
| AP cycles 1 to 6, up / down | 58 / 64 kB | 102 / 108 kB | 104 / 110 kB |

- AC10, AC11: `ram05_heap_map.yaml` 82/82 on two cold boots after the script fixes below. INTERNAL free after `rm` is back to its value.
- AC11 as written (an 8 KB file, less than 256 B) is not met and cannot be on this board: the pool has 8 chunks and 4 are held at idle (three `/tmp/state` files and the exec args), so an 8 KB file, 5 chunks, takes one from the heap. A 4 KB file changes INTERNAL free by 0 B.
- `/tmp` filled to the reserve: a 90112 B file, the shell refuses the rest and keeps the file, 159376 B free again after `rm`, on four runs. The base tree lost its USB port at this step on both of its runs; not investigated.
- AC12: `ram05_flash_load.yaml` 313/313.
- Smoke 8/8 three times, boot stack peak 4464 of 5632 B.
- Script fixes: the shell's own message for a full `/tmp`; at most 32 words in a `for`; the heap map line is read at the start (the ring no longer holds it at the end); the AP cycles are compared with the reading after the first station use, which keeps about 1.6 KB once (base: 9.8 KB); a 4 KB file for the pool measurement.

## Board run, Guition JC4880P443C (orchestrator, 2026-12-23), `guition-jc4880p443c-default`

| cold boot, 30 s idle, twice each | base e1c8afcf | 8f2d5bfd |
| --- | --- | --- |
| INTERNAL free | 447407 B | 447391 B |
| largest block | 360 kB | 360 kB |
| smoke | 8/8 ×3 | 8/8 ×3 |

AC14 is met on this board: 16 B of difference, 256 B allowed. Open: AC13 on the T-Embed.

## Board run, T-Embed (orchestrator, 2026-12-23), `t-embed-full` plus test bins

| | base e1c8afcf, two boots | this branch, one boot |
| --- | --- | --- |
| idle: largest / INTERNAL free | 172 kB / 253759, 253791 B | 200 kB / 249799 B |
| AP up | 122 kB / 202851 B | 148 kB / 199399 B |
| AP down | 132 kB / 247783, 247803 B | 156 kB / 243783 B |

- The load script passes, 314/314; smoke 8/8 ×3; margin 1036 B. The second boot was not measured (dbt refused the port while another board was in ROM mode).
- **AC13 is not met.** The largest block grows by 24 to 28 kB, but INTERNAL free falls by 3.4 to 4.0 kB in every state; 256 B are allowed. MemTotal is the same.

## Round 2 (orchestrator, 2026-12-23): settle AC13
1. Find what takes the 3.4 to 4.0 kB on the T-Embed, from the code and the link maps (allocator headers of a region added at run time, an allocation that prefers internal RAM when it fits, a static buffer). State it with its evidence, or say it is not found. A temporary boot log for the orchestrator to run is fine.
2. If it can be removed without losing the gain in largest block, do it. Otherwise apply Q4's default: the rule holds on boards without PSRAM only, and the T-Embed's image is the base's (`.data` + `.bss` and the heap registration unchanged), covered by `test_heap_map.c`.
3. Nothing changes for the CardPuter, whose runs passed: same regions, same pool, same boot line.
- Never touch a serial port or a board. Never run git reset, git restore, git checkout -- <path>, git stash, git commit --amend, rm -f. Nothing under /tmp. Never commit dependencies.lock or .duneos_board.

### Builder record, round 2
- **Cause: not found.** Read against ESP-IDF 6.0.1, the code adds almost nothing on the T-Embed:
  - `heap_caps_add_region_with_caps()` (`heap_caps_init.c:274-332`) allocates one `heap_t` (a few tens of bytes) and registers the region with `multi_heap_register()`, whose TLSF control block (`tlsf.c:30-57`, sized from the 32 KB pool) is the same one the boot-time registration of that region already paid, so the control block is not a second cost.
  - The two regions of the table are not adjacent to a region of their own type, so the boot-time coalescing (`heap_caps_init.c:115-127`) does not apply to either build.
  - `.data` + `.bss` grows by 28 B (Builder record), so no static buffer.
  - The PSRAM DMA pool (`esp_psram_extram_reserve_dma_pool`, `esp_psram.c:552-578`) is taken at startup, before `hal_heap_map_init()`, in both builds.
  - No DuneOS allocation chooses internal RAM from a free-size or largest-block reading (the readings in `supervisor.c`, `loader.c`, `drv_wifi.c` only log or gate WiFi).
  None accounts for 3.4 to 4.0 kB, a figure that also moves by 0.5 kB between states, which a one-off allocator header would not. Finding it needs a boot log of `heap_caps_walk_all()` per heap (start, size, free, caps) on both trees, which was not run (no board access); that comparison is the open item if the largest-block gain on PSRAM boards is wanted later.
- **Q4's default applied.** `heap_map_input_t` gains `psram`; `heap_map_plan()` returns `-ENOTSUP` for it, so a PSRAM board takes neither region. `hal_heap_map.c` passes `CONFIG_SPIRAM` and no longer emits its `SOC_RESERVE_MEMORY_REGION` rows on such a board: the T-Embed's heap registration and its reserved ranges are the base's, and it prints no heap map line. What remains of the new code on that image is the 12 B of `hal_heap_map.c` and the 16 B pool header of `vfs_tmp.c`, both `.bss`. Covered by `test_a_psram_board_gets_none` (`tests/host/test_heap_map.c`).
- **AC13 on the T-Embed** is therefore met by identity of the heap map, not by a figure: the orchestrator re-measures INTERNAL free (within 256 B of the base) after building. The CardPuter (no PSRAM) takes the same code path as before: same regions, same pool, same boot line.
- ADR 008, `docs/dev/internal-ram.md`, the T-Embed `ram_budget.yaml` and the ledger say so.
