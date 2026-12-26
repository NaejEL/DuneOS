# ADR 088 — The scheduler port for the cores of the RP2350

**Status:** Accepted · 2026-12-26. Builds on [ADR 086](086-own-scheduler-core.md) and [ADR 050](050-osal-boundary.md).

## Decision

1. **Three layers.** `arch/arm_cortex_m/sched` holds the instruction set (interrupt mask, context switch, stack limit), `arch/rp2350/sched` the chip in plain C (clock, timer, directed interrupt, lock, start of core 1), and `tests/board/rp2350` the images. The chip's RISC-V cores have the first layer of their own, `arch/riscv_hazard3/sched`.
2. **The switch happens in PendSV**, which saves the whole context, FPU registers included, before the core chooses. No lazy FPU state.
3. **One lowest priority** for PendSV, the timer and the directed interrupt. Nothing above it calls the scheduler, except `dsched_stack_fault()`, which only sets a flag.
4. **The stack limit is the hardware's** (PSPLIM), 112 bytes above the guard words, the room the software save still needs. The guard words stay as the fallback for chips without a limit.
5. **The lock is a ticket lock** on C11 atomics, alone in its 16-byte reservation granule. No SIO spinlock: erratum RP2350-E2 releases some of them when the doorbell or MTIME registers are written.
6. **The console's USB is polled**, so that its interrupt cannot break rule 3.
7. **The silicon is used where it exists**, with a software fallback. The place for memory-protection regions per task is the end of the port's switch.

### On the RISC-V cores (Hazard3)

- **The switch is the last thing a trap does.** It is asked for by forcing spare interrupt line 46, the equivalent of PendSV. Handlers run with interrupts off, so there is one level by construction.
- **The stack limit is a 64-byte zone the PMP makes read-only for machine mode** (`PMPCFGM0`, no lock), because the chip has no stack-limit register and its PMP only knows aligned powers of two. A frame that steps over the zone is found at the next trap, which checks the stack pointer before it saves anything; the guard words remain the last net.
- **The interrupt stack has the same zone**: its overflow gives a fault report, not a bare reset.
- **Atomics** reach main SRAM only, between both cores and the DMA. An `amo` elsewhere faults; `lr`/`sc` elsewhere never succeeds.
- **The boot ROM picks the cores** from the UF2 family id, then checks the image definition. The choice lives in a register, so a power cycle is back on Arm and nothing is written to flash or OTP.
- **`bootsel` writes the watchdog's scratch registers**: the ROM refuses its reboot call to RISC-V code it entered after a watchdog reset.

## Proof

The contract suite and the OSAL conformance suite run on the PC, on QEMU's Cortex-M33 and RISC-V machines and on the chip. First run on an RP2350-LCD-1.47-A, two cores at 150 MHz, 2026-12-26: bring-up, contract (1,230,758 checks) and conformance (61 of 61, twice) passed, and a stack overflow on each core stopped only its task. The same day the RISC-V cores passed the same images: contract (1,555,102 checks), conformance (61 of 61, twice), and the overflows.

An overflow of the interrupt stack itself ends in a reset with a fault report.
