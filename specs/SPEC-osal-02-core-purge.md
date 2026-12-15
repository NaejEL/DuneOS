Status: DELIVERED
Blocking questions: none
Files scope: kernel/duneos_kernel/include/duneos/osal.h, kernel/duneos_kernel/src/osal_freertos.c, kernel/duneos_kernel/src/osal_pthread.c, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/task.c, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/src/vfs.c, kernel/duneos_kernel/src/vfs_dev.c, kernel/duneos_kernel/src/drivers/display/drv_fb_st7789.c, kernel/duneos_loader/src/loader.c, kernel/duneos_kernel/include/duneos/task.h, tests/host/**, ROADMAP.md, CLAUDE.md, docs/adr/002-osal-api.md, docs/adr/003-memory-caps.md, docs/adr/050-osal-boundary.md, docs/dev/kernel-internals.md
Depends on: SPEC-osal-s1-seam
Priority: 2

# SPEC — OSAL-02: finish purging `freertos/*.h` and `esp_heap_caps.h` from the kernel core

**Read this first.** OSAL-01 (S1–S4) shipped the seam (`duneos/osal.h` + `osal_freertos.c` +
`osal_pthread.c`), routed most of the core through it, migrated the public ABI signatures to
`int`/-errno, and added the host backend. What is left is the *tail* the ROADMAP's "Associated
migrations" block tracks — and an audit against `main` (2026-12-12) shows it is both smaller and more
specific than the pre-S1 plan said. This spec closes that tail. It is internal only: **no ABI bump.**

## Goal

After this spec, the kernel core reaches FreeRTOS and the ESP-IDF allocator **only through the OSAL**.
The remaining direct `freertos/*.h` and `esp_heap_caps.h`/`heap_caps_*` uses in the core and the
loader are replaced by OSAL primitives. The one new piece of API is the OSAL memory allocator, which
does not exist yet and is the prerequisite for the heap part.

## Context (state on `main`, verified by grep)

- **OSAL today** (`osal.h`) has task, mutex, sem, queue, time, critical-section (incl. ISR) and
  `osal_panic_print`. It has **no memory API** — `osal_mem_alloc`/`osal_mem_free` and the
  `OSAL_MEM_INTERNAL`/`OSAL_MEM_EXTERNAL` flags (ADR 003) are not implemented.
- **`esp_rom_printf` → `osal_panic_print`**: already done. `supervisor.c` and `loader.c` no longer
  call `esp_rom_printf`. Not in scope here beyond not regressing it.
- **`freertos/*.h` still included by**: `supervisor.c` (5), `task.c` (2), `symbols.c` (2),
  `vfs_dev.c` (1). `klog.c`, `api.c`, `vfs_tmp.c` are already clean.
- **`heap_caps_*` / `esp_heap_caps.h` still used by**: `supervisor.c` (18), `loader.c` (8),
  `drv_fb_st7789.c` (4), `vfs.c` (2), `symbols.c` (1). (`drv_wifi.c` also uses it — **out of scope**,
  it is the WiFi-blob-confinement item, a separate slice.)
- **Out of scope, by design**: `esp_vfs.h` (removed in Phase 27), `drv_wifi.c` (WiFi blob
  confinement), PicoLibc vendoring (coupled to the `dbt sim` target, Phase 28.5). Pulling those in
  here would make the slice un-reviewable; they stay their own items.

## Work

1. **Add the OSAL memory API.** In `osal.h`: `void *osal_mem_alloc(size_t size, uint32_t flags)` and
   `void osal_mem_free(void *ptr)`, with `OSAL_MEM_INTERNAL` (0) and `OSAL_MEM_EXTERNAL` (PSRAM when
   present, falls back to internal when not) per ADR 003. `osal_freertos.c` maps them onto
   `heap_caps_malloc(size, MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)` and
   `MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT` (with the existing PSRAM `#ifdef` fallback); `osal_pthread.c`
   maps both onto `malloc`/`free`. This is the only addition — the multi-heap per-app pool allocator
   (TLSF-01) is **not** touched.
2. **Purge `freertos/*.h`** from `supervisor.c`, `task.c`, `symbols.c`, `vfs_dev.c` — every remaining
   primitive routes through the existing OSAL calls. Where a FreeRTOS type leaks into a signature,
   encapsulate it behind the OSAL handle types already defined.
3. **Purge `heap_caps_*`/`esp_heap_caps.h`** from `supervisor.c`, `symbols.c`, `vfs.c`,
   `drv_fb_st7789.c`, `loader.c` → `osal_mem_alloc`/`osal_mem_free` with the right flag
   (`OSAL_MEM_EXTERNAL` for the loader's app sections and the st7789 PSRAM framebuffer,
   `OSAL_MEM_INTERNAL` otherwise). The per-app pool path (`multi_heap_*` in `supervisor.c`) stays as
   is — it is TLSF, not a `heap_caps` call.
4. **Reword** the `task.h:8-10` "FreeRTOS abstraction" comment to "OSAL abstraction".

## Acceptance criteria

1. `grep -rl "freertos/" kernel/duneos_kernel/src/supervisor.c kernel/duneos_kernel/src/task.c kernel/duneos_kernel/src/symbols.c kernel/duneos_kernel/src/vfs_dev.c` is empty.
2. `grep -l "esp_heap_caps.h\|heap_caps_" kernel/duneos_kernel/src/supervisor.c kernel/duneos_kernel/src/symbols.c kernel/duneos_kernel/src/vfs.c kernel/duneos_kernel/src/drivers/display/drv_fb_st7789.c kernel/duneos_loader/src/loader.c` is empty.
3. `osal_mem_alloc`/`osal_mem_free`/`OSAL_MEM_*` exist in `osal.h` and are covered by a new host test (`tests/host/test_osal_mem.c`, wired into the Makefile `TESTS`), green under `make -C tests/host test`.
4. `DUNEOS_ABI_VERSION` is unchanged (internal migration only).
5. `idf.py build` / `python tools/dbt.py buildall` clean, no new warning, on all four boards (m5stack-cardputer, lilygo-t-embed-cc1101, esp32s3-devkitc, kincony-A16) in CI.
6. `dbt qemu --board esp32s3-qemu` and `--board esp32s3-qemu-psram` both green; `python -m pytest tools/dbt/tests -q` green.
7. **LEG-37 two-board hardware gate** — this changes what `loader.c` and `drv_fb_st7789.c` allocate (app sections + PSRAM framebuffer), so it must run on hardware before merge: T-Embed (PSRAM) interactive run of a GUI app (launcher + one app that draws) with exit, no leak, no canary/WDT; CardPuter (no-PSRAM) boot + supervisor spawn/reap, no leak, no canary/WDT. **Do not merge on green CI alone.**

## Non-blocking questions

- **Q1 — scope of "finishing Phase 26".** PicoLibc vendoring and WiFi-blob confinement are the two
  remaining Phase-26 items after this slice. They are coupled to the `dbt sim` target (PicoLibc) and
  to the WiFi driver (blob), both riskier and arguably Phase-28.5-adjacent.
  *Default:* keep them as their own slices (OSAL-03 PicoLibc, OSAL-04 WiFi-blob), and treat Phase 26
  as "code-core complete" once OSAL-02 lands, with those two tracked explicitly as the tail.

## Roadmap record

Moved verbatim from `ROADMAP.md`; the roadmap entry keeps its first sentences.

- **S3 — Migrate the 6 public signatures + ABI bump (merged; both boards validated).** `task.h` (1: `duneos_task_create`) and `supervisor.h` (5: `duneos_load_fn_t`, `duneos_run_fn_t`, `duneos_supervisor_init`, `_launch`, `_launch_policy`) → `int`/-errno, `esp_err.h` dropped from both headers, loader's `duneos_loader_load`/`duneos_loader_run` and every core caller (supervisor.c, init.c, api.c, symbols.c) converted, api.c dispatch-table casts removed, `DUNEOS_ABI_VERSION` 3→4 (`0.4.0`). Binary-compatible (esp_err_t is `typedef int`); apps declaring `required_abi_version: 1` still load under the loader's `>` rule and rebuild against ABI 4 in CI. **AC9 — the LEG-37 two-board hardware gate — satisfied**: T-Embed (PSRAM) interactive run/exit, no leak, no canary/WDT; CardPuter (no-PSRAM) boot + supervisor spawn/reap (`'splash' exited (code 0)`), no leak, no canary/WDT.
