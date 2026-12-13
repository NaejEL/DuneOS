Status: DELIVERED
Blocking questions: none
Files scope: kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/app_heap*.c, kernel/duneos_kernel/include/duneos/app_heap*.h, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/include/duneos/api.h, kernel/duneos_kernel/include/duneos/libdune.h, libdune/src/libdune_mem.c, tests/host/**, apps/user/qemu_calloc/**, tools/dbt/qemu.py, tools/dbt/tests/test_qemu.py, docs/adr/008-memory-fragmentation.md, ROADMAP.md, CLAUDE.md, specs/SPEC-tlsf-01-pool-ownership.md, apps/user/test_pthread/**, specs/SPEC-tlsf-01-pool-ownership.md, docs/qemu-test-bench.md, tests/host/.gitignore, docs/adr/009-driver-boundary.md, .github/workflows/ci.yml
Depends on: SPEC-perm-03-console-vfs-paths
Priority: 2

# SPEC — TLSF-01: an app's allocations, its pthreads' included, stay in its own pool
**Read this first.** The need is based on a claim that is out of date. ROADMAP.md:126 says the app's `malloc()` "calls the kernel's `heap_caps_malloc` directly". That stopped being true for spawned apps with a pool some time ago. The per-app pool exists, the kernel serves it, and the allocator behind it is already TLSF: ESP-IDF v6.0.1's `multi_heap.c:18` includes `tlsf.h`, and `multi_heap.c:152` calls `tlsf_create_with_pool`. What is still missing is narrower than the need describes, and some of it is an outright bug (Context, points 4 to 7). This spec covers only the first slice and proposes how to split the rest (Q1 and Q2).

## Goal
For a spawned app that declares a pool, every allocation made by any of its tasks is served from that pool, and every free goes back to the pool it came from. That includes `app_main` and every pthread the app creates, and `realloc(NULL, n)`. Nothing the app allocates can land in the kernel heap or outlive its unload. A free can never hand a pool pointer to `heap_caps_free`.

## Context
How app `malloc` works today, at worktree `perm-03-console-vfs-paths` (9403d42):

1. **How apps are linked.** Apps are linked with `-r -nostdlib` (`tools/dbt/constants.py:81-83`) and pull in only `libdune.a` (`tools/dbt/builder.py:338-346`). No libc goes into a `.dap`. `malloc/free/realloc/calloc` are defined in `libdune/src/libdune_mem.c:14-32`, and each one is a one-line call through `__duneos_api_ptr->mem.*`. That table is `duneos_mem_api_t` (`kernel/duneos_kernel/include/duneos/api.h:94-99`, with `mem` sitting in the root `duneos_api_t` at `:201`). It is filled with `duneos_supervisor_app_*` (`kernel/duneos_kernel/src/api.c:291-293`). ABI v1/v2 apps reach the same four functions by name (`symbols.c:245-248`). `DUNEOS_ABI_VERSION` is 3 (`abi.h:23`).
2. **What the kernel does with a call.** It finds the slot by walking `slot_by_task_unsafe(xTaskGetCurrentTaskHandle())` (`supervisor.c:327-332`). If that slot has a `heap_handle`, the call goes to `multi_heap_*`. Otherwise it goes to `heap_caps_*(MALLOC_CAP_DEFAULT)` (`supervisor.c:1583-1640`). Free and realloc pick a heap by checking whether the pointer falls inside `[heap_pool_buf, +heap_pool_size)`.
3. **Where the pool comes from.** In `supervisor_launch`, when `manifest.heap_size >= 64` (`MULTI_HEAP_MIN_SIZE`, `:313`), the pool is taken from the boot-reserved app arena with `duneos_supervisor_arena_alloc` and registered with `multi_heap_register` (`:982-997`). If that allocation fails, it logs `klog_w` and the app silently runs on the global heap (`:994-996`). The arena itself is a single 96 KiB `multi_heap` (`:84-112`, ADR 008/025). The loader draws the app's data pool from the same arena (`loader.c:500-511`). There is no single "Code+Data+Heap block": code, data, pool and stack are separate allocations, so ROADMAP.md:116 and ADR 008 Pillar 2 are imprecise. At unload, `slot_heap_free` runs `multi_heap_check` and then frees the whole pool (`:550-563`).
4. **Pthreads (gap).** `duneos_supervisor_pthread_create` (`:1242-1263`) gives the child a `thread_owner_t` that carries perms and name but no slot or pool. A child task is not any slot's task, so its `malloc` falls through to the kernel heap. Those blocks are never reclaimed when the app unloads. `apps/user/qemu_calloc/qemu_calloc.c:13-24,219-226` actually asserts this behaviour on purpose (CHECK_BIG). Worse, when a child calls `free()` or `realloc()` on a pointer that `app_main` allocated in the pool, the pointer goes to `heap_caps_free` / `heap_caps_realloc`. The arena lives inside a general DRAM region, so `find_containing_heap` (IDF `heap_caps_base.c:79`) accepts it and `multi_heap_free` runs on an address that is not a block of that heap. That corrupts the heap.
5. **Locking (gap).** `multi_heap_register` creates the heap with `lock = NULL` (IDF `multi_heap.c:157`). The per-app pool has no lock, so nothing protects it once more than one task uses it.
6. **`realloc(NULL, n)` escapes the pool (bug).** The pool branch requires `ptr != NULL` (`supervisor.c:1594`), so `realloc(NULL, n)` from a pooled app allocates from the kernel heap.
7. **Captured apps and `heap_size == 0`.** A captured app runs in the shell's task (ADR 016). No system shell declares `heap_size`, so its `malloc` reaches the kernel heap. This is a documented contract (`libdune.h:42-61`, CLAUDE.md Hard-Won Lessons). A spawned app without `heap_size` also gets the kernel heap.
8. **Allocations made by kernel libc.** Libc entry points that an app reaches by symbol (`sprintf`/`snprintf`/`vsnprintf`, `symbols.c:299-302`) run kernel libc code, and any internal allocation they make goes to the kernel's own `malloc`. `strdup`, `fopen` and `getline` are not exported at all. No kernel API hands the app a buffer that the app must `free()`: nothing in `libdune.h`, `api.h` or `libdune/src/` does. `opendir`/`readdir`/`closedir` keep the `DIR` on the kernel side.
9. **Introspection.** `duneos_supervisor_list_slots` reports `heap_size` / `heap_used` per slot (`:1401-1407`), and `apps/system/bin/ps` prints them (`ps.c:35`). `bin/free` reads `duneos_meminfo`: internal, exec, DMA, arena (`supervisor.c:158-195`).
10. **Tests.** `tests/host/Makefile` builds pure kernel units with `-Werror` and no IDF (`captured_state.c`, `supervisor_policy.c`, `:117-125`). The opt-in `dbt qemu` bench runs `qemu_calloc` and checks for its success marker (`tools/dbt/qemu.py:41,125-131`).

## Scope
- Every task created by a pooled app is served by that app's pool, including pthread children (and their children). This covers `malloc`, `calloc`, `realloc` (including `realloc(NULL, n)`) and `free`.
- The pool is safe under concurrent use by the app's tasks.
- On free and realloc, the pointer is classified as "this app's pool", "inside the arena but in no live pool", or "general heap". A pointer that does not belong to the general heap is never passed to `heap_caps_free` / `heap_caps_realloc`.
- After the owning app has been unloaded, a child thread that is still running gets defined behaviour (Q4) and never touches a pool that has been freed.
- The classification and ownership decision lives in a pure C unit that the host suite tests.
- ADR 008 (Pillar 3), ROADMAP Phase 20 and CLAUDE.md record the allocator decision and correct the "heap_caps_malloc directly" claim wherever it appears.

## Acceptance criteria
- [ ] AC1 — A new pure unit under `kernel/duneos_kernel/src/` holds the pointer-classification and owner-resolution decision. It includes neither ESP-IDF nor FreeRTOS. It is compiled by a new `tests/host` target listed in `TESTS`, with the same `-Werror` flags. Verification: `make -C tests/host test` passes.
- [ ] AC2 — That host suite asserts at least the following, each as a named case. A pointer at the pool's first and last byte classifies as pool. A pointer at pool end + 0 classifies as not-pool. A pointer inside the arena but outside every live pool classifies as orphan, never general. A pointer outside the arena classifies as general. `NULL` classifies as no-op. A child whose owner generation no longer matches resolves to "owner gone". Mutating one boundary comparison (`<` to `<=`) makes the suite fail. The mutation is recorded in the PR description.
- [ ] AC3 — `realloc(NULL, n)` from a pooled app is served by the pool. Verification: a check in `apps/user/qemu_calloc` (or a sibling QEMU app) makes a request larger than the remaining pool through `realloc(NULL, …)` and gets `NULL`. `dbt test --qemu` passes.
- [ ] AC4 — A pthread child's allocations come from the parent's pool. Verification: `qemu_calloc`'s CHECK_BIG probe is inverted, so the same over-pool request is now refused in the child as well as in `app_main`, and the comment block at `qemu_calloc.c:13-24` is updated. The `tools/dbt/qemu.py` assertions match. `dbt test --qemu` passes.
- [ ] AC5 — Freeing across threads works. In the QEMU app, a block allocated in `app_main` is freed in a child, and a block allocated in a child is freed in `app_main`. After that, `multi_heap_check` on the pool passes: the app reports `heap_used` back at its baseline through `duneos_supervisor_list_slots`. `dbt test --qemu` passes.
- [ ] AC6 — Under concurrency, two child threads plus `app_main` each run ≥1000 malloc/free cycles of mixed sizes, and the pool check passes with `heap_used` back at baseline. Verification: `dbt test --qemu`.
- [ ] AC7 — `duneos_supervisor_app_free` / `_realloc` contain no path that calls `heap_caps_free` / `heap_caps_realloc` on a pointer the AC1 unit classifies as pool or orphan. Verification: AC1/AC2 tests, plus code review against the unit's call sites in `supervisor.c`.
- [ ] AC8 — ABI unchanged. `git diff origin/main -- kernel/duneos_kernel/include/duneos/api.h kernel/duneos_kernel/include/duneos/abi.h` shows no change to any struct member or to `DUNEOS_ABI_VERSION` (comments may change). Every `.dap` built before this change still loads: `python tools/dbt.py buildall` passes with no change to any app's `required_abi_version`.
- [ ] AC9 — Builds clean. `idf.py build` passes with no new warning for `m5stack-cardputer` and for `lilygo-t-embed-cc1101`. `python -m pytest tools/dbt/tests -q` passes, and `make -C tests/host test` passes.
- [ ] AC10 — Docs corrected everywhere. `grep -rn "heap_caps_malloc. directly\|calls the kernel's .heap_caps_malloc" ROADMAP.md CLAUDE.md docs/` returns nothing. ADR 008 Pillars 2 and 3 describe the shipped allocator, located per Q1, and the real layout (separate data, stack and pool allocations from the arena). The ROADMAP Phase 20 line reflects what this slice closes and lists the follow-up slices.
- [ ] AC11 (post-merge, CardPuter) — `apps/user/test_pthread` with `heap_size` uncommented and launched in spawned mode runs to completion. `ps` then shows its `heap_used` returning to 0 before exit. `free` shows `internal_free` at the end equal to the value before launch within ±64 B. `klog` shows no `heap corrupted` line.
- [ ] AC12 (post-merge, CardPuter and T-Embed) — Ten consecutive boots and launcher→app→launcher handoffs of `launcher`, `tetris`, `wifi` and `radar` produce no stack-overflow or watchpoint report and no `CORRUPT HEAP` in `klog`. The minimum stack high-water mark of each of these apps (from `ps`) is recorded in the PR, before and after.

## Out of scope
- Moving the allocator into `libdune.a`, any new `duneos_api_t` member, or an ABI bump. This is TLSF-03, and only if Q1 is answered that way.
- A pool for captured runs (TLSF-02), and a default pool for spawned apps without `heap_size`. The current kernel-heap fallback and the "Captured app contract" stay as they are.
- Allocations made internally by kernel libc on the app's behalf (Context, point 8), and exporting `strdup`, `fopen`, `getline` or similar.
- Locking the app arena itself (`s_app_arena_heap`, also created with no lock). This is a separate issue; record it in the ROADMAP debt section if the Builder confirms it.
- Any bspgen-generated file, `board.yaml`, and `sdkconfig.defaults`.
- Compaction (ADR 008 non-goal).

## Risks
- **LEG-37.** Adding a lock and an owner lookup puts one or two extra frames on every app `malloc`. That cost lands on app task stacks, not on `main_task`. Apps with tight stacks (bin commands at default size, `launcher`) may overflow into the adjacent arena memory. The symptom would be TLSF corruption with no stack report. Board runs (AC11, AC12) are mandatory before this is declared done. The QEMU bench does not cover per-board stacks (ADR 039).
- **Use-after-unload.** Routing children to the pool creates a new hazard: a child still running after the app is reaped would allocate into a pool that has been freed. The design must check ownership by generation (Q4). Today this hazard does not exist only because children use the kernel heap.
- **Lock in exception and WDT paths.** If the crash handler or `slot_heap_free` takes the pool lock while a killed task held it, the system deadlocks. Reclaiming the pool must not depend on that lock.
- **Behaviour change.** Apps whose threads currently allocate more than their `heap_size` will start getting `NULL`, because the kernel heap was silently absorbing the overflow. The candidates are those with `heap_size` and `pthread_create`. The Builder must list them with `grep`, and their `heap_size` may need raising.
- **Cross-heap free.** Pointers that a pooled app allocated from the kernel heap before this change (the pool-alloc-failure fallback at `:994-996`) still classify as general. That stays correct only while the classification uses address ranges, not "which task is calling".
- **ABI.** No ABI change is intended. Any change to `duneos_slot_info_t` (Hard-Won Lesson: it is duplicated in `libdune.h` and `supervisor.h`) would need a bump and is out of scope.

## Open questions
- Q1 — Where does the allocator live? Options: (a) keep ESP-IDF `multi_heap` in the kernel, which is already TLSF, and amend ADR 008 Pillar 3; (b) a TLSF submodule under `third_party/` compiled into `libdune.a`, with an additive `duneos_api_t` member that hands the app its pool bounds and an ABI v4 bump; (c) a minimal in-tree allocator in libdune. Option (b) duplicates about 3 KiB of allocator `.text` into every `.dap` inside the size-limited exec pool. It also takes heap introspection away from the kernel (`list_slots.heap_used`), and it gains no isolation over (a), since the metadata sits in the same pool either way.
  Default: (a). The pool already exists, is reclaimed wholesale at unload and runs TLSF. This slice closes the real leaks out of it, and TLSF-03 is opened only if the PO still wants the allocator inside the app.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — Proposed split of the full need. TLSF-01 (this spec): ownership and correctness of the existing pool. TLSF-02: a pool for captured runs, carved from the arena for the duration of `run_captured`, which revisits the Hard-Won Lesson and the `libdune.h` contract. TLSF-03: only if Q1 is answered (b).
  Default: this split.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — When the pool allocation fails at launch for an app that declares `heap_size`, should the launch keep degrading silently to the kernel heap (`supervisor.c:994`), or should it fail?
  Default: keep the fallback in this slice but raise it to `klog_e`. Failing the launch changes which apps start on a fragmented CardPuter and deserves its own decision.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — What happens when a child thread calls `malloc` or `free` after its owning app was unloaded?
  Default: `malloc` returns `NULL` with `errno = ENOMEM`, and `free` of an orphan pointer is a no-op plus one `klog_w`. Neither touches the kernel heap.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q5 — Should a pthread created by a pthread child inherit the same owner and pool?
  Default: yes. Ownership is transitive, so every thread an app creates is accounted to its slot.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q6 — Should `bin/free` also show per-app pool totals, or is `ps` (which already prints `heap_used`/`heap_size`) enough?
  Default: `ps` is enough, and `bin/free` is unchanged in this slice.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).

