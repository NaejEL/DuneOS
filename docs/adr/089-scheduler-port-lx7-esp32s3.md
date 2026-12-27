# ADR 089 — The scheduler port for the Xtensa LX7 cores of the ESP32-S3

**Status:** Accepted · 2026-12-26. Builds on [ADR 086](086-own-scheduler-core.md) and [ADR 088](088-scheduler-port-armv8m-rp2350.md), whose three layers it keeps.

## Decision

1. **One interrupt level for the scheduler: 1**, shared by the switch (a software interrupt), the timer and the directed interrupt. A critical section masks levels 1 to 3, the ones C code may serve. Levels 4 and up stay on for a watchdog and never call the scheduler.
2. **An interrupt spills no register window; a switch spills them all.** The handler takes the window after the interrupted one, and the switch is the last thing it does.
3. **The FPU and the vector unit are off until a task's first use**, then saved at each of its switches, in its own stack (288 bytes). No state stays in a core, so a task may move.
4. **One clock: SYSTIMER**, common to both cores and independent of the CPU frequency, unlike CCOUNT. Core n owns alarm n. Each new target is loaded with the comparator switched off: one that has fired ignores a target already past (measured, 20000 times of 20000, and never with the switch-off), and a deadline a microsecond ahead is past when it arrives. The core would then sleep for good. The enable bits share a register, so a lock common to both cores guards it.
5. **The stack limit is a write watchpoint** on 64 bytes above the guard words. A frame that leaps over it is found at the next interrupt. The second watchpoint guards the interrupt stack.
6. **The lock is the RP2350's ticket lock**, on S32C1I in internal SRAM.
7. **The test images live in SRAM only**, loaded by the boot ROM, so a reset of the whole chip brings DuneOS back. Their console is the USB serial/JTAG block, through which the PC can reset the chip even when both cores hang.

## Consequences

- An interrupt needs 160 bytes free on the task's stack; the watched zone costs up to 143 more.
- MISC0 to MISC3 and both watchpoints belong to the port.
- Before a kernel uses it, the core and the lock must be placed in internal RAM, as the port is, to run while a flash write has the caches off.

## Proof

The three images pass on QEMU's two ESP32-S3 cores, where 34 seeded faults in the port are caught. First run on the chip (CardPuter, two cores at 80 MHz), 2026-12-26: bring-up, contract and conformance (61 of 61) passed, a stack overflow on each core stopped only its task, and two switches with every register file in use took 1,065 cycles. Every fault ordered from the console (bad address, illegal instruction, hang, interrupt stack) ended in a report, then in DuneOS with no hand on the board.
