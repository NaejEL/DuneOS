# SPEC — SCHED-01: DuneOS's own scheduler core, proven on the PC

Status: APPROVED (owner, design of 2026-12-24; defaults of Q1 to Q6 taken)
Blocking questions: none
Files scope: specs/SPEC-sched-01-core-on-the-pc.md, lib/sched/**, kernel/duneos_kernel/src/osal_dsched.c, tests/host/sched/**, tests/host/Makefile, tests/host/.gitignore, tools/dbt/tests/test_dsched_pure.py, .github/workflows/ci.yml, docs/adr/086-own-scheduler-core.md, docs/adr/050-osal-boundary.md, docs/adr/README.md, docs/testing.md, ROADMAP.md, project/roadmap/platform.md, project/sched-figures.md, CHANGELOG.md, NOTICE, LICENSES/**
Depends on: a base that contains OSAL-05C/D (clauses C20 and C21), that is `train/3` or later.
Delivered when: the verifier approves AC1 to AC24. No board is needed: no image links this code.

## Context

The owner approved the design on 2026-12-24 (`design-scheduler-2026-12-24.md`). This spec is its stage 2: the core on the PC. Stage 3 is QEMU, stage 4 the RP2350 as a bare image. The four Espressif boards keep FreeRTOS.

Already in the repository:
- `duneos/osal.h` and clauses C1 to C21 of ADR 050: what a backend promises.
- `tests/host/osal_conformance_suite.c`: 53 backend-neutral tests. Its two-core tests have never run on any backend in the tree.
- `lib/elf`, `lib/st7789`: the model for a pure library compiled in place.

## Scope

### 1. Files

| Path | Content |
|---|---|
| `lib/sched/include/duneos/dsched.h` | Public interface |
| `lib/sched/include/duneos/dsched_port.h` | What a chip provides (section 2). Includes `duneos/dsched_port_arch.h`, found by the include path, as `osal_backend.h` is |
| `lib/sched/dsched_internal.h` | Shared structures and the functions the files below call in each other |
| `lib/sched/dsched.c` | State, lock, ready queues, choice of the next task, task lifecycle |
| `lib/sched/dsched_timer.c` | Per-core timer queue in µs, timeouts, next event |
| `lib/sched/dsched_class.c` | Hard and ordinary classes, budgets, weights, placement, accounting |
| `lib/sched/dsched_sync.c` | Semaphore, mutex, queue, event group |
| `lib/sched/dsched_service.c` | Timer-service task: callbacks, and return of a finished task's storage |
| `lib/sched/port/posix/` | PC port, real time and real parallelism |
| `kernel/duneos_kernel/src/osal_dsched.c` | OSAL backend; in no `sources.cmake`, so in no image |
| `tests/host/sched/` | Simulator, explorer, scenarios, mutations, tests, `*.mk` |

- C17, `int` 0/-errno, no allocation: the caller owns all storage. Only `<stdint.h>`, `<stdbool.h>`, `<stddef.h>` and the library's own headers.
- The prefix is `dsched_`. Plain `sched_` would collide with POSIX (`sched_yield`, `sched_setscheduler`).

**Two PC ports, because one cannot do both jobs.** The suite contains tasks that spin without calling the OS. In virtual time such a loop never ends, so the suite needs real time and real preemption (`port/posix`: one host thread per core). Finding races needs the opposite: one host thread, virtual time, every order chosen by the test (the simulator).

### 2. Port interface

| The chip provides | Contract |
|---|---|
| `DSCHED_NUM_CORES` | Compile-time constant |
| `dsched_port_irq_off()` / `_irq_restore(s)` / `_in_irq()` | Masks every interrupt that may call the core, on this core only; nests through the returned state |
| `dsched_port_core_id()` | N > 1 only |
| `dsched_port_lock()` / `_unlock()` | The one scheduler lock, interrupts already off, acquire/release order. N > 1 only |
| `dsched_port_ipi(core)` | Directed interrupt; the target runs `dsched_on_ipi()`. N > 1 only |
| `dsched_port_now_us()` | 64-bit, never goes back, same value on all cores |
| `dsched_port_timer_arm(deadline_us)` | This core's one-shot. A past deadline fires at once, `UINT64_MAX` disarms. The interrupt runs `dsched_on_timer()` |
| `dsched_port_ctx_init(stack, size, entry, arg)` | First context of a task |
| `dsched_port_switch_request()` | This core goes through `dsched_switch()` now, or as soon as interrupts come back on |
| `dsched_port_idle_wait()` | Called with interrupts off; sleeps until one arrives, returns at once if one is already pending |
| `dsched_port_panic(why)` | Never returns |

The chip calls `dsched_start()` on each core, `dsched_on_timer()`, `dsched_on_ipi()` and `next = dsched_switch(saved)`.

**Switch contract (Q1).** The port saves the outgoing context completely, leaves the outgoing task's stack, then calls `dsched_switch()`. A task that is current on a core is in no ready queue. If it is woken before its switch, only its state changes. No other core can therefore start a task whose registers are still being saved.

**Critical sections.** A wake made inside a critical section never switches before the outermost exit. Lock order is `osal_spinlock_t`, then the scheduler lock. The core calls nothing outside itself while holding its lock.

### 3. Levels

| Level | Who | Rule |
|---|---|---|
| 0 | Idle, one per core | – |
| 1 | Ordinary | Ordered by weighted consumed time |
| 2-31 | Kernel services | FIFO or RR, trusted, no budget. OSAL priority `p` is level `p + 1`; `osal_max_priority()` is 30 (Q3) |
| 40 | Timer service | FIFO |
| 64-95 | Hard, app (32 levels) | FIFO or RR, always with a budget |
| 128-159 | Hard, radio | FIFO, trusted, no budget |

Compile-time defaults: 10 ms slice, FIFO/RR budget of 950 ms per 1000 ms, mutex chain limit of 4.

### 4. Behaviour

- **Ready queue.** One sorted list per core. FIFO keeps its place when preempted; RR goes behind its equals when its slice ends.
- **Placement.** Each task has a home core, taken from a role (I/O or app), and a set of allowed cores. On one core both roles are core 0. An idle core takes a ready "any" task and runs it below all its own work.
- **Budgets.** Enforced from the timer interrupt. A spent budget makes the task ordinary until its next period, counts one overrun and calls a hook, with the lock released.
- **Ordinary class.** Smallest weighted time first; `nice` -20 to 19 with Linux's weights. A waking task gets at most one slice of credit.
- **Tickless.** A core's timer is armed only for a timeout, a timer, a budget end, or a slice when two tasks share a level.
- **Mutexes.** Inheritance works across cores and across several held mutexes, and is recomputed at each unlock and when a waiter leaves. Waiters queue by priority.
- **Tasks.** Create, self-delete, delete, suspend, resume, yield, sleep, sleep until an absolute time: C1 to C4, C20 and C2 on any core. One storage word per task carries `osal_task_sem`.
- **Stack guard.** Checked at each switch-out; the C14 handler is called from there.
- **Accounting.** Consumed µs per task and idle µs per core. Interrupt time is charged to the interrupted task.
- **Bounded locked sections.** A call that wakes several waiters, or expires several timers, releases the lock between two of them.

### 5. Steps

One cycle of a day or less each, one owner per file.

| Step | Owns | Delivers | Needs |
|---|---|---|---|
| **S1 Core and simulator** | the three headers, `dsched.c`, `dsched_timer.c`, `tests/host/sched/sim/`, `core.mk`, `Makefile`, `.gitignore`, `test_dsched_pure.py`, ADR 086 and its index row | Fixed priorities, timeouts, lifecycle, N virtual cores. AC1-AC5 | – |
| **S2 Objects and OSAL backend** | `dsched_sync.c`, `dsched_service.c`, `osal_dsched.c`, `sync.mk`, `osal.mk`, conformance runner, ADR 050 addendum | AC6-AC10 | S1; S3's PC port for AC10 only |
| **S3 Classes, placement, PC port** | `dsched_class.c`, `port/posix/`, `class.mk`, `posix.mk` | The PC port first, then the classes. AC11-AC16 | S1 |
| **S4 Proof and figures** | `tests/host/sched/explore/`, `mutants/`, `figures.mk`, `project/sched-figures.md`, `ci.yml`, `docs/testing.md`, ROADMAP, CHANGELOG | AC17-AC24 | S1 to start; S2 and S3 to finish |

- S1 commits the three headers first, with stubs of the class, sync and service files. S2, S3 and S4 start from that commit.
- `tests/host/Makefile` gets one line, `include sched/*.mk`, so nobody else edits it.
- After S1 merges, a change to a header or to `dsched.c` is one separate commit announced to the other builders.
- Nobody edits `osal_conformance_suite.c`: the OSAL-05 target run may be using it. A test that looks wrong is reported, not changed.

## Acceptance criteria

Simulator tests run for 1, 2 and 4 virtual cores unless stated, all through `make -C tests/host test`.

**S1**
- [ ] AC1 — `tools/dbt/tests/test_dsched_pure.py` passes. Read from the git index, `lib/sched/*.c` and its headers include only the three standard headers and their own, and name no allocator, SDK, RTOS or chip. A copy with `#include <stdlib.h>` added fails.
- [ ] AC2 — `test_dsched_core`: on each core the running task is always the highest ready one among tasks that must run there, checked after every simulator step. FIFO keeps its place, RR rotates, and 100 tasks at mixed levels run in the expected order.
- [ ] AC3 — `test_dsched_timer`:
  - No timeout ends early. 1000 random timeouts end in deadline order, at the exact virtual µs when the core is free.
  - One lone ordinary task computing for 10 s causes 0 timer interrupts.
  - A 10 ms sleeper causes 100 per second on its core and 0 on the others.
- [ ] AC4 — `test_dsched_task`: delete, suspend and resume of a task that is ready, running on another core, blocked, sleeping or already suspended meet C2, C3, C4 and C20. Its storage is poisoned as soon as the call returns (or the self-delete hand-back arrives), and is never touched again.
- [ ] AC5 — The same seed gives a byte-identical event trace twice, and a printed schedule string replays the same trace.

**S2**
- [ ] AC6 — `test_dsched_sync`: C11 and C12 semantics, waiters served by priority then arrival, task and interrupt forms.
- [ ] AC7 — `test_dsched_mutex`:
  - The owner takes the highest waiter's level, on another core and through a chain of 3 mutexes.
  - It keeps the right level when it releases one of two contended mutexes.
  - It drops when a waiter times out, is suspended or is deleted.
  - A chain of more than 4 stops there and is counted.
- [ ] AC8 — `test_dsched_service`: one-shot, reload, stop and re-arm. A stopped timer never fires afterwards, even if it was expiring on another core.
- [ ] AC9 — A semaphore given inside a critical section, itself nested in another, wakes a higher task only at the outermost exit, on 1 and 2 cores.
- [ ] AC10 — `test_osal_conformance_dsched_1`, `_2` and `_4` run the unchanged suite on the PC port: 50, 53 and 53 tests, `0 failed, 0 skipped`. Each binary passes 20 runs in a row; the log is given.

**S3**
- [ ] AC11 — `test_dsched_posix`: on 1, 2 and 4 host-thread cores, a task that never calls the OS is preempted, a directed interrupt reaches a spinning core, and 1,000,000 locked increments from all cores lose none.
- [ ] AC12 — `test_dsched_budget`, on virtual time:
  - A FIFO task that never sleeps gets 950 ms ± 1 slice of each second, and an ordinary task gets the rest.
  - A task with a 2 ms budget per 10 ms is demoted at 2 ms and back at its next period.
  - The hook fires once per overrun, without the lock.
  - A trusted level is never demoted.
- [ ] AC13 — `test_dsched_fair`:
  - Over 10 s, two `nice 0` tasks differ by at most one slice.
  - `nice 0` against `nice 5` splits 75.3 / 24.7 % ± 1 point.
  - With 8 computing tasks, a waking sleeper runs within one slice.
  - After 10 s asleep it gets at most one slice of credit.
  - The order survives a wrap of the time counter.
- [ ] AC14 — `test_dsched_place`:
  - A ready "any" task starts on an idle core at once when its home is busy.
  - Any task of that core's own preempts it.
  - A task is never seen outside its allowed set.
  - Moving between cores gives at most one slice of advantage.
- [ ] AC15 — After every simulator test, the consumed time of all tasks plus the idle time of all cores equals cores × elapsed time, exactly.
- [ ] AC16 — On one core, both roles, the "any" mark and a core number that does not exist all resolve to core 0 and return 0.

**S4**
- [ ] AC17 — The explorer runs the real core over 15 scenarios:
  1. give against block
  2. give against timeout
  3. interrupt give against block
  4. two givers and two takers
  5. suspend, wake and resume
  6. delete of a running, blocked or timing-out task
  7. self-delete and storage reuse
  8. contended mutex with a waiter timing out
  9. two-mutex chain across cores
  10. steal against home choice
  11. idle entry against directed interrupt
  12. timer stop, expiry and restart
  13. budget end against block and unlock
  14. queue with deletes
  15. event group waking several while one times out

  It branches at every interrupt-off, interrupt-on, lock, unlock, switch, directed interrupt and timer.
  - `make test`: 2 cores, at most 2 forced preemptions, all scenarios in 60 s or less.
  - `make -C tests/host sched-explore`: scenarios 1-6 and 10-12 on 2 cores run every schedule with at most 2 forced preemptions, without sleep sets, and the line says `complete at bound 2`; the run fails if one of them does not finish; the same scenarios then run with at most 3 preemptions in 30 minutes each at most. Every scenario on 3 cores runs with at most 2 preemptions, plus 100,000 random schedules each. The unbounded search stays available (`EX_UNBOUNDED=1`) with its own time budget and is never reported as finished when it is not.
  - Each line prints the number of schedules and `complete at bound N`, `exhaustive` (only for an unbounded search that ended) or `cut`, and a failure prints its replay string.
- [ ] AC18 — After every step the explorer checks:
  - a task is in exactly one place;
  - the lists are ordered;
  - inherited levels are right;
  - the armed timer is not later than the next event;
  - a core never sleeps while it could run a ready task and no interrupt is on its way;
  - some core can always advance.
- [ ] AC19 — An instrumented build reports any access to shared scheduler state made without the lock, except through a port call or an atomic listed in `dsched_internal.h` with its reason. The run reports none; mutation 14 proves the detector works.
- [ ] AC20 — `make -C tests/host sched-mutants` builds one copy of the core per mutation and fails if any survives:
  1. block without re-checking the condition
  2. directed interrupt not sent
  3. directed interrupt sent before the task is queued
  4. a current task put in a ready queue
  5. timeout and give both wake the waiter
  6. delete returns before the other core has left the task
  7. a give wakes a suspended task
  8. inherited level kept after a waiter leaves
  9. inherited task not re-sorted on its home core
  10. all inheritance dropped at the first unlock
  11. steal ignores the allowed set
  12. steal without removing from the home queue
  13. stopped timer still fires
  14. a field written outside the lock
  15. timer not re-armed for an earlier deadline
  16. interrupts enabled before the unlock
  17. idle sleeps without re-checking
  18. budget not charged across a move
  19. waking task keeps its old consumed time
  20. a multi-wake holds a stale waiter after releasing the lock

  Mutations are recorded edits applied to a copy; an edit that does not match exactly once fails the run. `lib/sched` contains no mutation code.
- [ ] AC21 — `project/sched-figures.md`, produced by `make -C tests/host sched-figures`, compares measured sizes with the design:

  | Figure | Design |
  |---|---|
  | Task block | 112 B (96 + 16) |
  | Semaphore / mutex / queue / timer | 16 / 20 / 28 / 32 B |
  | Event group | no estimate |
  | Record of one core plus its idle task block, without its stack | about 300 B (study) |
  | Code at `-Os`, 1 and 2 cores, on ESP32-S3, RV32IMAC and Cortex-M33 | 7-10 KB |

  Delivered sizes are pinned by `_Static_assert` on 32-bit builds. A row more than 25 % over its estimate is explained. The table names the compilers (`clang` for Cortex-M33). A missing compiler is an error that names it, never an empty cell.
- [ ] AC22 — With 32 ready tasks, 32 timers and 32 waiters, the instrumented build gives, per call, the longest locked section in list nodes visited and in loads and stores.
  - No call visits more than 96 nodes (one pass over each of three lists), mutex chains apart.
  - Chains are reported by depth, 1 to 4.
  - Amendment, 2026-12-25 (third review). The limit of 96 node visits is replaced by a limit in time: no single locked hold of any call is over 2,400 estimated Xtensa cycles (10 us at 240 MHz) with 32 tasks, and `figures.py` fails above it. Reason: the 96 figure counted distinct nodes, so a wake that walks the 32-entry ready queue twice (sorted insertion, then the offer's walk to the idle task) looked cheap, and `evgrp_set` woke all 32 waiters in one hold (about 56,000 cycles) while passing. Visits are now counted per touch (a node walked twice counts twice) and are reported, not gated: `sem_give` shows 154 and `evgrp_set` 179, both far over 96, with 1,177 and 1,445 cycles in one hold.
  - Amendment, 2026-12-26 (fourth review). The profile covers every function of `dsched.h` and every interrupt entry (`on_timer`, `on_ipi`, `switch`): `tests/host/sched/figures/calls.txt` names the label that measures each one, `figures.py` fails when a label is not run or has the wrong kind, and `tools/dbt/tests/test_sched_figures_cover_the_header.py` fails when a declared function is not in the list. It added `evgrp_deinit` with 32 waiters, a tick with 32 demoted tasks and a queue item of the largest size, and the fixes that brought each under the limit (waiters woken in batches, a tick that walks at most `DSCHED_TICK_VISITS` nodes, `DSCHED_QUEUE_ITEM_MAX`). `evgrp_set` and `evgrp_deinit` keep their own core's interrupts off for the whole call; the page gives it for 32 waiters.
  - The file converts the worst case to Xtensa cycles from the disassembly, marked as an estimate, next to the design's 620.
- [ ] AC23 — With `DSCHED_NUM_CORES=1`, for all three instruction sets, the objects contain no reference to `dsched_port_lock`, `_unlock`, `_ipi` or `_core_id`, no atomic instruction and no steal function. Code and per-core record are smaller than with 2 cores.
- [ ] AC24 — No image changes and the gates pass:
  - under `kernel/`, `arch/`, `platform/`, `boards/` and `sdkconfig*`, the diff against the base adds only `osal_dsched.c`;
  - `dbt.py flash kernel --build-only` passes for `m5stack-cardputer` with no new warning;
  - `dbt.py test` passes;
  - CI runs `sched-explore-fast` (every schedule up to 2 forced preemptions on 2 cores, bounded on 3; about 12 minutes on a PC with a load of 5) in one job and `sched-fuzz` (100 seeds) with `sched-guard` (about 5 minutes) in another, each inside its timeout; `sched-explore` and `sched-mutants` run on demand and before any change of `lib/sched` merges;
  - ADR 050 lists where this backend deviates, and ROADMAP has the row.

## Out of scope

| Left out | Goes to |
|---|---|
| Any chip port, real switch cost, real latency, missing memory barriers | Stage 3 (QEMU), stage 4 (RP2350) |
| FPU context saved only for its users | Stage 4 |
| The suite on real two-core chips | OSAL-05 target run; stage 4 |
| Formal model of stop, wake with timeout and inheritance | Before stage 6 |
| FreeRTOS-compatible layer, Xtensa vectors, blob tasks on radio levels | Stage 6 |
| Tasks kept running during a flash write, parking a core, `mlockall` | Stages 6 and 7 |
| `SIGXCPU`, log line, stop after repeated overruns, 70 % admission, `rt` permission | Stage 7: the core offers only the counter and the hook |
| `chrt`, `nice`, `/proc`, POSIX policies, priority ceiling, own pthreads | Stage 7, OSAL-05E |
| App tasks moved to the ordinary class | Stage 7 |
| Cores of different speed, second-image endpoint | When such a chip is ported |
| Earliest deadline first, cooperative threads, task notifications | Not planned; the OSAL needs none of them |

Builders do not touch `duneos/osal.h`, the suite, the other OSAL backends, `abi.h` or bspgen-generated files.

## Risks

- **S2 is the largest step.** If it runs over, AC6 to AC9 can merge alone and AC10 follows.
- **Preemption by signal on the PC.** A task stopped inside `malloc` or `printf` can deadlock the next one; `tests/host/freertos_posix/malloc_guard.c` shows the guard. A task that changes host thread must not reuse a cached thread-local address.
- **Slow CI machine.** Four virtual cores on two processors run slowly. The suite's bounds are wide, but 20 runs in a row also belong on CI once, before merge.
- **Too many orders to explore.** Two tasks with 12 choice points each give about 2.7 million orders [computed]. Remembering visited states cuts that. A search is claimed complete only up to its preemption bound (`complete at bound N`); the unbounded search is reported `exhaustive` only when it ended, `cut` otherwise. The fast pass fails on a `cut` on 2 cores.
- **The explorer assumes writes are seen in order.** It cannot find a missing barrier. Only the lock and the listed atomics carry that duty until stage 4.
- **64-bit divisions** pull in libgcc on 32-bit chips and count in the code size.
- **Reused code.** Anything copied from LK (MIT) or Zephyr (Apache-2.0) needs its notice in `NOTICE` and `LICENSES/`.
- **LEG-37** does not apply: no board links this code.

## Open questions

- Q1 — How does a switch hand over the outgoing task? (a) save first, then choose, off the outgoing stack; (b) hold the lock across the switch, as LK does; (c) a "context saved" flag, as Zephyr does.
  Default: (a). It keeps the register save out of the locked section, fits PendSV and the kept Xtensa vectors, and removes one class of race. Cost: a voluntary switch goes through a software interrupt or a per-core stack.
- Q2 — How is a budget refilled? (a) whole budget at the end of a window that opens when the task wakes; (b) POSIX's list of partial refills.
  Default: (a). A loop that waits several times per period, as bala's does on I2C, would exhaust a short list and be demoted for no reason. Cost: a lower task must count each higher budget twice, not once, in its worst case.
- Q3 — What does an OSAL priority mean? (a) a service level, RR, no budget; (b) low priorities go to the ordinary class.
  Default: (a). C5 promises that priority 3 always beats priority 1, which a fair class does not. App tasks move to the ordinary class at stage 7.
- Q4 — Where do timer callbacks run? (a) one service task for the system; (b) one per core.
  Default: (a), one stack instead of N. Expiry is still detected on the core that armed the timer.
- Q5 — A task out of budget holds a mutex a hard task wants. (a) inheritance wins until the unlock, and the excess is counted; (b) it stays demoted.
  Default: (a). Otherwise the hard task waits behind all ordinary work.
- Q6 — Home of a task created with `OSAL_CORE_ANY` on several cores? (a) the app core, marked "any"; (b) its creator's core, marked "any".
  Default: (a). It keeps the radio's core free, and the other core still takes the task when idle.
