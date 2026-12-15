Status: DELIVERED
Blocking questions: none
Files scope: kernel/duneos_kernel/include/duneos/osal.h (new), kernel/duneos_kernel/include/duneos/{task.h,supervisor.h,abi.h}, kernel/duneos_kernel/src/{osal_freertos.c (new),task.c,supervisor.c,api.c,init.c,klog.c,vfs_dev.c,vfs_tmp.c,symbols.c}, kernel/duneos_loader/src/loader.c, kernel/duneos_kernel/include/duneos/libdune.h, tests/host/ (osal_pthread.c + test_osal_*.c new), docs/adr/050-osal-boundary.md (written at build, not now), specs/SPEC-osal-s1-seam.md, .github/workflows/ci.yml, ROADMAP.md
Depends on: none
Priority: 2

# SPEC — OSAL (Phase 26): abstract FreeRTOS behind `duneos/osal.h`
## Context

Phase 26 introduces `duneos/osal.h`, a DuneOS API that abstracts FreeRTOS so kernel logic stops calling `xTask*`/`xQueue*`/`xSemaphore*`/`esp_timer`/`portTICK` directly. FreeRTOS **stays** the scheduler on-target (backend `osal_freertos.c`); a second backend `osal_pthread.c` lets OSAL-dependent logic be compiled and tested on the host (the `tests/host/` C harness already models kernel logic this way — e.g. `test_captured_state.c`, `test_ble_probe_model.c`). The public headers `task.h` and `supervisor.h` migrate from `esp_err_t` to the ADR-001 `int`/-errno convention.

PO motivation: Phase 27 (native VFS, `poll`/`select`, BSD sockets, WiFi rewrite) would otherwise be written against raw FreeRTOS + esp_netif and bloat a later OSAL migration. OSAL must land first, and this spec must prove it can do so without a big-bang: a measured blast radius, the exact ABI impact, and a staged independently-mergeable plan.

Measured against the worktree at `origin/main` d53736a (the rgkb index was stale by 3 unrelated `profiles/*.yaml` only; all facts below come from direct `grep`/`Read`, not the index).

## Scope

In Phase 26:
- New `kernel/duneos_kernel/include/duneos/osal.h` — the primitive surface (section below).
- New `osal_freertos.c` — thin mechanical backend, one OSAL call ↔ one FreeRTOS call.
- New `osal_pthread.c` (host) + host tests for the now-portable core logic.
- Route the **core** (task.c, supervisor.c, init.c, klog.c, vfs_dev.c, vfs_tmp.c, loader.c's one mutex) through OSAL.
- Migrate `task.h` (1 signature) and `supervisor.h` (5 signatures) from `esp_err_t` to `int`/-errno; bump ABI.

Explicitly NOT in Phase 26 (name them so the boundary is unambiguous):
- **Not removing FreeRTOS.** It remains the scheduler; OSAL only wraps it.
- **Not Phase 24 (DHI) rework.** Drivers keep direct FreeRTOS use — see driver decision below.
- **Not Phase 28.5.** Splitting `main/main.c` into SDK-agnostic core + `entry_<sdk>.c` is out; `main.c`'s FreeRTOS use is left alone.
- **Not Phase 27.** `vfs.h`'s 7 `esp_err_t` signatures stay `esp_err_t` here (ROADMAP assigns the vfs.h migration to Phase 27). `hal_net.h`, sockets, `poll`/`select` are Phase 27.
- **Not a new scheduler.** OSAL does not add task-priority policy, SMP pinning policy, or tickless logic beyond wrapping what exists.

## Blast-radius inventory (measured)

24 files under `kernel/` reference FreeRTOS/esp_timer/portTICK primitives. Grouped by concern with a migrate/leave verdict:

**Group A — Core, MIGRATE now (9 files):**
- `src/task.c` — `xTaskCreateStatic`, `vTaskDelete`, `vTaskDelay`, 3× `StaticTask_t`. Also carries the Xtensa 16-byte stack-alignment contract (CLAUDE.md) → OSAL static-task create owns it.
- `src/supervisor.c` — the heavyweight: `xTaskCreate`/`xTaskCreatePinnedToCore`/`xTaskCreateStatic`/`xTaskCreateStaticPinnedToCore`, 2× `xQueueCreate` + send/receive/`FromISR`, `xSemaphoreCreateBinary`/`Counting`/`Mutex` (the completion counting semaphore lives here), 18× `portENTER/EXIT_CRITICAL`, 5× `xTaskGetTickCount`, 6× `esp_rom_printf` (panic path), 2× `heap_caps_aligned_alloc`.
- `src/init.c` — one mutex + `vTaskDelay`.
- `src/klog.c` — 2× critical section + 1× `esp_rom_printf` (panic path).
- `src/vfs_dev.c` — one mutex + 4 critical-section pairs.
- `src/vfs_tmp.c` — one mutex.
- `kernel/duneos_loader/src/loader.c` — one mutex (`xSemaphoreCreateMutex`); `setjmp`/`longjmp` stay (not OSAL).
- `src/api.c`, `src/symbols.c` — no direct primitives, but they expose supervisor/task signatures to apps; touched only by the ABI migration (S3).

**Group B — Drivers, LEAVE on raw FreeRTOS (13 files):** `drivers/display/{drv_fb_st7789.c,st7789_hw.c}`, `drivers/drv_spi.c`, `drivers/gpio/{drv_gpio.c,drv_gpiochip_pcf8574.c,drv_gpiochip_sx1509.c}`, `drivers/input/{drv_input.c,enc_quadrature.c,hal_encoder_fallback.c}`, `drivers/ir/drv_ir.c`, `drivers/net/drv_wifi.c`, `drivers/usb/drv_usb_cdc.c`, `diag/ble_probe.c`.
**Justification:** ADR 009 (kernel/userspace driver boundary) and CLAUDE.md both place drivers on the arch/HAL side; a driver only needs to compile for the active target, not across SDKs. Forcing them through OSAL now adds churn and ABI-irrelevant risk for no portability gain (they are not host-tested and not Phase 27 prerequisites). They migrate opportunistically later, not in Phase 26. `drv_usb_cdc.c`'s `xStreamBufferCreate` (CLAUDE.md RX lesson) in particular stays untouched.

**Group C — Arch HAL, OUT of scope (6 files, outside `kernel/`):** `arch/xtensa_esp32s3/hal/{hal_time.c,hal_i2c.c,hal_ir.c,hal_logic.c}`, `arch/xtensa_esp32/hal/hal_eth.c`, `main/main.c`. HAL is by definition arch-specific; `hal_time.c` is what `duneos_hal_monotonic_us()` is built on and OSAL time wraps the HAL, not the reverse. The 12 `hal_*.h` public headers already forbid `esp_err_t` (verified: each header comment says "no esp_err_t") — no migration needed there.

**esp_err_t in public headers (measured, 13 code signatures across 3 headers, all 3 `#include "esp_err.h"`):**
- `task.h` (Phase 26): L26 `duneos_task_create` → returns `int`.
- `supervisor.h` (Phase 26, 5): L58 `duneos_load_fn_t` typedef, L59 `duneos_run_fn_t` typedef, L94 `duneos_supervisor_init`, L97 `duneos_supervisor_launch`, L100 `duneos_supervisor_launch_policy` → all `int`.
- `vfs.h` (**Phase 27, not this spec**, 7): L29/30/33/35/37/38/67 the init/mount/provision functions.

So Phase 26 changes exactly **6 signatures** (task.h ×1, supervisor.h ×5) and removes `#include "esp_err.h"` from task.h and supervisor.h (vfs.h keeps it until Phase 27).

## The OSAL surface (duneos/osal.h) — each primitive ↔ its FreeRTOS call

Enumerated to cover all current core usage, so `osal_freertos.c` is mechanical:
- **Tasks:** `osal_task_create_static(cfg,&h)` ↔ `xTaskCreateStatic`/`…PinnedToCore` (owns the 16-byte Xtensa alignment + `StaticTask_t` lifetime, CLAUDE.md); `osal_task_create(cfg,&h)` ↔ `xTaskCreate`/`…PinnedToCore`; `osal_task_delete(h)` ↔ `vTaskDelete`; `osal_task_yield()`, `osal_task_suspend/resume`.
- **Delays/time:** `osal_delay_ms(ms)` ↔ `vTaskDelay(pdMS_TO_TICKS)`; `osal_uptime_ms()` ↔ `(uint32_t)(duneos_hal_monotonic_us()/1000)` (CLAUDE.md: never `xTaskGetTickCount*portTICK` for timestamps — the 5 `xTaskGetTickCount` sites get audited: timestamp uses move to the HAL path, pure delay uses stay tick-based).
- **Mutexes:** `osal_mutex_create/lock/trylock/unlock/destroy` ↔ `xSemaphoreCreateMutex`/`Take`/`Give` (init.c, vfs_dev.c, vfs_tmp.c, loader.c).
- **Binary + counting semaphores:** `osal_sem_*` ↔ `xSemaphoreCreateBinary`/`CreateCounting`/`Take`/`Give`/`GiveFromISR` — the supervisor completion semaphore (`wait_for_completion`) is a counting sem.
- **Queues/mailboxes (IPC):** `osal_queue_create/send/send_from_isr/receive` ↔ `xQueueCreate`/`Send`/`SendFromISR`/`Receive` — supervisor exit queue + per-app mailbox.
- **Task notifications:** none measured in core today — include a thin `osal_notify_*` only if a send/notify site surfaces during S2; otherwise omit (do not invent surface).
- **Critical sections:** `osal_critical_enter/exit(&spinlock)` ↔ `portENTER/EXIT_CRITICAL` (supervisor ×18, vfs_dev ×4, klog ×2) with an `osal_spinlock_t` wrapping `portMUX_TYPE`.
- **Panic print:** `osal_panic_print(...)` ↔ `esp_rom_printf` (supervisor ×6, klog ×1). CLAUDE.md: last-resort, bypasses VFS/allocator — the pthread backend maps it to `fprintf(stderr,...)`. Must NOT become `klog_e`/`dprintf`.

## ABI impact — the decision input

- **`esp_err_t` is `typedef int`.** Changing the 6 return types to `int` does not change any binary calling convention, struct size, or field offset.
- **`duneos_api_t` (api.h) is unaffected:** it already declares `supervisor_launch` as `int (*)(const char*)` and api.c casts `(int(*)(const char*))duneos_supervisor_launch`. After migration the cast simply disappears — same layout, same version-3 table.
- **`abi.h` struct layouts unchanged:** `duneos_app_manifest_t`, `duneos_symbol_t`, `DUNEOS_APP_NAME_MAX` all untouched by Phase 26.
- **What does change:** the *semantic contract* of the 6 migrated functions — error returns move from ESP_FAIL(-1)/ESP_ERR_NO_MEM(0x101)/… to -errno. Callers testing `==0`/`!=0` keep working; callers interpreting the magnitude do not.
- **The `64`-vs-`DUNEOS_APP_NAME_MAX` sync hazard (Hard-Won Lessons) is NOT touched** — `duneos_slot_info_t` and `duneos_msg_t` keep their hardcoded `64` in both `supervisor.h` (uses the macro) and `libdune.h` (hardcodes `64`). Phase 26 does not resize them, so the mirror stays in sync by not moving. (Called out so the Builder does not "tidy" it mid-stage and silently break the ABI without a bump.)
- **Verdict:** no *binary* break, so no bump is strictly forced. But per the CLAUDE.md convention ("any breaking change to exported symbols … contract") the return-semantics change is a contract break. Recommended bump **DUNEOS_ABI_VERSION 3 → 4** in `abi.h`, done atomically in S3. Under the loader's rule (rejects apps whose `required_abi_version > kernel`), apps declaring 3 still load on a kernel at 4 — so the bump is safe for old binaries — but **every `.dap` should be rebuilt** so its declared version and -errno handling are current. The precise choice (bump vs document-only) is Q1.

## Acceptance criteria

- [ ] AC1 — `kernel/duneos_kernel/include/duneos/osal.h` exists and declares every primitive in "The OSAL surface" (tasks, delay/time, mutex, binary+counting sem, queue, critical section, panic print). Verified: the header compiles standalone (`gcc -fsyntax-only -I include`) and `grep` finds each named symbol.
- [ ] AC2 — `osal_freertos.c` compiles into the kernel and `idf.py build` passes for m5stack-cardputer with **no new warning**. Verified: clean build log diff.
- [ ] AC3 — After S2, `grep -rE 'xTaskCreate|xQueue|xSemaphore|portENTER_CRITICAL|esp_timer|xTaskGetTickCount' kernel/duneos_kernel/src/{task.c,supervisor.c,init.c,klog.c,vfs_dev.c,vfs_tmp.c}` and `kernel/duneos_loader/src/loader.c` returns **zero hits outside `osal_freertos.c`** (the one exception: `esp_rom_printf` is allowed only inside `osal_panic_print`'s backend). Verified: the grep.
- [ ] AC4 — `task.h` and `supervisor.h` contain no `esp_err_t` and no `#include "esp_err.h"`; the 6 migrated functions return `int`. Verified: `grep -c esp_err_t` = 0 in both headers.
- [ ] AC5 — The 6 migrated functions return `0` on success and `-errno` on failure (no `ESP_FAIL`/`ESP_ERR_*` escapes). Verified: `grep -rn 'return ESP_' ` in task.c/supervisor.c returns nothing for those functions.
- [ ] AC6 — `DUNEOS_ABI_VERSION` is `4` and `DUNEOS_VERSION_STRING` updated, with an abi.h changelog line for v4 (subject to Q1). Verified: read abi.h.
- [ ] AC7 — `osal_pthread.c` plus at least one host test under `tests/host/` build and pass with `make` in `tests/host/` on the host (gcc), exercising OSAL mutex + counting-semaphore + queue logic without ESP-IDF. Verified: `make -C tests/host && ./<test>` exits 0, and the suite is wired into `python tools/dbt.py test`.
- [ ] AC8 — `python -m pytest tools/dbt/tests -q` stays green (no tooling regression). Verified: pytest exit 0.
- [ ] AC9 (S3, LEG-37 board gate) — On **both** a no-PSRAM board (m5stack-cardputer) and a PSRAM board (esp32-s3-devkitc or lilygo-t-embed-cc1101): kernel boots, launcher/shell comes up, `run <bin>` launches an app that exits cleanly back to the prompt without restarting the shell, and the run shows **no stack-canary trip and no WDT reboot** in `klog`. Verified: operator runs on each board, klog captured. (Covers both stack-alloc paths since task.c serves PSRAM and DRAM stacks.)

## Out of scope

- Any file in Group B (drivers) or Group C (arch HAL, `main/main.c`) — left on raw FreeRTOS.
- `vfs.h` esp_err_t migration (Phase 27), `hal_net.h`, sockets, `poll`/`select`, WiFi rewrite.
- Removing FreeRTOS; adding scheduler policy; `main.c` SDK split (Phase 28.5).
- bspgen-generated files, ROADMAP phase reordering.
- Resizing/unifying the `64`/`DUNEOS_APP_NAME_MAX` mirror in libdune.h/supervisor.h.

## Risks

- **LEG-37 (the headline risk):** S3 changes what every board links and recurses through (task-create and supervisor paths). A silent stack/heap regression surfaces as TLSF corruption + WDT reboot loops thousands of instructions away, not as a stack-overflow report. Mitigation: `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` is armed project-wide, and AC9 gates S3 on both boards before merge.
- **Semantic error-value drift:** a core caller that branched on `ESP_ERR_*` magnitude silently mis-branches on -errno. Mitigation: S3 audits every call site of the 6 functions in the same commit.
- **ABI mis-call:** forgetting the bump (if Q1 chooses to bump) lets a rebuilt-contract kernel run stale apps with the old error contract. Mitigation: AC6.
- **Memory:** OSAL wrappers must not add struct locals on the boot path (LEG-37 was exactly a one-local overflow on the 3584 B main_task stack). Keep wrappers `static inline` where on the hot/boot path; AC2/AC9 catch regressions.
- **Host/target divergence:** `osal_pthread.c` behaviour (e.g. counting-sem semantics, FromISR no-op) diverging from FreeRTOS gives false-green host tests. Mitigation: document each backend's deviation in the ADR; keep host tests to logic that does not depend on ISR context.

## Open questions

- Q1 (BLOCKING) — Bump `DUNEOS_ABI_VERSION` 3→4, or document the semantic change without a bump (since binary-compatible)? Options: (a) bump to 4 + rebuild all `.dap`; (b) no bump, add an abi.h note only; (c) bump and also deprecate the legacy `duneos_run`/`duneos_supervisor_launch` symbol aliases.
  Default: (a) bump to 4 and rebuild all apps — matches the CLAUDE.md "contract change ⇒ bump" convention, is safe for old binaries under the loader's `>` rule, and gives a clean record for Phase 27. Blocking because it determines S3's abi.h edit and whether a mass `.dap` rebuild is part of the deliverable; no default is safe to assume silently since it changes the shipped artifact set.
- Q2 — Do loader.c's mutex and `setjmp` checkpoint move to OSAL, or only the mutex? 
  Default: mutex → OSAL; `setjmp`/`longjmp` stay raw (they are not a scheduler primitive and ADR 016's captured-exit contract depends on their exact placement).
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Which PSRAM board is the S3 second gate: esp32-s3-devkitc (reference) or lilygo-t-embed-cc1101? 
  Default: esp32-s3-devkitc — it is the named reference board and exercises the PSRAM stack-alloc path with the fewest confounding peripherals.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — Does Phase 26 add an `osal_notify_*` surface now, or defer until a notification call site exists in core? 
  Default: defer — no task-notification use measured in core today; adding unused surface violates the "do not invent requirement" rule and the prose-economy norm.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).

## ADR

Yes — needs **ADR 050** (next free after 049). One-paragraph thesis: *OSAL is the kernel's single seam over the RTOS. It abstracts task lifecycle, delays/time, mutexes, binary & counting semaphores, queues/mailboxes, critical sections and the last-resort panic print — and deliberately NOT the scheduler choice (FreeRTOS stays), NOT the arch HAL (which OSAL time is built on, per ADR 009's driver/arch boundary), and NOT app-facing threading (apps keep POSIX pthreads via `duneos_api_t`). Two backends: `osal_freertos.c` on-target and `osal_pthread.c` on host; the host backend exists so OSAL-dependent core logic (supervisor completion, mailbox IPC, slot bookkeeping) becomes host-testable in `tests/host/` without ESP-IDF, the same pattern `test_captured_state.c` already uses.* The ADR file is written during the build, not now.

## Staging plan (4 increments, each builds + passes gates + merges green alone; risk rises last)

- **S1 — Introduce the seam (no behaviour change, no ABI bump).** Lands: `osal.h` + `osal_freertos.c` as thin pass-throughs; nothing calls them yet. Proves: `idf.py build` cardputer clean (AC1, AC2); `pytest` green (AC8). Safe alone: additive, zero call sites changed, dead-code-but-compiled. ABI: no.
- **S2 — Route the core through OSAL (no behaviour change, no ABI bump).** Lands: task.c, supervisor.c, init.c, klog.c, vfs_dev.c, vfs_tmp.c, loader.c mutex all call OSAL; direct primitives removed from those files (AC3). Public signatures still `esp_err_t`. Proves: cardputer `idf.py build` clean + the grep of AC3 empty + a cardputer smoke boot (shell up, `run` an app). Safe alone: mechanical one-to-one swaps, same values returned, no header/ABI change so no app rebuild. ABI: no.
- **S3 — Migrate public signatures + ABI bump (THE risky step, isolated + board-gated).** Lands: the 6 task.h/supervisor.h signatures → `int`/-errno (AC4, AC5), drop `#include esp_err.h` from those two headers, api.c cast removed, `DUNEOS_ABI_VERSION`→4 + changelog (AC6, subject to Q1), rebuild all `.dap`. Proves: AC9 on **both** boards (boot, launch, clean exit, no canary/WDT) — the LEG-37 gate. Safe alone: self-contained contract change, fully reversible, and the only stage that touches apps; merged only after two-board validation. ABI: **yes (→4)**.
- **S4 — Host backend + host tests (no ABI bump).** Lands: `osal_pthread.c` + `tests/host/test_osal_*.c` wired into the host `Makefile` and `tools/dbt.py test`. Proves: AC7 (`make -C tests/host` passes on gcc) + AC8 still green. Safe alone: host-only, no target binary or ABI effect; can even land before S3 if the PO defers the bump. ABI: no.

S1, S2, S4 are no-bump and individually trivial to revert; S3 is the single stage that changes the shipped ABI and the only one requiring hardware sign-off.

## Roadmap record

Moved verbatim from `ROADMAP.md`; the roadmap entry keeps its first sentences.

- [x] **`duneos_osal.h`** (shipped as `kernel/duneos_kernel/include/duneos/osal.h`, S1/S2, OSAL-02): task (plus `osal_task_current`/`_name`/`_stack_high_water`, `osal_core_id`, `osal_yield_from_isr`), mutex, sem, queue, time, critical-section (incl. ISR), `osal_panic_print`, the stack-overflow handler hook and — new in OSAL-02 — a software timer (`osal_timer_*`, needed by the supervisor's WDT tick) and the memory primitives `osal_mem_alloc`/`_calloc`/`_realloc`/`_aligned_alloc`/`_free`/`_info` with `OSAL_MEM_INTERNAL`/`EXTERNAL` (ADR 003) plus `EXEC`/`DMA`/`ANY`/`BYTE` classes for the kernel's own pools and accounting. Host-tested by `test_osal_mem`. This went beyond the single alloc/free pair the OSAL-02 spec named: the supervisor and the loader also realloc, calloc, over-align, take an executable pool and read heap statistics, and the spec's grep criteria forbid `heap_caps_*` there.
