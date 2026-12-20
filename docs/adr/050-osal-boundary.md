# ADR 050 — OSAL boundary: the kernel's single seam over the RTOS

**Status:** Proposed · 2026-12-12 — accepted once the staged migration (S1–S4 of SPEC-osal-s1-seam) completes and AC9 passes on both boards.

## Context

Phase 26 abstracts FreeRTOS behind `duneos/osal.h` so kernel logic stops calling `xTask*`/`xQueue*`/`xSemaphore*`/`esp_timer`/`portTICK`/`esp_rom_printf` directly. [ADR 002](002-osal-api.md) fixed the API's shape (static-storage task handles, minimal surface, `int`/-errno) before any code existed; this ADR records where the *boundary* falls, now that the blast radius has been measured against the live tree, and why FreeRTOS stays underneath it.

## Decision

OSAL is the kernel's single seam over the RTOS. It abstracts task lifecycle, delays/time, mutexes, binary & counting semaphores, queues/mailboxes, critical sections and the last-resort panic print — and deliberately **NOT** the scheduler choice (FreeRTOS remains the scheduler on every target that has it; OSAL only wraps it), **NOT** the arch HAL (OSAL time is *built on* `duneos_hal_monotonic_us()`, per [ADR 009](009-driver-boundary.md)'s arch/HAL boundary — never the reverse), and **NOT** app-facing threading (apps keep POSIX pthreads through `duneos_api_t`; the loader still enforces the captured-app no-pthread contract, and `setjmp`/`longjmp` from [ADR 016](016-captured-app-exit.md) stay raw, as they are not a scheduler primitive). Two backends share the header: `osal_freertos.c` on-target, a thin pass-through where each OSAL call is one FreeRTOS/esp call, with the exceptions recorded in the OSAL-02 addendum below (the timer wrapper and the stack-overflow hook); and `osal_pthread.c` on host. The host backend exists so OSAL-dependent core logic (supervisor completion, mailbox IPC, slot bookkeeping) becomes host-testable in `tests/host/` without ESP-IDF — the same pattern `test_captured_state.c` already uses. Every `int`-returning primitive follows [ADR 001](001-error-model.md): `0` on success, `-errno` on failure.

This refines [ADR 002](002-osal-api.md) where the measured call sites required it: semaphore/queue/mutex handles are opaque pointers (matching FreeRTOS' own handle representation) rather than caller-supplied static storage, and the time/delay surface is `osal_delay_ms` + `osal_uptime_ms` (the latter reads the HAL clock, never `xTaskGetTickCount*portTICK`, per the CLAUDE.md timestamp lesson). `osal_task_create_static` owns the Xtensa 16-byte stack alignment and `StaticTask_t` lifetime contract. `osal_panic_print` maps to `esp_rom_printf` on-target and `fprintf(stderr, …)` on host; it must never be rerouted to `klog`/`dprintf` — it has to work when the allocator and scheduler are dead.

## Backends

Two `.c` files implement the one header; the kernel build compiles exactly one.

- **`osal_freertos.c` (on-target).** A thin pass-through: each OSAL call is one FreeRTOS/esp call, except the timer wrapper and the stack-overflow hook (OSAL-02 addendum). It is the only backend in `kernel/duneos_kernel/CMakeLists.txt`. The hot-/boot-path wrappers (delay, uptime, yield, critical sections, panic print) are `static inline` in the header so they add no stack frame on the paths the LEG-37 lesson flags.
- **`osal_pthread.c` (host).** POSIX pthreads + standard C, for `tests/host/` under gcc without ESP-IDF. The whole file is guarded `#ifndef ESP_PLATFORM`, so the target compiler would see an empty translation unit; it is deliberately absent from the kernel CMakeLists and linked only by the host test rules (`-pthread`).

The host backend diverges from FreeRTOS where the host has no equivalent; each deviation is documented in the file's header comment and here, and the host tests stay on logic that does not depend on these:

- **Semaphores** are a counting semaphore built on `pthread_mutex` + `pthread_cond`, not POSIX `sem_t`. `pthread_cond_timedwait` is portable across host libcs, whereas `sem_timedwait` is missing on some (e.g. macOS). A binary semaphore is a counting semaphore with `max_count = 1` (created empty, matching `xSemaphoreCreateBinary`).
- **`*_from_isr`** (`osal_sem_give_from_isr`, `osal_queue_send_from_isr`) degrade to their non-ISR forms: the host has no interrupt context. They always report `*higher_prio_task_woken = false`.
- **Critical sections** serialize on a single process-global recursive mutex (the host has no `portMUX`). The on-target per-spinlock granularity collapses to one lock; mutual exclusion and nesting still hold. The `_ISR` variants are identical to the non-ISR ones here.
- **`osal_task_create_static`** degrades to a plain `pthread_create`: the caller-owned `StaticTask_t`/stack buffers and the Xtensa 16-byte alignment contract are meaningless on host and ignored, as are `use_psram_stack`, `priority` and `core_id` (`SCHED_OTHER`, no pinning).
- **`osal_uptime_ms`** reads `CLOCK_MONOTONIC` via `clock_gettime`, not the arch HAL's `duneos_hal_monotonic_us()` (which has no host implementation).
- **`osal_panic_print`** writes to `stderr` with `fprintf`, never to `klog`/`dprintf`.

## Consequences

- **Staged, not big-bang** (SPEC-osal-s1-seam): S1 lands the seam as dead-but-compiled code (no call site changed, no ABI bump); S2 routes the core through it; S3 migrates the 6 `task.h`/`supervisor.h` signatures to `int`/-errno and bumps `DUNEOS_ABI_VERSION` 3→4, gated on both boards (the LEG-37 risk lives here); S4 adds the host backend and tests. Each stage builds, passes gates and merges green alone.
- **Drivers and `main.c` stay on raw FreeRTOS** in Phase 26 ([ADR 009](009-driver-boundary.md)): they compile for one target only, gain no portability from OSAL now, and migrating them adds ABI-irrelevant churn. They move opportunistically later.
- **Host/target divergence is a documented risk**: the pthread backend's counting-semaphore and FromISR semantics can differ from FreeRTOS. Host tests stay on logic that does not depend on ISR context; each deviation is recorded with the backend.
- **App ABI is unaffected by the seam itself** — apps never include `osal.h`; the ABI motion is the separate S3 signature migration.

## Alternatives

- **Write Phase 27 (native VFS, sockets) against raw FreeRTOS + esp_netif, migrate later** — rejected: it would bloat a later OSAL migration with a far larger surface. OSAL lands first.
- **Migrate everything (drivers, `main.c`) in one phase** — rejected: maximal blast radius for no portability gain today; see Consequences.
- **No new ADR, lean on [ADR 002](002-osal-api.md)** — rejected: ADR 002 froze the API in the abstract; the boundary (what is in vs. out, which backends, the staging) is a distinct decision worth recording against the measured tree.

## Addendum — OSAL-02 (2026-12)

OSAL-02 moved the `freertos/*.h` includes out of `supervisor.c`, `task.c`, `symbols.c` and `vfs_dev.c`, and `heap_caps_*` out of `supervisor.c`, `symbols.c`, `vfs.c`, `loader.c` and `drv_fb_st7789.c`. One remains: `loader.c` still includes `freertos/FreeRTOS.h` and `freertos/task.h`. `drv_wifi.c` is free of `esp_heap_caps.h` since OSAL-04: its RAM pre-flight reads `osal_mem_info`, and the radio, NVS, the event loop and the lwIP start are reached through `hal_wifi.h` and `hal_lwip.h` (see the OSAL-04 addendum at the end of this ADR). It adds to the OSAL surface (see the addenda of [ADR 002](002-osal-api.md) and [ADR 003](003-memory-caps.md)) and refines the description above:

- **Timer wrapper.** `osal_timer_create` allocates a small `osal_timer_impl_t` (handle, callback, argument) and registers a trampoline as the `xTimerCreate` callback, so the OSAL callback takes its own `void *arg` instead of a `TimerHandle_t`. That is more than one FreeRTOS call, hence no longer a pure pass-through. The timer is never freed.
- **Stack-overflow hook holds policy.** `vApplicationStackOverflowHook` lives in `osal_freertos.c` (it left `supervisor.c`). It calls the handler registered with `osal_set_stack_overflow_handler`; if none is set or the handler returns false it aborts via `esp_system_abort`. The supervisor's handler keeps the app-kill logic.
- **New host deviations** (`osal_pthread.c`): each `osal_timer_start` spawns a detached thread that sleeps the period and fires the callback (repeating when `auto_reload`; no timer-service task, no stop); `osal_mem_info` reports zeros and every valid capability class is the one libc heap; `osal_task_stack_high_water` returns `UINT32_MAX` (no measurement); `osal_task_name` always returns `"host"`; `osal_core_id` is 0.

## Addendum: the WiFi driver and the Espressif blob (OSAL-04, 2026-12-17)

The roadmap line "isolate the WiFi blob behind the OSAL" is read as: the blob's own OS adapter is ESP-IDF's
`esp_wifi` component and only ever runs on Espressif silicon, so DuneOS does not reimplement it. What DuneOS
owns is the coupling of its own driver, and that coupling is now behind two seams.

- `drv_wifi.c`, `wifi_netif.c` and `drv_raw80211.c` include no ESP-IDF header and name no ESP-IDF identifier.
  They reach the radio through `duneos/hal_wifi.h`, memory through `duneos/osal.h` and the lwIP start through
  `duneos/hal_lwip.h`. `tests/host/test_drv_wifi.c` and `tests/host/test_raw80211.c` compile the shipped sources
  with host `gcc` against `osal_pthread.c` and a fake `hal_wifi`.
- NVS, the default event loop, `esp_wifi_*`, the raw 802.11 transmit with its blob-internal
  `ieee80211_raw_frame_sanity_check` override and ESP-IDF's TCP ISN hook live under `arch/xtensa_esp32s3/hal/`
  (`hal_wifi.c`, `hal_raw80211.c`, `lwip_start_idf.c`).
- The RAM pre-flight stays in `drv_wifi.c`, ahead of the radio and lwIP bring-up, through
  `osal_mem_info(OSAL_MEM_INTERNAL, ...)`: the same capability class and the same thresholds as before, so ESP-IDF's
  `ESP_ERROR_CHECK`s on allocation never see an out-of-memory.
- A backend with different memory needs refuses with `-ENOMEM` from `hal_wifi_init()` on its own.

See [ADR 078](078-third-party-stacks.md): it reverses the "DuneOS does not reimplement the blob's OS adapter" line above on Espressif chips with an on-chip radio (WIFI-BLOB), and records the manifest that pins the blob.


## Addendum: the boot is no longer on raw FreeRTOS (Phase 28.5, 2026-12)

The first Consequence ("Drivers and `main.c` stay on raw FreeRTOS") no longer holds for the boot. `main.c` is gone: the boot sequence is `kernel/duneos_boot/duneos_boot.c`, which includes no FreeRTOS or ESP-IDF header and reaches the task, the stack mark and the delay through `osal.h` and `duneos/platform.h` ([ADR 065](065-sdk-boundary.md)). Drivers are unchanged.

## Addendum — POSIX-03: app-facing threading stays outside the OSAL

`ROADMAP.md` once described the pthread family as "built on the OSAL, host-tested on `osal_pthread.c`". It is not, and this ADR's decision stands: an app's threads, cond vars, rwlocks and semaphores are ESP-IDF's pthread layer reached through the export table and `duneos_api_t`, because an OSAL cond var would replace a working implementation on the LEG-37 path for no gain on this target. What is DuneOS's own is host-tested as pure logic (`test_posix_time`, `test_posix_keys`, `test_api_layout`): the clock arithmetic, the app-side keys and the API table's layout. The OSAL still owns what the kernel itself waits on (the join record's semaphore, the spin locks).
