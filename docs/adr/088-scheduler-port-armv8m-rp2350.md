# ADR 088 — The scheduler port for the Armv8-M cores of the RP2350

**Status:** Accepted · 2026-12-26. Builds on [ADR 086](086-own-scheduler-core.md) and [ADR 050](050-osal-boundary.md).

## Decision

1. **Three layers.** `arch/arm_cortex_m/sched` holds the instruction set (interrupt mask, context switch, stack limit), `arch/rp2350/sched` the chip in plain C (clock, timer, directed interrupt, lock, start of core 1), and `tests/board/rp2350` the images. The chip's RISC-V cores will need the first layer only.
2. **The switch happens in PendSV**, which saves the whole context, FPU registers included, before the core chooses. No lazy FPU state.
3. **One lowest priority** for PendSV, the timer and the directed interrupt. Nothing above it calls the scheduler, except `dsched_stack_fault()`, which only sets a flag.
4. **The stack limit is the hardware's** (PSPLIM), 112 bytes above the guard words, the room the software save still needs. The guard words stay as the fallback for chips without a limit.
5. **The lock is a ticket lock** on C11 atomics, alone in its 16-byte reservation granule. No SIO spinlock: erratum RP2350-E2 releases some of them when the doorbell or MTIME registers are written.
6. **The console's USB is polled**, so that its interrupt cannot break rule 3.
7. **The silicon is used where it exists**, with a software fallback. The place for memory-protection regions per task is the end of the port's switch.

## Proof

The contract suite and the OSAL conformance suite run on the PC, on QEMU's Cortex-M33 machines and on the chip. First run on an RP2350-LCD-1.47-A, two cores at 150 MHz, 2026-12-26: bring-up, contract (1,230,758 checks) and conformance (61 of 61, twice) passed, and a stack overflow on each core stopped only its task.

An overflow of the interrupt stack itself ends in a reset with a fault report.
