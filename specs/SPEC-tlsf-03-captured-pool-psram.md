Status: DELIVERED
Blocking questions: none
Files scope: kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/captured_pool.c, kernel/duneos_kernel/include/duneos/captured_pool.h, kernel/duneos_kernel/src/app_heap.c, kernel/duneos_kernel/include/duneos/app_heap.h, kernel/duneos_kernel/include/duneos/libdune.h, libdune/src/libdune_mem.c, apps/user/qemu_captured/**, tools/dbt/qemu.py, tools/dbt/tests/**, tests/host/**, docs/**, ROADMAP.md, CHANGELOG.md, CLAUDE.md, .github/workflows/ci.yml, .duneos_board, .duneos_idf, .duneos_port
Depends on: SPEC-shell-02-captured-stdout-fd
Priority: 2

# SPEC — TLSF-03: the captured pool on PSRAM boards

## Context

- TLSF-02 (`specs/SPEC-tlsf-02-captured-pool.md`) lends one fixed pool to the shell's slot for each captured run, and resets it when the run ends (`duneos_supervisor_captured_enter` / `captured_pool_return` in `kernel/duneos_kernel/src/supervisor.c`, `captured_pool.c`). The pool is carved by `captured_pool_init()` from the app arena. That code, and `app_arena_init()`, are guarded by `#if !defined(CONFIG_SPIRAM) && CONFIG_DUNEOS_APP_ARENA_KB > 0`. As a result, PSRAM boards carve no pool, `duneos_cappool_lend` returns `-ENOMEM`, and the run allocates through `osal_mem_alloc(OSAL_MEM_ANY)` (that is, `MALLOC_CAP_DEFAULT`).
- Measured on the T-Embed board (scratch log `t_br1.log`). A captured `leaky` bin leaks 3×1 KiB, then runs `malloc(32768)`. The 32 KiB request succeeds and lands in PSRAM (`0x3c110ec8`). The leak addresses advance by about 35.8 KB on every run (`0x3c1102bc`, then `0x3c118ecc`, …), so roughly 36 KB of PSRAM is lost per run and never reclaimed. On the CardPuter (`m_leak.log`) the leak addresses are identical on every run and `malloc(32768) -> 0`.
- Owner ruling 2026-12-13: on PSRAM boards, captured apps must also get the fixed shared pool, so leaks are reclaimed.
- Classification trap: `duneos_app_heap_classify()` (`app_heap.c`) returns ORPHAN for a pointer that is in no live pool only when that pointer is inside the **arena** range. PSRAM boards have no arena (`arena_size == 0`). If the pool lives outside the arena, a captured pointer kept past the run would therefore classify as GENERAL and go to `osal_mem_free`, which frees the inside of a `multi_heap` block and corrupts the heap. On the CardPuter this cannot happen because the pool sits inside the arena.
- Spawned pools on PSRAM boards already come from internal RAM (`duneos_supervisor_arena_alloc`, which falls back to `OSAL_MEM_INTERNAL`). `OSAL_MEM_EXTERNAL` maps to `MALLOC_CAP_SPIRAM|8BIT` when `CONFIG_SPIRAM` is set (`osal_freertos.c` `mem_caps`).
- Today the PSRAM fallback is documented in four places that this spec must correct, all in the same change (Hard-Won Lesson "correct a wrong claim everywhere"):
  - the Kconfig help text of `DUNEOS_CAPTURED_POOL_KB`;
  - the "Captured app contract" in `libdune.h` (item 2);
  - `docs/dev/kernel-userspace-boundary.md:100`;
  - CLAUDE.md's captured-pool lesson. `qemu_captured.c`'s `pool_expected()` asserts the fallback.
- The QEMU bench has a PSRAM board (`esp32s3-qemu-psram`), and CI runs `qemu-smoke` on it.
- Neither ADR 008 nor ADR 016 has a PSRAM addendum yet.

## Scope

1. On a `CONFIG_SPIRAM` board, carve the captured pool once at boot, with no app arena. By default it lives in PSRAM and is 32 KiB (Q1, Q2). The lend, reset and take-back cycle is TLSF-02's, unchanged.
2. Classification: a pointer inside the captured pool range classifies as ORPHAN whenever the pool is not lent to the caller, whether or not an arena exists.
3. A pure, host-testable selection of where the pool comes from: arena, external, or none.
4. The CardPuter (no PSRAM) path stays observably unchanged: same size (8 KiB), same source (the arena, carved first), same boot klog line, same `qemu_captured` transcript on `esp32s3-qemu`.
5. `qemu_captured` expects the pool on both QEMU boards.
6. Docs updated in the same change: the ADR 008 and ADR 016 addenda, CLAUDE.md, the `libdune.h` contract, `docs/dev/**`, ROADMAP (a TLSF-03 row plus a board-run row), and CHANGELOG.

## Acceptance criteria

- [ ] AC1 — Pool selection. A pure function in shipped kernel source, free of ESP-IDF headers, decides the pool source from (PSRAM present, arena size, requested size). A new case in `tests/host/test_captured_pool.c` (built by `make -C tests/host test`) asserts each of these:
  - no PSRAM and arena ≥ 4× request → arena;
  - no PSRAM and arena < 4× request, or arena 0 → none;
  - PSRAM → external;
  - request 0 → none on both board kinds.
- [ ] AC2 — Classification without an arena. In `test_captured_pool.c`, with arena `{0,0}` and a pool at a PSRAM address (e.g. `0x3C110000`, 32 KiB):
  - while the pool is lent, a pointer inside it classifies POOL;
  - after `duneos_cappool_take_back`, the same pointer classifies ORPHAN, through both the owned path and the unowned path;
  - a pointer outside the pool classifies GENERAL.

  The existing TLSF-02 cases pass unmodified.
- [ ] AC3 — Kconfig. `DUNEOS_CAPTURED_POOL_KB` defaults to 32 when `SPIRAM` is set and stays at 8 otherwise. The help text no longer says PSRAM boards skip the pool. Verified by building both boards: `build/config/sdkconfig.h` holds `CONFIG_DUNEOS_CAPTURED_POOL_KB 32` for `lilygo-t-embed-cc1101` and `8` for `m5stack-cardputer`.
- [ ] AC4 — Build gate. `python tools/dbt.py flash kernel --build-only` passes with no new warning for `m5stack-cardputer` and for `lilygo-t-embed-cc1101`. The CI `kernel` matrix is green on every board it builds.
- [ ] AC5 — QEMU, PSRAM board. On `esp32s3-qemu-psram`, `qemu_captured` takes the pool path, not the fallback branch:
  - an over-pool request is refused;
  - the leak shows in the slot's `heap_used` during the run;
  - the slot has no pool after the run, by return and by `duneos_exit` alike;
  - repeated leaking runs leave the pool's backing heap where they found it.

  Verified by the CI `qemu-smoke` job for that board and by a `tools/dbt/tests/test_qemu.py` case that matches the PSRAM transcript.
- [ ] AC6 — QEMU, no-PSRAM board unchanged. The `esp32s3-qemu` transcript and its existing `test_qemu.py` matcher pass with no change to the expected lines.
- [ ] AC7 — Boot visibility. On a PSRAM build the kernel logs `captured pool: <N> KB @ <addr>`, the same format as today. If the boot carve fails, it logs one `klog_w` and runs captured apps on the kernel heap, as today's fallback does (Q3).
- [ ] AC8 — No ABI change. `git diff main -- kernel/duneos_kernel/include/duneos/abi.h` is empty. The diff touches no field of `duneos_meminfo_t` or of the API table, and adds no new manifest field.
- [ ] AC9 — Gates. `make -C tests/host test` and `python -m pytest tools/dbt/tests -q` are green. If the CI test-count floor is raised, `ci.yml` records the reason.
- [ ] AC10 — Docs, same change.
  - `grep -rn "PSRAM boards" kernel docs CLAUDE.md libdune` returns no line that claims the captured run falls back to the kernel heap on PSRAM boards.
  - ADR 008 (Pillar 3) and ADR 016 each carry a dated "TLSF-03" addendum stating where the pool lives on PSRAM boards and how large it is.
  - CLAUDE.md's captured-pool lesson and the `libdune.h` contract item 2 state the per-board size.
  - ROADMAP has a TLSF-03 row, plus a line in the board-run table.
  - CHANGELOG has an entry.

## Out of scope

- bspgen-generated files and `boards/*/board.yaml`.
- Any ABI or `duneos_meminfo_t` change. Exposing PSRAM free in `free` is out of scope (Q5).
- A new manifest field.
- Spawned-app pools on PSRAM boards (they stay internal), and the app arena (it stays disabled under `CONFIG_SPIRAM`).
- `kernel/duneos_loader/src/loader.c`: no change is expected. Its `CONFIG_SPIRAM` data-pool path is unrelated.
- The captured stdout fd handling owned by SPEC-shell-02. This spec does touch `supervisor.c` (pool carve and classification only), so it merges after SPEC-shell-02 and rebases onto it; it must not edit the captured stdout/fd code.

## Risks

- **Regression for captured apps on T-Embed that relied on unbounded PSRAM malloc.**
  - Every `apps/system/bin/*` declares no `heap_size`, and neither do `bqinfo`, `bqprov`, `tcp_client`, `uart_echo` and `g_shell`.
  - A captured app that allocates more than 32 KiB now gets NULL/ENOMEM. One example: a gfx BUFFERED back-buffer, which needs `w*h*2` bytes.
  - Mitigation is the existing one: declare `heap_size` and the app is spawned. The Builder must grep the captured apps for large allocations and report them.
- **Heap corruption if AC2 is missed.** This is the arena-less classification trap. A kept pointer then reaches `osal_mem_free`, and the failure surfaces later and somewhere else (the LEG-37 pattern).
- **DMA.** Pool memory in PSRAM is not DMA-capable. Captured mallocs on T-Embed already land in PSRAM today (`0x3c11…`), so a PSRAM pool does not change what an SPI or display write receives. The kernel SPI path goes through ESP-IDF `spi_master` (`hal_spi.c`), which is expected to bounce buffers that are not DMA-capable. Nothing in the repo verifies that bounce; Q4 covers it.
- **Shell allocations.** While the pool is lent, every allocation owned by the shell's slot (its threads included) is served from the pool and dies with the run, exactly as on the CardPuter. Outside a run, the shell's allocations stay on the general heap. No shell change is expected.
- **Stack depth (LEG-37).** The carve and classify changes must not add frames on the `multi_heap_*` paths. The `always_inline` and `noinline` choices in `supervisor.c` stay as they are.
- **Memory cost.** About 32 KiB of 8 MB PSRAM on T-Embed. Zero cost to internal RAM by default.

## Open questions

- Q1 — Where does the pool live on PSRAM boards? (a) PSRAM, with `OSAL_MEM_EXTERNAL`; (b) internal RAM.
  Default: (a). Internal RAM is the scarce resource on T-Embed (about 133 KB free with WiFi, plus exec and DMA needs). Captured mallocs already go to PSRAM today, so this changes nothing for DMA or speed.
  Answer: (a). Internal RAM is the scarce resource on T-Embed (about 133 KB free with WiFi, plus exec and DMA needs). Captured mallocs already go to PSRAM today, so this changes nothing for DMA or speed. (default applied automatically)
- Q2 — Size on PSRAM boards? (a) 32 KiB, keeping the existing `range 0 32`; (b) 8 KiB, identical to the CardPuter; (c) 64 KiB or more, which needs a wider range.
  Default: (a), as `default 32 if SPIRAM`. It gives more room where memory is plentiful, keeps the Kconfig range, and still refuses the `leaky` 32 KiB request deterministically (3 KiB already leaked plus TLSF overhead).
  Answer: (a), as `default 32 if SPIRAM`. It gives more room where memory is plentiful, keeps the Kconfig range, and still refuses the `leaky` 32 KiB request deterministically (3 KiB already leaked plus TLSF overhead). (default applied automatically)
- Q3 — What if the PSRAM carve fails at boot? (a) No pool: one `klog_w`, and the kernel-heap fallback as today; (b) retry in internal RAM.
  Default: (a). It is the current, documented behaviour, and it never spends internal RAM silently.
  Answer: (a). It is the current, documented behaviour, and it never spends internal RAM silently. (default applied automatically)
- Q4 — Should DMA-capable memory be guaranteed to captured apps? (a) No: they keep using driver `write()` paths, and ESP-IDF bounces; (b) carve the pool with DMA caps.
  Default: (a). DMA-capable PSRAM is not guaranteed, and an internal DMA pool contradicts Q1. Record the assumption in the ADR 016 addendum.
  Answer: (a). DMA-capable PSRAM is not guaranteed, and an internal DMA pool contradicts Q1. Record the assumption in the ADR 016 addendum. (default applied automatically)
- Q5 — Should PSRAM free be exposed in `duneos_meminfo_t` or in `free` so drift can be observed?
  Default: no. That is an ABI change and out of scope. The board run proves reclaim through identical leak addresses and the over-pool NULL.
  Answer: no. That is an ABI change and out of scope. The board run proves reclaim through identical leak addresses and the over-pool NULL. (default applied automatically)
- Q6 — Should the `leaky` board-run bin be committed (for example as `apps/user/test_captured_leak`)?
  Default: no. The run uses the same scratch bin as TLSF-02's run (3×1 KiB leaked, then `malloc(32768)`, printing each address). `qemu_captured` remains the in-repo proof.
  Answer: no. The run uses the same scratch bin as TLSF-02's run (3×1 KiB leaked, then `malloc(32768)`, printing each address). `qemu_captured` remains the in-repo proof. (default applied automatically)

## Board run (post-merge)

Owner decision 2026-12-13: this spec merges on green CI, and the board run below happens afterwards in a grouped hardware session. Its result is recorded in the TLSF-03 ROADMAP row, which stays "board run open" until then. The run is not an acceptance criterion of the build cycle: the verifier reports it as pending, never as failed. The usual LEG-37 conditions apply: no stack-overflow or end-of-stack watchpoint report, and no watchdog reboot.

- [ ] MANUAL (post-merge) — **T-Embed**, after flashing the new kernel:
  - boot klog shows `captured pool: 32 KB @ 0x3c…`;
  - run the captured `leaky` bin 5 times;
  - every run prints the same three leak addresses, and `malloc(32768)` returns `0` (or, if Q2 is answered with a pool larger than 32 KiB, an address inside the pool, identical on every run);
  - the shell prompt returns each time without a shell restart, and `run test_crash` also returns to the prompt;
  - `free` shows INTERNAL free and low-water unchanged across the five runs.

  **CardPuter**:
  - the same 5 runs give output identical to `m_leak.log` (fixed addresses, `malloc(32768) -> 0`);
  - boot klog still shows `captured pool: 8 KB`.

  The run is recorded in the TLSF-03 ROADMAP row with the date and both boards.

## Roadmap record

Moved from `ROADMAP.md`, where the entry keeps its first sentences. Nothing was removed.

### TLSF-03 — the captured pool on PSRAM boards

Full ROADMAP text:

- [x] **TLSF-03 — the captured pool on PSRAM boards**: **DONE — board run 2026-12-14 (main `fc8c2e7`)**: T-Embed 32 KiB pool in PSRAM, CardPuter 8 KiB unchanged, leaks reclaimed on both ([spec](specs/SPEC-tlsf-03-captured-pool-psram.md)). PSRAM boards carve the TLSF-02 pool too: 32 KiB from PSRAM (`CONFIG_DUNEOS_CAPTURED_POOL_KB`, `default 32 if SPIRAM`), where a leaking captured run used to lose about 36 KB of PSRAM each time. `duneos_cappool_source()` picks arena / external / none; a captured pointer kept past the run classifies ORPHAN even with no arena. The CardPuter path is unchanged (8 KiB, arena). A captured app that needs more than 32 KiB on a PSRAM board declares `heap_size`.

