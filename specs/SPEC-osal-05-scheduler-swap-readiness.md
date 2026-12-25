Status: APPROVED (orchestrator, owner autonomy mandate of 2026-12-20; drafted by factory-planner after the owner's scheduler questions)
Blocking questions: none
Priority: 3
Files scope: specs/SPEC-osal-05-scheduler-swap-readiness.md, kernel/duneos_kernel/include/duneos/**, kernel/duneos_kernel/src/osal*.c, kernel/duneos_kernel/src/osal*.h, kernel/duneos_kernel/src/pthread*, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/api.c, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/src/task.c, kernel/duneos_kernel/src/liveness_guard.c, kernel/duneos_kernel/src/diag/**, kernel/duneos_kernel/src/drivers/display/st7789_hw.c, kernel/duneos_kernel/src/drivers/gpio/**, kernel/duneos_kernel/src/drivers/input/**, kernel/duneos_kernel/src/drivers/ir/**, kernel/duneos_kernel/src/drivers/usb/drv_usb_cdc.c, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/Kconfig, kernel/duneos_loader/src/loader.c, arch/riscv32/hal/hal_dsi_display.c, arch/xtensa_esp32/hal/hal_eth.c, arch/xtensa_esp32s3/hal/hal_i2c.c, arch/xtensa_esp32s3/hal/hal_ir.c, arch/xtensa_esp32s3/hal/hal_logic.c, arch/xtensa_esp32s3/hal/hal_uart.c, arch/*/arch.cmake, platform/esp_idf/setup.cmake, sdkconfig.defaults, sdkconfig.osal*, .gitmodules, third_party/freertos-kernel, third_party/DEPENDENCIES.yaml, LICENSES/**, tests/host/**, tests/board/**, tools/dbt/tests/**, .github/workflows/ci.yml, docs/**, ROADMAP.md, CHANGELOG.md, CLAUDE.md, project/port-inventory.md, project/legacy-audit.md, .knowledge/**, docs/adr/050-osal-boundary.md, docs/adr/078-third-party-stacks.md, docs/dev/**, tools/dbt/tests/**, .github/workflows/ci.yml, NOTICE, ROADMAP.md, CHANGELOG.md, CLAUDE.md, project/**, arch/riscv32/hal/hal_usb.c, kernel/duneos_kernel/src/klog.c, kernel/duneos_kernel/src/app_arena.c, kernel/duneos_kernel/src/thread_reg.c, kernel/duneos_kernel/include/duneos/app_arena.h, kernel/duneos_kernel/include/duneos/thread_reg.h, kernel/duneos_kernel/include/duneos/task.h, kernel/duneos_kernel/src/drivers/usb/drv_usb_cdc_sync.c, kernel/duneos_kernel/src/drivers/usb/drv_usb_cdc_sync.h, kernel/duneos_kernel/src/drivers/ir/drv_subghz_rx.c, tools/dbt/tests/test_stop_sequence.py
Depends on: WIFI-BLOB-02 merged, for every stage. It adds the OSAL calls this spec builds on (event groups, recursive mutexes, `osal_in_isr`, `osal_ms_to_ticks`, `osal_max_priority`, `osal_task_sem`, the µs timer) and `tools/dbt/tests/test_rtos_fork_confinement.py`, and it edits the same `osal.h`, `osal_freertos.c`, `osal_pthread.c` and `tests/host/test_osal*`. Stage A's new files (the suite, the ADR text) can be drafted in parallel, but stage A merges after WIFI-BLOB-02. WIFI-BLOB-03..05 and NET-CORE-01 can run in parallel with stages A-E: they meet this spec only through the OSAL API.
Delivered when: THIS BRANCH (factory/osal-05cd) delivers stages OSAL-05B, OSAL-05C and OSAL-05D, after a first series of two-core fixes (S1, S2, S5, slot head); stage A is merged (PR #271); AC14 (task-local storage) stays open and goes with stage E; stage E is a later cycle of this spec. Each stage is delivered on its own, when the verifier approves its host and build criteria and its board runs pass headless before merge (LEG-37). Stage A: no board run. Stage B: the LEG-37 boot run on CardPuter USB 3-2, T-Embed USB 3-4, M5Stack Core /dev/ttyUSB0, and Guition USB 3-1 if connected. Stage C: the on-target conformance run plus the stage B boot run. Stage D: the per-driver runs of AC17. Stage E: `tests/board/posix-suite.yaml` and the RAM table on the three Xtensa boards. The milestone is delivered when stage E is.
Verified: factory-run-20261224-045516

Not in scope: every bspgen-generated file, boards/**, profiles/**, dependencies.lock, apps/**, sdk/**, libdune/**, third_party/cjson/**, third_party/littlefs/**, third_party/picolibc/**, third_party/nanosvg/**, kernel/duneos_kernel/src/drivers/net/**, kernel/duneos_kernel/src/vfs/**, arch/xtensa_esp32s3/hal/hal_wifi*.c, arch/xtensa_esp32s3/hal/wifi_blob*, arch/xtensa_esp32/hal/wifi_blob*, arch/xtensa_esp32s3/hal/hal_raw80211.c, arch/xtensa_esp32s3/hal/lwip_start_idf.c, arch/xtensa_esp32s3/hal/hal_lwip*.c, platform/esp_idf/duneos_hosted/**, firmware/**.


# SPEC — OSAL-05: make the OSAL a backend contract that a scheduler swap can rely on

## Context

**The owner's goal (2026-12-20).** A later single-core Cortex-M4 port (Flipper Zero, STM32WB55) must be able to run first on upstream FreeRTOS-Kernel, and later on a minimal scheduler (home-made, LK or RIOT core), without touching the layers above the OSAL. ESP targets stay on ESP-IDF's FreeRTOS. This spec writes no scheduler. It removes the frictions that exist today.

**What `origin/main` (dc28ade7) shows.**

- **17 files outside the backend include `freertos/*.h`:**
  - `arch/riscv32/hal/hal_dsi_display.c`: counting semaphore, give from an ISR.
  - `arch/xtensa_esp32/hal/hal_eth.c`: `portMUX`.
  - `arch/xtensa_esp32s3/hal/hal_i2c.c`: mutex.
  - `arch/xtensa_esp32s3/hal/hal_ir.c`: `vTaskDelay`.
  - `arch/xtensa_esp32s3/hal/hal_logic.c`: `portMUX`.
  - `kernel/duneos_kernel/src/diag/ble_probe.c`: task, binary semaphore, delay. It is only compiled with `DUNEOS_BLE_PROBE=1`.
  - `drivers/display/st7789_hw.c`: `vTaskDelay`.
  - `drivers/gpio/drv_gpio.c`: `portMUX`, binary semaphore, give from an ISR, `portYIELD_FROM_ISR`.
  - `drivers/gpio/drv_gpiochip_pcf8574.c` and `drv_gpiochip_sx1509.c`: mutex. Only kincony-A16 compiles pcf8574, and no board compiles sx1509.
  - `drivers/input/drv_input.c`: `portMUX`, `portENTER_CRITICAL_SAFE`, `xPortInIsrContext`, give from an ISR.
  - `drivers/input/enc_quadrature.c` and `hal_encoder_fallback.c`: `xTaskCreate`, `vTaskDelete`, `vTaskDelay`.
  - `drivers/ir/drv_ir.c` and `drv_subghz_rx.c`: `portMUX`, the `_ISR` critical sections, and `xSemaphoreCreateBinaryStatic`.
  - `drivers/usb/drv_usb_cdc.c`: `portMUX`, a counting semaphore, and a mutex taken with a 10 ms timeout (`:200`). `osal_mutex_lock` has no timeout.
  - `kernel/duneos_loader/src/loader.c`: `xTaskGetStackStart` (`:2175`) and `_Static_assert(portSTACK_GROWTH < 0)` (`:2171`).
- **FreeRTOS names that need no `freertos/` include.** `arch/xtensa_esp32s3/hal/hal_uart.c` uses `pdMS_TO_TICKS`, because ESP-IDF's UART API takes ticks. `liveness_guard.c:20` uses `configMAX_PRIORITIES`, which reaches it through `osal.h`.
- **`osal.h` is not hermetic.** Under `ESP_PLATFORM` it includes `freertos/FreeRTOS.h`, `freertos/task.h` and `esp_rom_sys.h`. It defines `osal_spinlock_t` as `portMUX_TYPE`, `osal_static_tcb_t` as `StaticTask_t` and `OSAL_NUM_CORES` as `portNUM_PROCESSORS`. It also defines the inline hot-path wrappers (`taskYIELD`, `xPortGetCoreID`, `uxTaskGetStackHighWaterMark`, `portYIELD_FROM_ISR`, `vTaskDelay`, `portENTER/EXIT_CRITICAL[_ISR]`, `esp_rom_printf`). They are inline on purpose, so the boot path gets no extra call frame (LEG-37).
- **What `supervisor.c` assumes about the scheduler.**
  - An exiting app task posts to `s_exit_queue` and suspends itself (`:2443`). The supervisor then deletes it (`:1213`).
  - The comment at `:1205-1212` explains why this is safe: "everything is pinned to Core 0, and we are the ones running", so the delete is "synchronous and complete". That is a property of ESP-IDF FreeRTOS plus core-0 pinning, not an OSAL promise. The header comment (`:9-16`) records the IDLE-reclaim hazard it avoids.
  - `threads_reap` (`:2315`) calls `osal_task_delete` on app threads from inside `osal_critical_enter(&s_thr_mux)`. Those threads are ESP-IDF pthreads, whose core affinity DuneOS does not set.
- **App-facing threading is ESP-IDF's pthread component**, wrapped by the kernel:
  - `supervisor.c:2262-2403`: create, join, detach, exit, self, an owner `pthread_key`, and `pthread_once`.
  - `symbols.c:265-460` and `:778-812`: cond with a clock, rwlock, mutex, sem, `sched_yield`.
  - The `api.c:380-388` table.
  - The ADR 050 POSIX-03 addendum keeps this outside the OSAL, and CLAUDE.md records the `pthread.c` assert lesson.
  - Keys and `pthread_attr_*` are already libdune's own (`libdune/src/libdune_key.c`, `libdune_pthread.c`).
- **The WIFI-BLOB-02 work in progress** (worktree `wifi-blob-01`) implements `osal_task_sem` in `osal_freertos.c` on ESP-IDF's `pthread_key_create`. The FreeRTOS backend therefore depends on the pthread component.
- **The host backend cannot express a contract today.**
  - In `osal_pthread.c`, `osal_task_delete` is `pthread_join` (it waits for the task to end; it does not stop it), and `osal_task_suspend`/`_resume` do nothing (`:124-137`).
  - `tests/host/test_vfs_devfs.c` (7 call sites) relies on "delete joins".
  - `OSAL_NUM_CORES` is 1 on host, and host priorities and `core_id` are ignored.
- **The tick and the cores.** `CONFIG_FREERTOS_HZ=1000` (`sdkconfig.defaults:16`). `osal_uptime_ms` reads the HAL µs clock, not the tick. No idle hook is registered. Task priorities in use are 1-3, 6 and `configMAX_PRIORITIES - 4`. `esp32c3-devkitc` (single-core RISC-V) is in the CI kernel build matrix.
- **ADR 078** (accepted) keeps the split of `osal_freertos.c` into standard and Espressif parts for "the first non-Espressif FreeRTOS target", and treats the `CONFIG_FREERTOS_SMP` trial as its own item.

### Candidate kernels and their licences (DuneOS is LGPL-3.0-or-later)

These come from memory, not from a check of the upstream repositories during this draft (see "could not verify").
- **Upstream FreeRTOS-Kernel: MIT** (since v10). It is compatible, and its GCC/Posix port runs on Linux.
- **LK (littlekernel): MIT.** Compatible.
- **Eclipse ThreadX: MIT** (relicensed in 2024). Compatible.
- **Zephyr: Apache-2.0.** Compatible with (L)GPL-3.0 in one direction (Apache-2.0 code may go into a (L)GPL-3.0 work), but not with GPL-2.0.
- **RIOT: LGPL-2.1, apparently `-only`** (file headers carry no "or later").
  - LGPL-2.1 §3 lets a copy be converted to GPL-2.0 "or a newer version", so it can enter a GPL-3.0 work. But that would make the kernel image GPL-3.0, losing the LGPL reasoning in `NOTICE`.
  - The usable path is RIOT's core as a separately identifiable LGPL-2.1 library, unmodified or with its changes published under LGPL-2.1, meeting §6 relinking.
  - It needs legal review before adoption, and RIOT's core is tied to its build and cpu layers.
- A home-made scheduler carries DuneOS's own licence.

## Scope

Five stages, each merged on its own, risk rising last.

1. **OSAL-05A — the contract and the conformance suite (host only, no target change).**
   - The OSAL semantic contract is written as numbered clauses in an ADR 050 addendum, mirrored in `osal.h` comments:
     - task lifetime, deletion and reclaim; self-exit; suspend;
     - priorities, preemption and time slicing;
     - the ISR-safe subset; the timer callback context;
     - critical sections and spinlocks on 1 and N cores;
     - stack size units and introspection; the stack-overflow hook;
     - tick and time base; task-local storage and its destructors;
     - idle and tickless readiness for PWR-02;
     - core affinity on fewer cores than requested.
   - A conformance suite under `tests/host/` encodes the clauses. It includes only `duneos/osal.h` and a runner header.
   - `osal_pthread.c` is brought up to the contract where a host can do it, for example delete and suspend of a task that is blocked in an OSAL call or suspended. Every other deviation is listed per clause.
2. **OSAL-05B — `osal.h` hermetic, the backend split, and a real FreeRTOS on host.**
   - `osal.h` includes no RTOS or SDK header, and backend-specific types and inlines move to a per-backend header. The inlines stay inline (LEG-37).
   - `osal_freertos.c` splits into a standard-API part and an Espressif part (ADR 078's split, brought forward because of the point below).
   - The suite also runs on host against the standard part, on upstream FreeRTOS-Kernel's GCC/Posix port, pinned as a class C submodule with a `DEPENDENCIES.yaml` entry. That gives host CI a real single-core priority scheduler.
   - `liveness_guard.c`'s `configMAX_PRIORITIES` goes through the OSAL.
3. **OSAL-05C — the supervisor and the loader on the contract only.**
   - The app exit, forced-kill and thread-reap paths rely only on contract clauses: reclaim is guaranteed whatever core the victim was on, and no TCB or stack is reused before the guarantee holds.
   - The ruling on `osal_task_delete` inside a critical section is applied to `threads_reap`.
   - `loader.c` gets its stack start and growth direction from the OSAL.
   - Task-local storage becomes an OSAL primitive: `osal_task_sem` and the supervisor's owner key use it, not ESP-IDF pthread keys.
   - An opt-in diag build runs the conformance suite on target.
4. **OSAL-05D — the driver and arch purge, with the ratchet.**
   - Each of the 17 files, plus `hal_uart.c`'s ticks, reaches the RTOS through `osal.h`, at constant behaviour: same timeouts, same static storage, same ISR paths.
   - The OSAL gaps the purge reveals are added:
     - a timed mutex lock (`drv_usb_cdc.c:200`);
     - static binary semaphores (`drv_ir.c`, `drv_subghz_rx.c`);
     - an either-context critical section (`drv_input.c`'s `_SAFE`).
   - A ratchet test pins the remaining RTOS references to the backend, and the WIFI-BLOB fork ratchet's allowlist shrinks.
5. **OSAL-05E — the app-facing pthread surface on the OSAL.**
   - DuneOS implements every pthread and POSIX semaphore name it exports today on OSAL primitives. That covers create/join/detach/exit/self, mutex (normal, recursive, error-check, timedlock), cond with its clock, rwlock, once, `sched_yield` and `sem_*`.
   - The kernel stops calling ESP-IDF's pthread component.
   - App-visible types, initializer values and errno behaviour stay identical, including EINTR and stop safe points (POSIX-03/04). It is host-tested on `osal_pthread.c` and on the FreeRTOS Posix-port backend.
   - This amends ADR 050's POSIX-03 addendum. The reason: the layers above the OSAL (`supervisor.c`, `symbols.c`, `api.c`) would otherwise need rewriting at any non-ESP-IDF port.

**Expected RAM effect** (the owner ranks RAM first; every figure is measured, these are expectations):
- **A:** 0 B on target.
- **B:** 0 B. Code moves, the inlines stay inline. Flash ±1 KiB.
- **C:**
  - about 0 B for the delete guarantee.
  - Task-local storage replaces ESP-IDF's pthread key list for kernel tasks: about 0 to −100 B.
  - The diag build is not shipped.
- **D:** about 0 B, because the static semaphores stay static. Each `xSemaphoreCreate*` that became dynamic would cost about 80-100 B of heap, which AC18 forbids.
- **E:** a saving is expected, because ESP-IDF's per-thread `esp_pthread_t` bookkeeping disappears and DuneOS's `thread_owner_t` and `join_rec_t` already exist. Its size is unknown, and whether the pthread component leaves the image depends on ESP-IDF's own users.

## Acceptance criteria

### OSAL-05A — contract and suite
- [ ] **AC1 — Written contract.** `docs/adr/050-osal-boundary.md` has an addendum headed "OSAL-05: the backend contract", with numbered clauses `C1`…`Cn` covering every topic in Scope 1. It includes at least these rulings:
  - **Delete of another task.** When `osal_task_delete` of another task returns, the victim runs no further instruction and the backend holds no reference to its TCB or stack, whatever core it was on.
  - **Self-delete.** What reclaim guarantees a self-delete has. Returning from a task function is forbidden.
  - **Suspend.** Suspend does not nest, and `osal_task_suspend(NULL)` does not return until resumed.
  - **Priorities.** 0 is idle, higher numbers win, and priorities are preemptive. The minimum count of levels and the levels the kernel uses are stated relative to `osal_max_priority()`.
  - **Time slicing.** Tasks of equal priority are time-sliced.
  - **ISR-safe subset.** It is listed by name.
  - **Timers.** Callbacks run in task context and must not block.
  - **Critical sections.** They nest per lock and mask preemption and interrupts on the caller's core. On N cores they exclude other cores holding the same lock. No blocking, allocating or task-lifecycle call is made inside, or the clause says otherwise, with its reason.
  - **Stacks.** Stack sizes are in bytes, and high water is in bytes.
  - **Stack-overflow hook.** It states the hook's context and what it may call.
  - **Time.** Delays and timeouts last at least the requested ms minus one tick period, and `osal_uptime_ms` is the HAL clock.
  - **Task-local storage.** Each destructor runs exactly once, in the ending task for a self-exit and in the deleter for a delete.
  - **Core affinity.** `OSAL_CORE_ANY` and core 0 are always valid. A `core_id` ≥ `OSAL_NUM_CORES` falls back to `OSAL_CORE_ANY` and returns 0.
  - **Idle and tickless.** It states what an idle or tickless backend must preserve, and lists the kernel's periodic wakeups (the 500 ms WDT timer, liveness guard, …).
  - `osal.h` cites the clause number at each declaration it constrains.
- [ ] **AC2 — Clauses and tests in step.** `tools/dbt/tests/test_osal_contract_coverage.py` passes. It reads the ADR and the suite from the git index, and fails when a clause has no test naming it, or a test names an unknown clause. A negative case built in `tmp_path` covers each.
- [ ] **AC3 — The suite is backend-neutral.** The suite's sources include only `duneos/osal.h`, the runner header and `<stdint.h>`, `<stdbool.h>`, `<stddef.h>`, `<string.h>`. `tools/dbt/tests/test_osal_suite_includes.py` enforces this, with a negative case.
  - Each test carries a tag: `portable`, or `scheduler` (priority preemption, time slicing, cross-core delete).
  - A backend may skip `scheduler` tests only, and the runner prints every skipped test by name.
- [ ] **AC4 — Runs on the host backend.** `make -C tests/host test` runs `test_osal_conformance` against `osal_pthread.c` with 0 failures and no skipped `portable` test. Among others it covers:
  - delete of a task blocked in `osal_sem_take` and of a suspended task (afterwards neither runs, and the TLS destructor ran once);
  - `osal_task_suspend(NULL)` with a resume;
  - mutex owner rules; queue FIFO order and copy;
  - counting-semaphore saturation;
  - timeout lower bounds;
  - nested critical sections;
  - timer period lower bound and auto-reload;
  - `core_id = OSAL_NUM_CORES` returning 0 and the task running.
  - Every host test that relied on "delete joins" (`test_vfs_devfs.c`) still passes, with its intent unchanged.
- [ ] **AC5 — Single-core path.** The suite is also built and run with `OSAL_NUM_CORES == 1` asserted at compile time in the runner. The kernel units built in `tests/host` that size arrays by `OSAL_NUM_CORES` still pass.
- [ ] **AC6 — Gates.** `python3 tools/dbt.py test` passes. `DUNEOS_ABI_VERSION` is unchanged.

### OSAL-05B — hermetic header, split, FreeRTOS on host
- [ ] **AC7 — Hermetic `osal.h`.** `kernel/duneos_kernel/include/duneos/osal.h` contains no `#include` of `freertos/`, `esp_` or `portmacro`, and no `ESP_PLATFORM` conditional (checked by `test_osal_confinement.py`). `gcc -fsyntax-only -I kernel/duneos_kernel/include` on a file that includes only `osal.h` succeeds.
- [ ] **AC8 — Inlines stay inline.** For `m5stack-cardputer` and `lilygo-t-embed-cc1101`, the cross `nm` of the kernel ELF lists no out-of-line `osal_critical_enter`, `osal_critical_exit`, `osal_delay_ms`, `osal_uptime_ms` or `osal_task_yield` symbol, just as before the stage. The command and its output are in the PR.
- [ ] **AC9 — Backend split.**
  - The standard part names none of the WIFI-BLOB fork identifiers (`xTaskCreatePinnedToCore`, `xTaskCreateStaticPinnedToCore`, `xPortGetCoreID`, `xTaskGetStackStart`, `portMUX_TYPE`, `portENTER_CRITICAL(`).
  - `test_rtos_fork_confinement.py` allows them only in the Espressif part, its backend header and the files stage D has not yet purged.
- [ ] **AC10 — Suite on upstream FreeRTOS.**
  - `third_party/freertos-kernel` is a pinned submodule.
  - It has a `third_party/DEPENDENCIES.yaml` entry (class C, MIT, `LICENSES/MIT.txt`) that passes `test_dependencies_manifest.py`.
  - `make -C tests/host test` runs `test_osal_conformance_freertos` (standard part on the GCC/Posix port, one core) with 0 failures and 0 skipped tests, `scheduler` tests included.
  - A missing submodule makes the gate fail and name it. It is never skipped silently (LEG-38).
- [ ] **AC11 — Build and boot.**
  - `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for every board in `boards/`, `esp32c3-devkitc` included.
  - LEG-37 boot run: 3 cold boots per board on CardPuter 3-2, T-Embed 3-4, M5Stack Core /dev/ttyUSB0 and Guition 3-1 (if connected), with a boot-stack margin ≥ 844 B and idle INTERNAL free from `free`.

### OSAL-05C — supervisor and loader on the contract
- [ ] **AC12 — The supervisor relies on the contract only.** `supervisor.c`'s comments and code name no IDLE-task, termination-list or "pinned to Core 0" assumption as the reason a delete is complete. Each such site cites the contract clause instead (checked by grep in `test_osal_confinement.py`: none of `xTasksWaitingTermination`, `IDLE`, `portCLEAN_UP_TCB` outside a historical note that names the clause).
- [ ] **AC13 — The loader has no FreeRTOS.** `loader.c` includes no `freertos/` header and names no FreeRTOS identifier. `captured_free_stack` gets the stack start and growth direction from the OSAL. The cross `objdump -d` of the CardPuter kernel shows that `captured_free_stack` (or its inlined caller) still reads the stack start (SUP-02 lesson); the excerpt is in the PR.
- [ ] **AC14 — Task-local storage.** `osal.h` declares task-local storage with destructors. `osal_task_sem` and the supervisor's thread owner use it. `xtensa-esp32s3-elf-nm -u` on the kernel component archive shows no `pthread_key_create`/`pthread_getspecific`/`pthread_setspecific`/`pthread_once` referenced from `osal_freertos*.o` or `supervisor.c.obj`. The suite covers the destructor clause on both host backends.
- [ ] **AC15 — On-target conformance.**
  - An opt-in build (an overlay applied by `platform/esp_idf/setup.cmake`, like `sdkconfig.ble-probe`, in no shipped profile) runs the suite at boot and prints one result line per test, then a summary.
  - The summary shows 0 failures and 0 skipped tests, `scheduler` tests included.
  - The suite includes a cross-core delete of a busy task on N=2, and a busy task pinned to core 1 on a dual-core target.
  - This holds on the CardPuter (3-2) and the M5Stack Core (/dev/ttyUSB0), and on the Guition (3-1) if connected.
  - The board is then reflashed with its normal image. The transcript of each run is in the PR. `docs/dev/` describes how to run it, without ticket IDs.
- [ ] **AC16 — Regression.**
  - On CardPuter and T-Embed: `tests/board/smoke.yaml`; `run test_crash` returns to the prompt; and a service restart loop (an `init.yaml` service with `restart: always` that is killed 10 times) shows INTERNAL free within 256 B of its first value.
  - The AC11 boot run is repeated.

### OSAL-05D — purge and ratchet
- [ ] **AC17 — Each driver moved, with a run on its board.** None of the 17 files listed in Context, nor `hal_uart.c` or `liveness_guard.c`, includes `freertos/` or names a FreeRTOS identifier outside comments. Each is checked on a board that compiles it:
  - **CardPuter (3-2):** keyboard input through `bin/input` or the launcher (`drv_input`, `drv_gpio`); USB shell over CDC (`drv_usb_cdc`); the `logic` capture command (`hal_logic`); IR transmit without sound (`drv_ir`, `hal_ir`); the I2C scan (`hal_i2c`).
  - **T-Embed (3-4):** encoder navigation (`enc_quadrature`, `hal_encoder_fallback` as built); `/dev/fb0` (`st7789_hw`); sub-GHz receive opened and closed (`drv_subghz_rx`).
  - **M5Stack Core:** buttons (`drv_gpio`, `drv_input`).
  - **Guition, if connected:** a display frame (`hal_dsi_display`).
  - **Build-only:** `hal_eth.c` and `drv_gpiochip_pcf8574.c` on kincony-A16, and `ble_probe.c` with `DUNEOS_BLE_PROBE=1` on the CardPuter.
  - `drv_gpiochip_sx1509.c`, which no board compiles, passes a `gcc -fsyntax-only` check against `tests/host/stubs`, run by `make -C tests/host test`.
  - Each run's transcript is in the PR.
- [ ] **AC18 — Behaviour and storage are constant.**
  - Every converted timeout keeps its value: 10 ms CDC write lock, 100 ms UART read, `portMAX_DELAY` becomes `OSAL_WAIT_FOREVER`.
  - `drv_ir.c` and `drv_subghz_rx.c` keep statically allocated semaphores.
  - Every task created by a converted file keeps its stack bytes, priority and core.
  - `test_ram02_static_ram.py` passes.
  - The PR lists each conversion in a table (file, before, after).
- [ ] **AC19 — Ratchet.** `tools/dbt/tests/test_osal_confinement.py` passes. It reads the git index (LEG-38) and scans `kernel/`, `lib/`, `arch/` and `platform/` for `#include` of `freertos/` and for FreeRTOS identifiers outside comments: `x/v/ux/pc/ul` followed by `Task`, `Queue`, `Semaphore`, `Timer`, `EventGroup`, `StreamBuffer` or `Port`; `port*`, `pd*` and `config*` macros; the FreeRTOS `*_t` types. They may appear only in an allowlist where each entry carries a reason: the FreeRTOS backend files, their backend header, and `platform/esp_idf/**` (SDK glue by definition, ADR 065). A file constructed in `tmp_path` outside the list makes it fail. The allowlist names no file under `kernel/duneos_kernel/src/drivers/`, `kernel/duneos_loader/`, `lib/` or `arch/*/hal/`.
- [ ] **AC20 — RAM.** For the CardPuter and M5Stack Core (no PSRAM), and for the T-Embed, the PR records idle INTERNAL free and largest block before and after the stage, three boots each. Neither drops by more than 128 B.

### OSAL-05E — pthreads on the OSAL
- [ ] **AC21 — Exported names on DuneOS's own layer.**
  - Every pthread, `sem_*` and `sched_yield` row of `symbols.c`, and every pthread member of the `api.c` table, resolves to a DuneOS function built on `osal.h`.
  - `xtensa-esp32s3-elf-nm -u` on the kernel component archive shows no reference to ESP-IDF's pthread or POSIX-semaphore implementation from DuneOS objects. The output is in the PR.
  - The CLAUDE.md lesson on ESP-IDF pthread asserts and the ADR 050 POSIX-03 addendum are corrected wherever they appear (grep).
- [ ] **AC22 — Host tests.** `make -C tests/host test` runs a `test_pthread_layer` suite against `osal_pthread.c` and against the FreeRTOS Posix-port backend, 0 failures each. The layer's functions have DuneOS names, so they do not clash with host libc. The suite covers:
  - join returns the exit value; join of self is EDEADLK; join of a detached thread is EINVAL;
  - detach before and after the thread ends frees its record;
  - `pthread_exit` from an app main task ends the app, not the board;
  - each mutex type, including recursive depth and error-check EPERM/EDEADLK, and timedlock with ETIMEDOUT;
  - cond `timedwait` on `CLOCK_MONOTONIC` and `CLOCK_REALTIME`, with signal and broadcast;
  - rwlock readers against a writer; `once` under contention;
  - `sem_*` with timedwait;
  - EINTR on a delivered stop request at each existing safe point.
- [ ] **AC23 — The ABI stays put.**
  - `test_libc_layout.py` and `test_api_layout.py` pass.
  - A new layout test asserts that the size and alignment of `pthread_t`, `pthread_mutex_t`, `pthread_cond_t`, `pthread_rwlock_t`, `pthread_once_t` and `sem_t`, the static initializer values, and the `PTHREAD_MUTEX_*` and `PTHREAD_CREATE_*` constants in the app headers are equal to the kernel's.
  - `DUNEOS_ABI_VERSION` stays 12. If the Builder finds a value that cannot be kept, the stage bumps to 13 with an `abi.h` note instead, and the PR says why.
- [ ] **AC24 — Board runs and RAM.**
  - `tests/board/posix-suite.yaml` and `posix-05-06.yaml` pass headless on CardPuter 3-2, T-Embed 3-4 and M5Stack Core /dev/ttyUSB0. `test_pthread` runs, and `run test_crash` returns to the prompt.
  - The PR records idle INTERNAL free, and the heap cost per live thread (measured by a board script the stage adds under `tests/board/`), before and after.
  - Idle free does not drop on any board. The per-thread cost is not higher than before.
  - Flash and DRAM per component come from the board map (`dbt deps report` if WIFI-BLOB-01 has merged).
- [ ] **AC25 — Docs at every stage.**
  - `ROADMAP.md` Phase 26 lists OSAL-05A..E with their status.
    - Stage A also records the owner's horizon of 2026-12-20 in `ROADMAP.md`: Phase 29 becomes "First non-ESP-IDF port: Flipper Zero (STM32WB55)", with the RP2040 / Pico W moved after it; the agreed order (Xtensa milestone and Phase 34 on ESP-IDF FreeRTOS, the `CONFIG_FREERTOS_SMP` trial, OSAL-05, the Flipper port on upstream FreeRTOS first, then a minimal scheduler as a second OSAL backend on the Flipper adopted only if measured better, back-port to Xtensa/RISC-V only after those leave ESP-IDF); the candidate schedulers with their licences (RIOT LGPL-2.1 needs legal review).
  - `CHANGELOG.md` has an entry per merged stage.
  - `project/port-inventory.md` marks the RTOS rows that moved.
  - `docs/dev/` describes the OSAL contract and the conformance suite as product documentation (`test_wiki_is_product_docs.py` passes).
  - `CLAUDE.md`'s Phase 26 row and repository structure reflect each stage.

## Out of scope

- Writing a new scheduler, and any STM32 / Flipper Zero / Cortex-M port, toolchain plugin or relocation code.
- Changing the RTOS of any ESP target. The `CONFIG_FREERTOS_SMP` trial stays ADR 078's separate item; stage B's standard-API backend is what that trial would compile.
- ESP-IDF's own internal FreeRTOS users (drivers, TinyUSB, esp_timer, the WiFi blob adapter of WIFI-BLOB-03..05).
- The non-RTOS SoC coupling of kernel files: `supervisor.c`'s Xtensa exception handler and `esp_system.h`, and the other `esp_*` includes. They stay rows of `project/port-inventory.md`.
- The TWDT and its idle-task watch (platform). A `dbt sim` target. PicoLibc for the kernel. lwIP's `sys_arch`, which will use this OSAL but is ADR 078's lwIP item.
- Any bspgen-generated file, and any new board.

## Risks

- **LEG-37.**
  - Stage B moves the boot-path inlines.
  - Stage C changes the delete path every app exit takes.
  - Stage E replaces every app's threading.
  - Each needs its board runs before merge. `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` names an overflow in one run.
- **The delete guarantee on two cores.** On ESP-IDF FreeRTOS and upstream SMP, a delete of a task running on the other core defers part of the cleanup to IDLE. Meeting C-delete may need a wait in the backend: correct, but it can add latency to `threads_reap`'s loop. AC15's cross-core test is what proves it on target.
- **`osal_task_delete` inside a critical section** (`supervisor.c:2315`). If the contract forbids it, `threads_reap` changes on a path that guards freed code pools (POSIX-07).
- **Host-backend semantics change.** Making delete stop a task, rather than join it, can mask or reveal ordering bugs in existing host tests. AC4 keeps their intent, not their mechanics.
- **The FreeRTOS GCC/Posix port in CI** uses signals and real time. It can be flaky under load. Timing assertions use lower bounds and generous upper bounds only.
- **ISR paths.**
  - The converted ISR calls run from flash, like today, which is safe only while no IRAM ISR exists (RAM-02). A future `IRAM_ATTR` ISR would need IRAM OSAL calls.
  - IR edge timing in `drv_ir`/`drv_subghz_rx` must not gain work inside the critical section.
- **pthread replacement (E).** The behaviours are subtle: priority inheritance of mutexes, rwlock fairness, recursive depth, EINTR points. The app headers' initializer values come from the toolchain's Espressif POSIX layer, and a mismatch breaks every statically initialized mutex in apps; AC23 catches it.
  - ESP-IDF components may still pull in the pthread component, so the flash saving may be nil.
- **RAM.** Static semaphores must stay static (AC18). Task-local storage must not add a slot to every TCB beyond what pthread keys already use.
- **CardPuter sysbin margin.** It is close to its block margin (POSIX-02 lesson), but this spec changes only the kernel, not the apps.

## Open questions

- Q1 — Bring the split of `osal_freertos.c` and the upstream FreeRTOS host backend forward to stage B (this spec), or keep WIFI-BLOB's Q8 default (split at the first non-Espressif target)?
  Default: bring it forward. A conformance suite proven only against a pthread emulation does not show that a FreeRTOS-Kernel backend is safe. The Posix port gives a real priority scheduler with one core on host CI today, and covers Scope 5 with a real scheduler. The cost is one MIT submodule and code moved, at 0 B on target.
- Q2 — pthreads on the OSAL now (stage E), or later?
  Default: now, last stage. Without it, `supervisor.c`, `symbols.c` and `api.c` (layers above the OSAL) must be rewritten at any non-ESP-IDF port, which is what the owner wants to avoid. It also removes the ESP-IDF assert class and the delete-a-pthread bookkeeping gap. Alternative: defer it to the port and keep the POSIX-03 addendum.
- Q3 — A `core_id` above the target's core count: fall back to `OSAL_CORE_ANY` silently (a), or return `-EINVAL` (b)?
  Default: (a). Affinity is a placement hint, and code written for two cores must run unchanged on one. DuneOS's correctness-relevant pinning uses only core 0, which always exists.
- Q4 — Priority inheritance on `osal_mutex`: required by the contract, or optional and declared by the backend?
  Default: optional and declared. The kernel must not depend on it for correctness. The ESP backend keeps it, and stage E's app mutexes inherit what the backend gives. A minimal scheduler without it is allowed but must say so.
- Q5 — An idle-hook or tickless API now?
  Default: no API, because there is no consumer, and PWR-02 is blocked on Phase 31. The contract only records what a tickless backend must preserve (timers late, never early; the HAL clock running across light sleep) and lists the kernel's periodic wakeups.
- Q6 — Where the on-target suite runs: bench boards only (a), or the CI QEMU job as well (b)?
  Default: (a), CardPuter and M5Stack Core, plus the Guition if connected. Whether Espressif's QEMU runs the S3's second core faithfully is unverified. (b) can be added later as an opt-in `--qemu` gate.
- Q7 — Single-core coverage on an ESP chip: the `esp32c3-devkitc` build gate only, or also a `CONFIG_FREERTOS_UNICORE` S3 image?
  Default: the build gate, plus the Posix-port host run of Q1. Bspgen refuses raw kconfig overrides, no C3 is on the bench, and the real single-core target (Cortex-M4) is the port's business.
- Q8 — An `osal_mutex` timed lock, or rewrite `drv_usb_cdc.c`'s 10 ms take as trylock plus retry?
  Default: add a timed lock to the OSAL (`int`, -ETIMEDOUT). The timeout semantics stay identical (AC18), and the CDC flush lesson depends on not blocking.
- Q9 — RAM ceilings: 128 B at idle for stages B-D, no drop for E.
  Default: as written. They can be measured with `free`, and the owner ranks RAM first. NET-RAM-01's method replaces them once it has merged.

## Orchestrator notes for stage B (2026-12-24)

- Base: `train/2026-12-24` (ABI 21), not `dc28ade7`. The file list and line numbers of Context are of 2026-12-20: `drivers/input/btn_irq.c` is new and includes `freertos/`. Re-read before editing. The questions keep their defaults (Q1: the split and the FreeRTOS host backend come now).
- Constant behaviour. RAM and boot stack are the owner's first concern: no new call frame on the boot path (AC8), static RAM and the kernel image size compared with the base commit for the CardPuter, the T-Embed, the M5Stack Core and the Guition, figures in the hand-back.
- **No board in this cycle**: never flash, never open a serial or MTP port, never call esptool. The boot run of AC11 is a row in `project/roadmap/board-runs-pending.md`; the orchestrator runs it. The Verifier judges the rest.
- `.duneos_board` may change in this worktree for the kernel builds, one at a time; put `m5stack-cardputer` back.
- Pin the `third_party/freertos-kernel` submodule to a released tag, unpatched, and check its licence in the checkout itself: the licence list of Context comes from memory. The new submodule must not enter any target image.
- The host FreeRTOS run must not be flaky on a loaded CI machine: lower bounds, generous upper bounds, and repeat the suite at least 50 times before handing over.
- `docs/` is product documentation (no ticket ID, phase or board run); ADRs may carry them. Restore a file with `git show <rev>:<path> > <path>`; `git checkout -- <path>`, `git restore`, `git reset` and `git stash` stop the cycle. No worktree or build in /tmp.

## Stages C and D brought up to the code of 2026-12-24 (OSAL-05CD)

The spec above was written before STOP-FORCE-01 (kernel sections, `slot_watch`, `sv_lock`, one section around launch and spawn, ADR 060) and before the study of two cores (`_tmp/study-smp-2026-12-24.md`). Where the two disagree, STOP-FORCE-01's guarantees win. What changed, stage by stage:

**A first series, before stage C** (defects of files this spec edits, found by the study and each checked in the code):
- S1 holds: the arena heap had no lock (TLSF-ARENA). `app_arena.c` now takes every arena call under one spin lock; a spin lock, because the reap must never wait on a lock a killed task held. `tests/host/test_app_arena.c`.
- S2 holds, with a correction: `app_task_entry` already installs the handlers on its own core, but the app main tasks are pinned to core 0, so no task ever ran the install on another core. A one-shot task pinned to each other core installs them at start; nothing on a one-core chip (`OSAL_NUM_CORES` is 1, the loop is empty), and RISC-V has no per-core table (the whole block is Xtensa's).
- S5 holds: `duneos_send` read the mailbox after the lock. The send now stays inside the lock the exit path clears the mailbox under.
- `s_slot_head`: release store, acquire load.
- S3, S4 (priorities), S6 (app atomics) and affinity are the owner's and are not touched.

**Stage C**
- AC12 changes. "No IDLE-task or pinning assumption" is not met by citing a clause next to the old rule: the forced stop relied on "pinned to core 0, below the supervisor" so that the victim could not run between the check and the delete (`supervisor.c`), and `threads_reap` deleted inside a critical section (C2, C9). A new clause **C20** (stop another task: `osal_task_suspend` returns once the task runs on no core) replaces the rule. The forced stop is now suspend, check against the kernel sections, then delete or resume, with the check under the lock a section's entry takes, run before the stop (an early refusal, no stop for nothing) and again after it. `threads_reap` claims a victim under `s_thr_mux`, stops it outside the lock and checks it against its sections again; a claimed thread's own exit path waits instead of leaving or unlinking. The three guarantees of STOP-FORCE-01 are kept as they were: a task inside a section is never deleted, a stop is requested and completed at a safe point, and the supervisor never waits on a lock a deleted task held.
- A clause **C21** (memory order of give, send, unlock, leave) is written, because the supervisor's lock-free walkers rely on it. The other clauses of the study are listed in ADR 050 and written when a stage relies on them.
- AC14 (task-local storage as an OSAL primitive, the supervisor's owner key on it) is not done in this stage. The owner key is an ESP-IDF pthread key because its destructor order against the app's own pthread key destructors is what makes a thread's allocations resolve to a live owner until the last one ran (`thread_owner_release`, ADR 050's POSIX-03 addendum); it moves with the pthread surface (stage E) or not at all. `osal_task_sem` keeps its ESP-IDF pthread key behind the backend (C16), as in stage B.
- AC15 (an on-target conformance build) is a board criterion: it is a row of `project/roadmap/board-runs-pending.md`, together with the boot run, a forced stop of an app that runs on core 1 once priorities allow it, and the restart loop of AC16.
- `loader.c`: the stack start and the growth direction come from the OSAL (`osal_task_stack_start`, `OSAL_STACK_GROWTH`, inline on target: the same code as before).

**Stage D**: see the table of files in the delivery notes below the list of gaps it adds to the OSAL. The ratchet's allowlist and the list of what still names FreeRTOS or ESP-IDF in the common code are recorded where the ratchet lives, `tools/dbt/tests/test_osal_confinement.py`.
