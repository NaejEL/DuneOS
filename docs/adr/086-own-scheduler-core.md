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
- "Any" tasks give up strict priority order across cores, but not progress: a core that runs a task taken from another core's queue shares with what that queue holds. At the end of its slice it puts the task back at the tail of its home queue and takes the first "any" task it may run (an equal gets its turn within one slice, `DSCHED_SLICE_US`), and a higher "any" task that waits in that queue takes the core from it as soon as the core takes its interrupt, which the offer sends when the task is queued or becomes the first one. The price is one walk of the other cores' queues up to their first "any" task each time the core's current task is stolen, and when a queue changes while another core runs a stolen task.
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

## Addendum, 2026-12-25 (third review): what a stop, a delete and an event group guarantee

- **A stopped or claimed task takes nothing.** Between the stop and the moment its core takes the interrupt a task still runs. Every call that takes something (a token, a mutex, an item, event bits) and every delete and suspend starts with `dsched_gate_locked()` and repeats it after each wait: a task that is not READY asks for its switch there. A task deleted on another core could otherwise take, as a zombie, the result that the delete had just given back.
- **A delete or a suspend waits with this core's interrupts off** and the lock open to the others, until the victim's core has switched or the victim was resumed. A task deleted while it deletes another can therefore not be switched away in the middle; the one that claimed first finishes and the other is claimed, so no victim stays claimed by nobody. The wait is as long as the victim's core takes to answer an interrupt.
- **Event groups.** `dsched_evgrp_set` reads the group once, in its first hold: the waiters its bits satisfy get their result and move to a list on the caller's stack; nothing of the group is read afterwards (a woken waiter may destroy it). They are woken `DSCHED_EVGRP_WAKES` (8) at a time, the lock released between two batches, this core's interrupts off throughout. A hold is therefore at most eight wakes plus the walk of the waiters, and the call's interrupts-off time is linear in the satisfied waiters. A wake costs one pass over the woken task's ready queue (sorted insertion, the offer): the 96-node figure of the spec holds per section only for a queue of that length, and the figures (`project/sched-figures.md`) now count node visits, not distinct nodes.
- **The next timer event of a core is kept, not searched for.** A core keeps a lower bound of the next window end of its demoted tasks; a tick walks the queue once, refills at most four ended windows, and makes the bound exact. A wake no longer walks the demoted tasks.
- **A hardware stack stop.** `dsched_stack_fault()`, called by a port from its fault handler when the hardware stopped a push at the stack limit, marks the core. The next switch of that core does not save the stack pointer it is given, calls the stack-overflow hook once with the task, and ends the task as if it had called `task_exit` (its mutexes and results go back, the service task reaps it). The idle task and the service task cannot end: the hook names them, then the core stops. The guard is `DSCHED_STACK_GUARD_WORDS` words (16 bytes) at the bottom of each stack; a port programs its limit register at `stack_base + DSCHED_STACK_GUARD_BYTES` or above.
- A token handed to a waiter that is stopped before it ran goes back to the semaphore even if a second give filled the count meanwhile: the count may pass `max` until it is taken, and a give that said 0 is never lost.
- Weighted time is rounded up, so that a run shorter than one unit of a heavy task's weight still counts.

## Addendum, 2026-12-25: how the core is proven

Which of several tasks of one level that wait for the same freed queue slot, token or lock takes it first is the order of their wake-ups in the wait list, not a promise: when they run on different cores, either may; the proof does not look at it. The core ships with its proof, in `tests/host/sched/`: an explorer that re-runs 91 scenarios (every stop, suspend and delete of a task that waits on a mutex, a semaphore or a queue, with the stopper on the victim's core or the other one, with and without kernel cost, among them) along every order of the simulator's choice points (sleep sets, an optional preemption bound, state-fingerprint pruning), with invariant checks after every step; a build that makes the scheduler's shared state unreachable without the lock, so that an unlocked access faults and is reported (the unlocked reads that `dsched_internal.h` lists are counted, not reported); 88 recorded mutations of the core, each of which a suite must catch; and the measured figures in `project/sched-figures.md`. The explorer's reductions are sound only for the independence relation it uses (actions on different cores are independent when both are core-local, or one is core-local and the other takes the lock; everything else is dependent), and a search under a preemption bound is printed `complete at bound N` (every schedule with at most that many forced preemptions ran), never `exhaustive`; the unbounded search of the small scenarios did not end within 25 minutes once the core grew, so the long pass enumerates up to 2 preemptions (3 when it ends in 30 minutes). "Complete at bound 2" covers every schedule with at most two forced preemptions of the choice points the simulator offers and nothing else: no schedule that needs three or more, no more than the two or four cores built, no time scale (a window, slice or timeout shifted by the host), no memory order. A scenario that bound 2 finishes in under 3 CPU seconds is searched at bound 3 for 10 seconds in the bounded pass, and a cut there is only printed. The random schedules (`test_dsched_random`, seven tasks, queues and semaphores with accounting, interrupts on every core, two controllers that stop, resume and delete) reach deeper and are run for hundreds of seeds in CI and thousands on demand. CI runs the bounded explorer, the random schedules and the page guard; the long pass and the mutations run on demand and before a change of `lib/sched` merges. The proof covers the simulator's model of a core: it does not model cache effects, interrupt nesting beyond the port's rules, or a real Xtensa or RISC-V memory order. Those stay open until a port runs the core on a board.
