# ADR 089 — The scheduler port for the Xtensa LX7 cores of the ESP32-S3

**Status:** Accepted · 2026-12-26. Builds on [ADR 086](086-own-scheduler-core.md) and [ADR 088](088-scheduler-port-armv8m-rp2350.md).

## Decision

1. **The same layers.** `arch/xtensa_lx7/sched` holds the instruction set, `arch/xtensa_esp32s3/sched` the chip, `tests/board/esp32s3` the images.
2. **One interrupt level for the scheduler: 1.** The switch (software interrupt 7), the timer and the directed interrupt share it, and a handler runs with levels 1 to 3 masked. A critical section masks 1 to 3, the levels C code may serve. Levels 4 and up stay on for a watchdog and never call the scheduler.
3. **An interrupt spills no register window; a switch spills them all.** The interrupted window stays in place and the handler takes the next one. The switch is the last thing the interrupt does.
4. **The FPU and the vector unit are off until a task's first use**, then saved at each switch of that task, in its own stack (288 bytes). No state stays in a core, so a task may move between cores.
5. **One clock: SYSTIMER**, 16 MHz from the crystal and common to both cores. CCOUNT is per core and follows the CPU frequency. Core n owns alarm n; an unused alarm is set far ahead rather than turned off, because the enable bits of both cores share a register.
6. **The stack limit is a write watchpoint** on 64 bytes above the guard words, the most one register pair covers. A frame that leaps over it is found at the next interrupt. A second watchpoint guards the interrupt stack.
7. **The lock is the RP2350's ticket lock.** Its atomics are S32C1I in internal SRAM, and need ATOMCTL set on each core.
8. **The images live in SRAM only**, loaded by the boot ROM. Nothing is written to flash, so DuneOS is what any reset of the whole chip brings back. The console is the USB serial/JTAG block, polled, which also resets the chip into download mode from the PC when the cores hang.

## Consequences

- An interrupt needs 160 bytes free on the task's stack; the watched zone and its alignment cost up to 143 more.
- The port's code and data are in internal RAM, so it keeps running while a flash write has the caches off.
- MISC0 to MISC3 and both watchpoints belong to the port.
- Code that spills the windows through SYSCALL is not served yet: newlib's `setjmp` does, picolibc's does not.

## Proof

The bring-up, contract and conformance images run on QEMU's two ESP32-S3 cores, where 35 seeded faults in the port are caught, and on the chip. QEMU cannot show real timing, the vector unit's first-use trap, the RTC watchdog or the USB console.

First run on an ESP32-S3 (CardPuter), two cores at 80 MHz, 2026-12-26: bring-up, contract and conformance (61 of 61) passed, a stack overflow on each core stopped only its task, and a hang ended in a report and in DuneOS. Two switches with every register file in use take 1,065 cycles.
