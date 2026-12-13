Status: DELIVERED
Blocking questions: none
Files scope: kernel/duneos_kernel/**, kernel/duneos_loader/**, libdune/**, apps/system/shell_core/**, apps/user/qemu_*/**, tools/dbt/qemu.py, tools/dbt/tests/**, tests/host/**, docs/adr/008-memory-fragmentation.md, docs/adr/016-captured-app-exit.md, docs/qemu-test-bench.md, docs/dev/**, ROADMAP.md, CLAUDE.md, .duneos_board, .duneos_idf, .duneos_port
Depends on: SPEC-tlsf-01-pool-ownership
Priority: 3
Delivered when: criterion 7 holds on hardware — a leaking captured bin and `run test_crash` return to the shell prompt without restarting the shell and without growing the heap, on both T-Embed and CardPuter (LEG-37).
Verified: factory-run-20261213-122405

# SPEC — TLSF-02: a per-run pool for captured apps

**Read this first.** TLSF-01 gave every *spawned* app that declares `heap_size` its own pool, served
by the kernel, with ownership and free-classification correct across pthreads. **Captured** apps —
the ones the shell runs inside its own task (ADR 016, no new FreeRTOS task) — were explicitly left
out: a captured bin still `malloc`s from the global kernel heap (the "Captured app contract" in
`libdune.h`, and CLAUDE.md's Hard-Won Lessons). TLSF-02 closes that last Phase-20 gap. It is
**design-open**: the two blocking questions below must be settled before build, because the captured
contract was deliberately built around *not* having a pool.

## Goal

A captured run's allocations are served from, and freed back to, a pool that is reclaimed whole when
the run ends — so a captured app that leaks or misbehaves cannot grow or fragment the kernel heap,
the same guarantee spawned apps already have. The captured-app contract in `libdune.h` is updated to
match whatever this spec decides (it currently *requires* "free what you malloc" precisely because
there is no pool to reclaim).

## Context (state on `main`)

1. **How a captured run works.** `duneos_loader_run_captured` (`loader.c`) installs a `setjmp`
   checkpoint and runs `app_main` in the **shell's** task; `duneos_exit` longjmps back (ADR 016,
   EXIT-01). `api_pthread_create` returns `EPERM` in captured mode. The run has no slot of its own and
   no `heap_handle`.
2. **Where captured `malloc` goes.** `slot_by_task(current)` finds the shell's slot. The shell
   declares no `heap_size`, so its slot has `heap_handle == NULL`, so the allocation falls to
   `heap_caps_*(MALLOC_CAP_DEFAULT)` — the global kernel heap (`supervisor.c`). Frees from the
   captured run go to the same heap. Nothing is reclaimed at `duneos_exit` beyond what the app freed
   itself.
3. **Why it was left out.** A captured run shares the caller's task; it was cheaper to document three
   contract rules (no pthread, free what you malloc, close what you open) than to carve and swap a
   pool for a run that borrows another task. TLSF-01's per-task pool lookup keys on the task handle,
   and the captured run's task **is** the shell's — so the naive "pool per task" model cannot tell a
   captured allocation from a genuine shell allocation.
4. **The shell dispatches to spawned when `heap_size > 0`.** `shell_core` already spawns (own task,
   full contract lifted) any app whose manifest declares `heap_size`; only `heap_size == 0` apps are
   captured. So TLSF-02 concerns exactly the captured path.

## Open questions

- Q1 — Where does the captured pool come from, and when? Options:
  (a) carve a fixed-size captured pool from the boot-reserved app arena once, reused for every
  captured run, reset (not freed) between runs; (b) allocate a pool per captured run sized from a new
  optional manifest field (e.g. `captured_heap_size`), freed at `duneos_exit`; (c) no pool — instead
  track the captured run's allocations in a per-run list and free the stragglers at `duneos_exit`
  (ownership without a separate heap). *Planner's lean:* (a) — one arena carve, deterministic, no new
  manifest field, matches ADR 008's "pool, reset between uses" shape.
  Answer: (a) a fixed-size captured pool carved once from the boot-reserved app arena, reused for every captured run and reset (not freed) between runs; no new manifest field.
- Q2 — How is a captured allocation distinguished from a genuine shell allocation, given both run
  in the shell's task? Options: (a) a thread-local/"captured-active" flag set by
  `run_captured` around `app_main`, consulted by the allocator; (b) a dedicated captured heap handle
  swapped into the shell slot for the duration of the run and swapped back at longjmp (including on
  the `duneos_exit` path). *Planner's lean:* (b) — it reuses the existing `heap_handle`-on-slot lookup
  and the free-classification TLSF-01 already built, instead of adding a parallel path.
  Answer: (b) a dedicated captured heap handle swapped into the shell slot for the duration of the run and swapped back on return, including the duneos_exit longjmp path; reuses TLSF-01's heap_handle-on-slot lookup and free classification.

## Acceptance criteria

1. A captured app's `malloc`/`calloc`/`realloc` is served from the captured pool, not the global
   kernel heap; a host test proves the classification (reuse TLSF-01's `app_heap` host harness).
2. At `duneos_exit` (both the normal return and the longjmp crash path), the captured pool is reset
   and the shell slot's own heap handle restored — a captured app that deliberately leaks N bytes leaves the kernel heap unchanged
   across repeated runs (asserted by a QEMU bench app, sibling of `qemu_calloc`).
3. A free of a captured-pool pointer never reaches `heap_caps_free`, and a genuine shell allocation
   made outside a captured run is unaffected.
4. The "Captured app contract" block in `libdune.h` and the CLAUDE.md Hard-Won Lessons entry are
   updated to match the chosen model (if the pool reclaims on exit, the "free what you malloc" rule
   softens accordingly — state the new contract exactly).
5. No ABI bump and no new manifest field (Q1 answer (a)).
6. `make -C tests/host test`, `python -m pytest tools/dbt/tests -q`, and `dbt qemu` (both qemu boards)
   green; four-board `dbt buildall` clean.
7. **LEG-37 two-board hardware gate**: `run test_crash` / a leaking captured bin returns to the shell
   prompt without restarting the shell and without growing the heap, on T-Embed and CardPuter. Do not
   merge on green CI alone.

## Notes

- The captured pool is carved first from the app arena (64 KiB default): spawned apps share 8 KiB less, so on a no-PSRAM board they reach the general-heap fallback earlier (ADR 008). PSRAM boards carve no pool and keep the kernel heap; `qemu_captured` expects exactly that there.
