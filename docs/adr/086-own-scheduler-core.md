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
- **Event groups.** `dsched_evgrp_set` reads the group once, in its first hold: the waiters its bits satisfy get their result and move to a list on the caller's stack; nothing of the group is read afterwards (a woken waiter may destroy it). The lock is then released and the waiters are woken `DSCHED_EVGRP_WAKES` (1) per hold, this core's interrupts off throughout, so the call's interrupts-off time is linear in the satisfied waiters but no other core waits for more than the scan or one wake. With 32 waiters the worst hold is about 1,445 estimated cycles (before: 55,941 for the one hold).
- **The limit on a hold changed.** AC22 said at most 96 node visits per call; it is now at most 2,400 estimated cycles (10 us at 240 MHz) in any single hold, measured with 32 ready tasks, 32 timers and 32 waiters, and `tests/host/sched/figures/figures.py` fails above it. Visits are counted per touch, not per distinct node, and reported. A wake costs 154 visits because it walks the 32-entry ready queue twice (sorted insertion, then the offer's walk to the idle task) and each node touch counts. The old limit passed while `evgrp_set` held the lock for about 56,000 cycles, which is why it was replaced by one in time.
- **The next timer event of a core is kept, not searched for.** A core keeps a lower bound of the next window end of its demoted tasks; a tick walks the queue once, refills at most four ended windows, and makes the bound exact. A wake no longer walks the demoted tasks.
- **A hardware stack stop.** `dsched_stack_fault()`, called by a port from its fault handler when the hardware stopped a push at the stack limit, marks the core. The next switch of that core does not save the stack pointer it is given, calls the stack-overflow hook once with the task, and ends the task as if it had called `task_exit` (its mutexes and results go back, the service task reaps it). The idle task and the service task cannot end: the hook names them, then the core stops. The guard is `DSCHED_STACK_GUARD_WORDS` words (16 bytes) at the bottom of each stack; a port programs its limit register at `stack_base + DSCHED_STACK_GUARD_BYTES` or above.
- A token handed to a waiter that is stopped before it ran goes back to the semaphore even if a second give filled the count meanwhile: the count may pass `max` until it is taken, and a give that said 0 is never lost.
- Weighted time is rounded up, so that a run shorter than one unit of a heavy task's weight still counts.

## Addendum, 2026-12-26 (fourth review): masked callers, idle cores, holds, the lock

- **A caller that is already masked is not parked by the gate.** A non-blocking take, receive or trylock inside a critical section, made by a task that another core has just stopped, waited for a switch that the mask forbids while the stopper waited masked for the same switch: both cores dead (24 to 26 of 60 runs). The gate now sees that its core's epoch did not change across the relock and returns false: the call takes nothing and answers as if the object had nothing for it (`-ETIMEDOUT`, `-EBUSY` for a trylock; a delete or suspend answers `-EBUSY`), and the stop is taken when the section ends. `dsched_internal.h` lists every masked wait of the core against every call allowed in a critical section or an interrupt.
- **A task still on its core that becomes READY asks again whether an idle core should take a task of its queue** (`make_ready_locked` notifies its core): an "any" task kept from an idle core because its home core was about to switch was never offered again when that switch stopped being needed.
- **A core that looks for a task to steal starts after the core it took from last** (`steal_next`), so equal "any" tasks of several busy cores take turns on an idle one; the walk used to start at core 0, always.
- **Holds.** `dsched_evgrp_deinit` moves the waiters to a list on its stack and wakes them one hold each, as `evgrp_set` does. A tick walks at most `DSCHED_TICK_VISITS` nodes of the queue for demoted tasks and goes on at the next timer interrupt (`dem_cur`), and only when the bound says a window may have ended. A queue item has a largest size, `DSCHED_QUEUE_ITEM_MAX` (160 bytes): the copy is made with the lock held at about seven estimated cycles a byte; a copy outside the lock would have to reserve a slot for a copier that another core may stop half way. The kernel's largest item is 132 bytes. `tests/host/sched/figures/calls.txt` names where each function of `dsched.h` is measured, `figures.py` fails when a name is not run and `tools/dbt/tests/test_sched_figures_cover_the_header.py` fails when the header and the list differ.
- **The reaper keeps a slot while its hook runs**, so `dsched_task_wait_dead` returns after the hook, not just after FREE (the block is the caller's again then). The OSAL backend reads `tcb->owned` before it deletes, and its `task_dead` hook releases the task's semaphore, which a stack fault never did.
- **The port's lock is fair** (`dsched_port.h`): delete, suspend and the batched wakes release and take the lock in a loop with this core masked, which an unfair lock lets starve. The PC port is a ticket lock, and `test_dsched_posix` fails a lock that serves a later asker first.
- `evgrp_set` and `evgrp_deinit` keep their own core's interrupts off for the whole call; the page of figures gives the time for 32 waiters.

## Addendum, 2026-12-25: how the core is proven

The core ships with its proof, in `tests/host/sched/`: an explorer that re-runs 18 scenarios along every order of the simulator's choice points (sleep sets, an optional preemption bound, state-fingerprint pruning), with invariant checks after every step; a build that makes the scheduler's shared state unreachable without the lock, so that an unlocked access faults and is reported (the unlocked reads that `dsched_internal.h` lists are counted, not reported); 20 recorded mutations of the core, each of which a suite must catch; and the measured figures in `project/sched-figures.md`. The explorer's reductions are sound only for the independence relation it uses (actions on different cores are independent when both are core-local, or one is core-local and the other takes the lock; everything else is dependent), and a search under a preemption bound is printed `complete at bound N` (every schedule with at most that many forced preemptions ran), never `exhaustive`; the unbounded search of the small scenarios did not end within 25 minutes once the core grew, so the long pass enumerates up to 2 preemptions (3 when it ends in 30 minutes). CI runs the bounded explorer and the page guard; the long pass and the mutations run on demand and before a change of `lib/sched` merges. The proof covers the simulator's model of a core: it does not model cache effects, interrupt nesting beyond the port's rules, or a real Xtensa or RISC-V memory order. Those stay open until a port runs the core on a board.
