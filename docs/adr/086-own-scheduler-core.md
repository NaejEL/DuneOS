# ADR 086 — DuneOS's own scheduler core, behind the OSAL

**Status:** Proposed · 2026-12-25. The owner approved the design on 2026-12-24; accepted when SPEC-SCHED-01 is merged. Builds on [ADR 050](050-osal-boundary.md).

## Context

DuneOS targets several chip families, and each brings its own FreeRTOS: ESP-IDF's fork, upstream SMP, one port per vendor. None offers what DuneOS wants everywhere: a CPU budget on real-time tasks, a fair class for apps, timers without a periodic tick, and a task that keeps running while another core writes flash. The OSAL contract and its conformance suite make a second backend possible.

## Decision

1. **We write our own core**: pure C17 in `lib/sched`, prefix `dsched_`, no SDK header, no allocation. The kernel reaches it only through the OSAL (`osal_dsched.c`).
2. **Two classes, one 8-bit level.** Hard: fixed priority, FIFO or round robin; app tasks always have a budget and are demoted when it is spent. Ordinary: fair by consumed time, with `nice`. Kernel services and the radio are trusted fixed levels without a budget.
3. **One sorted ready queue per core, one short scheduler lock.** A task has a home core and a set of allowed cores. An idle core may take a task marked "any" and runs it below its own work. With one core, the lock and the loops over cores compile away.
4. **No tick.** Each core programs its next event, in microseconds.
5. **Priority inheritance** works across cores and several mutexes, with a chain limit of 4.
6. **A small port**: interrupt mask, one lock, a directed interrupt, a common clock, a one-shot timer per core, a context switch, an idle wait. The port saves the outgoing context before the core chooses the next task.
7. **Proof before hardware.** The same sources run under a deterministic simulator, an explorer of interleavings with seeded mutations, and the full OSAL suite on 1, 2 and 4 cores.
8. **FreeRTOS stays on the Espressif boards** until the core has passed on a real two-core chip. The RP2350 comes first, as a bare image. The kernel is then chosen board by board at build time.

## Consequences

- One scheduler to understand on every chip, and one more piece of concurrent code that is ours to keep correct. The explorer and the mutations are part of its price and run in CI.
- No image changes with this stage, and the ABI is untouched.
- An OSAL priority keeps its meaning (a fixed level). Moving apps to the ordinary class, the `rt` permission and the POSIX face come later and will amend [ADR 004](004-task-priorities.md).
- "Any" tasks give up strict priority order across cores, but not progress: equals take turns within one slice.
- The PC cannot show missing memory barriers, real latency or switch cost. No latency figure is promised until it is measured on a chip.
- A hard task delays the timer service, and with it the supervisor's timers, for up to its budget.

## Alternatives

- **FreeRTOS everywhere.** Works today, but as several versions, with no budgets, no fair class and a whole-scheduler stop during a flash write.
- **LK** (MIT). The best model for size and for stopping a task. It lacks inheritance, budgets, fairness and Xtensa; adding them rewrites most of its thread code.
- **Zephyr's kernel alone** (Apache-2.0). Its rules are the reference for inheritance, but it does not separate from its build system and generated headers.
- **NuttX.** A complete OS that would replace DuneOS.
- **ThreadX** (MIT). Its multi-core ports cover none of our chips.
- **One shared ready queue.** Simpler to balance, but every switch checks affinity and tasks migrate silently.
- **Earliest deadline first, cooperative threads.** Not needed for two or three hard tasks; cooperative threads give unbounded latency.

## Guarantees

- A stopped or deleted task takes nothing more, and what it was handed goes to the next waiter.
- `dsched_task_delete` and `dsched_task_suspend` return once the task runs on no core.
- A call made in a critical section never waits: if its task has just been stopped, it answers "nothing available".
- No single hold of the lock passes 2,400 estimated cycles (10 us at 240 MHz) with 32 tasks, 32 timers and 32 waiters; `figures.py` fails above it. Hence the limit of 160 bytes per queue item.
- `dsched_evgrp_set` and `_deinit` keep their own core's interrupts off for the whole call.
- The port's lock must be fair.
- Which of several equal waiters runs first on different cores is not promised.

## Proof

In `tests/host/sched`: unit suites, random runs, an explorer of interleavings, a build that traps an access without the lock, and 122 deliberate faults the tests must catch. The OSAL conformance suite runs on 1, 2 and 4 cores. See [testing](../testing.md).
