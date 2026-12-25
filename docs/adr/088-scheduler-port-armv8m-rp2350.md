# ADR 088 — The scheduler port for the Armv8-M cores of the RP2350

**Status:** Proposed · 2026-12-25. Builds on [ADR 086](086-own-scheduler-core.md) (the core and its port contract) and [ADR 050](050-osal-boundary.md) (the OSAL). Accepted when SPEC-SCHED-02 is merged and the board run has passed.

## Context

ADR 086 left the scheduler core with a port of seven small functions and a contract, `lib/sched/include/duneos/dsched_port.h`. The first real port is for the RP2350 (two Cortex-M33 cores, Armv8-M mainline, with a single-precision FPU, no MMU), as a bare image run from SRAM. The same chip has two Hazard3 RISC-V cores, and the next targets are other Arm cores (an STM32WB55 with a Cortex-M4, whose MPU is Armv7-M's) and, later, the ESP32-P4. The port has to be written so that nothing the next one needs is built twice.

## Decision

### 1. Three layers

| Layer | Directory | Content | Instruction set in it |
|---|---|---|---|
| Instruction set | `arch/arm_cortex_m/sched` | interrupt mask, PendSV context switch, first entry, idle wait, stack limit, fault | Arm only: the one assembler of the port |
| Chip | `arch/rp2350/sched` | clock, one-shot timer, directed interrupt, lock, start of core 1, register map | none: plain C over the SIO registers |
| Image | `tests/board/rp2350`, `tests/qemu/m33` | boot, libc shim, runner | per image |

The chip files include no Arm header and use no Arm instruction; two small hooks (`dsched_arch_irq_enable`, `dsched_arch_send_event`) are the only things they ask of the instruction set. `tests/host/sched/riscv_check.mk` compiles the five core files and the chip files with the pinned `riscv-none-elf-gcc` (`rv32imac_zicsr_zifencei`), links them into one relocatable object and fails when anything but the port's own functions is left unresolved: the Hazard3 port will add its half, not rewrite the chip half.

### 2. Rules of the port contract, and the proof of each

| Rule (`dsched_port.h`) | How the port keeps it | Caught by | What only the chip shows |
|---|---|---|---|
| Interrupt mask is a compiler barrier, nests | `mrs primask; cpsid i` returns the old PRIMASK; restore re-enables only when it was 0 | contract `switch_*`, `regs`; PC fault 12 | — |
| A switch asked while unmasked happens inside `irq_restore` | `cpsie i; isb` | contract `switch_unmasked`, `switch_masked`; the missing ISB is not caught on QEMU (it takes the exception at the end of the block that `cpsie` closes): the chip is the only proof | the window itself and its cycle count |
| First entry works with interrupts off or on, and does not return | `dsched_arm_enter` in thread mode: MSP reset from VTOR, load context, CONTROL=2, `bx` | every image starts this way (core 0 masked, core 1 unmasked) | — |
| Full context saved before `dsched_switch`, on the handler stack | PendSV saves r4–r11, EXC_RETURN, PSPLIM and, with an FPU, s16–s31 (lazy stacking off) | contract `regs` (100,000 voluntary and 20,000 timer-driven switches per core, FPU registers and PSPLIM compared); QEMU faults 1 to 3 and 14 | — |
| Lock: fair, acquire/release | ticket lock, C11 atomics, in its own 16-byte granule; the owner word in another | contract `lock` (exclusion, hand-off rounds); QEMU faults "does not exclude", "test-and-set" | memory order on the real bus; the exclusive monitor (below) |
| Directed interrupt merges but never loses; wakes a masked wait | doorbell, cleared before the handler calls the core; `wfi` returns with PRIMASK set | contract `ipi` (burst, idle wake); PC faults 3, 4, 10; QEMU faults on the interrupt | doorbell hardware; `wfi` with PRIMASK on silicon |
| One 64-bit clock for both cores, no tearing | MTIME read high-low-high | contract `clock` (crosses 2^32 µs); PC fault 8; QEMU fault "32 bits" | MTIME's tick source |
| Timer: one shot per core, past deadline fires at once, `UINT64_MAX` disarms, the handler disarms first | MTIMECMP written all-ones, high, low; the handler tolerates a latched interrupt that has nothing due | contract `timer`; PC faults 5 to 7; QEMU fault "does not disarm" | the comparator and its latching on silicon |
| PendSV, timer and directed interrupt share one lowest priority; nothing above the mask calls the core | all three at 0xFF; faults at 0; the only call a fault handler makes is `dsched_stack_fault()`, which sets a flag | the QEMU image reads the priorities back before it starts; QEMU fault "not one priority" | — |

What the PC and QEMU cannot show, listed so that nobody reads a green run as proof of it: memory order on a real bus (x86 and QEMU's TCG are stricter than the M33 with its write buffer), `ACTLR.EXTEXCLALL` and the global exclusive monitor, the 16-byte reservation granule, the doorbell and MTIME hardware, the erratum below, wake-up from `wfi` with PRIMASK set on silicon, a flash write with the scheduler running, and every figure of time. A QEMU run gives a count of operations and a pass or a fail: no duration it prints is a time.

### 3. The context

A task's saved context, from the lowest address: PSPLIM, r4–r11, EXC_RETURN (10 words), then s16–s31 when EXC_RETURN says the frame is an FPU frame, then the hardware frame (8 words, or 26 with the FPU). `DSCHED_PORT_CTX_BYTES` is 72, the first context of a new task. `DSCHED_STACK_ALIGN` is 8. Lazy FPU stacking is off (`FPCCR.ASPEN` set, `LSPEN` clear): there is never a lazy save pending when `dsched_switch` runs.

### 4. The stack limit, the first of the silicon capabilities

PSPLIM is programmed per task to `stack_base + guard + 112` bytes (the guard is the core's, 16 bytes; the 112 are the room the software save of a stopped task still needs). A push that crosses it stops the task before it touches the guard words: the core's own check (guard words read at a switch) stays, as the portable fallback, and the hardware limit adds what it cannot see: a deep frame that jumps the guard, and the idle and service tasks. MSPLIM does the same for the interrupt stack of each core.

The contract with the core, in the core's own words (`dsched_stack_fault()`, written by the core's builder for this port): the fault handler, above the mask, calls it once; it only sets a flag of the faulting core; the port pends PendSV; at that switch the core ignores the stack pointer the port hands over (no frame was saved), calls the stack-overflow hook once, and the victim becomes a zombie before another task is chosen: it is never queued, never resumed. An idle or service task overflowing is a panic, on both cores. A fault with PRIMASK set is the port's panic (the exception would be a HardFault), and the port does not call the core.

The core carries this contract; the port calls `dsched_stack_fault()` only when the core's header publishes `DSCHED_STACK_GUARD_BYTES`, and `tools/dbt/tests/test_dsched_arm_guard.py` checks the port's reserve against the core's guard size. `make -C tests/host sched-qemu-m33-stackfault` runs a task off the end of its stack on each core and asserts the hook runs once, the victim never runs again and its neighbour does.

An overflow of the interrupt stack itself (MSP) is not covered by the contract, and the port cannot report it. With MSPLIM set, an exception entry that cannot stack sets SP to the limit, pushes nothing and raises a STKOF UsageFault (B3.21). That UsageFault is a derived exception whose own entry stacks again, below the limit once more, so it escalates and the manual's pseudocode (`DerivedLateArrival`, E2.1.72) takes one of two paths that reading alone does not settle: a HardFault entered with SP at the limit, whose handler then runs because `CCR.STKOFHFNMIGN` lets code running at a negative priority go past the limit (the reporter speaks: FAULT REPORT), or a Lockup (B3.31, which Arm recommends treating as fatal: the watchdog resets the chip, and the next boot prints HANG REPORT naming the core that stopped beating). Both ends are acceptable and both leave a record; the chip decides which. QEMU cannot show it either way: it drops CCR bit 10 (reads back 0x201). The image therefore orders the overflow from the console (`fault irqstack`), after the totals of a run have been read and kept, and the first session records which of the two the chip does. All interrupts of the port being at one priority, they do not nest: the deepest stack the interrupt path used in the QEMU conformance run is 224 bytes on core 0 and 232 on core 1, of 4096 each. The core's own frames are at most 80 bytes each. The room left (about 3.8 KB) is for the faults above the mask (the reporter).

The USB controller of the bare image is served by polling only (`bare_console_poll` calls the TinyUSB handler from the task loop); the image's `irq_set_enabled` refuses to enable its interrupt, which TinyUSB asks for on every pass. The reason: an interrupt left at the reset priority 0 would break the rule that every interrupt shares the one lowest priority, would wake a masked WFI early, and could re-enter the handler the polled task is already running. Interrupt-driven USB would need priority 0xFF and a measured stack figure; it is not needed for a log console.

### 5. Lock, granule, erratum

The lock is a ticket lock written with C11 atomics (`ldrex`/`strex`, `stlr`/`lda` on the M33): fair between the two cores, no SIO spinlock. Exclusives reach SRAM only: `ACTLR.EXTEXCLALL` (set by the image's core set-up) makes the exclusives of a core visible to the other through the global monitor, whose reservation granule is 16 bytes (datasheet 2.1.6): the two counters sit alone in one granule, the owner word in another. No exclusive operand sits in the kept area or in the small stack banks; the link map shows the lock at an address of the main banks, 16-aligned.

RP2350-E2 (datasheet appendix D): a write at SIO offsets 0x180 to 0x1fc also releases the spinlock 128 bytes below. The port writes the doorbell (0x180, 0x188, 0x18c) and the MTIME registers (0x1b0 to 0x1bc), which release locks 0, 2, 3 and 12 to 15, and the write of MTIME_CTRL (0x1a4, once at start), which releases lock 9. It uses no SIO spinlock, and nothing else of the image may use those seven.

### 6. Compilers and the proof on the PC

The Arm half is compiled with clang and the pinned xPack `arm-none-eabi-gcc` (hard and soft float, `-Werror`) by `sched-arm-compile` and `sched-rp2350-compile`, and the whole contract suite is built for the Arm half in `tests/qemu/m33`. The suite itself runs on the PC port with 1 and 2 cores (`test_dsched_contract_{1,2}`), and on QEMU's `mps2-an505` (one core, FPU) and `mps2-an521` (two cores, no FPU) with the machine's own devices behind the same functions (`tests/qemu/m33/an5xx.c`: SysTick one shot, the FPGA counter as clock, MHU as directed interrupt, the SSE-200 CPUID block for the core number). Seeded faults of the PC port (`port_mutants.py`, 12) and of the Arm port (`arm_mutants.py`, 13; a missing ISB after `cpsie` is not one of them, QEMU cannot show it) show each rule is caught. The unchanged OSAL conformance suite runs on QEMU over the real core and the Arm port: 58 tests on one core, 61 on two, none skipped.

## [ARM] statements the code relies on

Checked against the Armv8-M Architecture Reference Manual, DDI0553A.m (2019-10-02, public PDF; the copy read is the one Arm published, fetched from a mirror, `pdftotext`'d). Section and rule identifiers are the manual's. "Chip" names the test whose first run on silicon answers what the text leaves open.

| # | Statement the port relies on | Manual | Verdict |
|---|---|---|---|
| 1 | `wfi` completes on an asynchronous exception that would preempt, ignoring PRIMASK | B2.1.3, RHRMJ | Confirmed. That it also returns at once when the exception is already pending at the `wfi` is not stated in prose; chip: contract `ipi` idle-wake and `idle_race` |
| 2 | After `cpsie i; isb` a pending exception is taken before the next instruction | B3.18 RXGKT (taken "within finite time" only); pseudocode `InstructionAdvance` (E2.1.169) takes it before the next instruction; ISB is a context synchronization event (B3.32, B5.13.1) | Model confirmed, prose guarantee is weaker. The port does not rely on it for correctness of a task switch, only for the ordering inside `irq_restore`; chip: contract `switch_unmasked` and `switch_masked` |
| 3 | EXC_RETURN bit 4 (FType) clear means the frame carries FPU context, and it is saved as the inverse of CONTROL.FPCA | B3.19 IRQVB; EXC_RETURN register layout (FType bit [4]) | Confirmed. The exact values 0xFFFFFFFD / 0xFFFFFFED used for first entry were not found as a table in the text read; chip: contract `regs` on the FPU-less an521 and FPU an505 does not show them: first board run |
| 4 | With `FPCCR.LSPEN` clear the hardware stacks the FPU context at entry; no lazy state is pending at PendSV | B3.19 RPWBW, RMMBJ | Confirmed |
| 5 | A stack-limit violation on exception entry sets SP to the limit, performs no push below it, and raises a synchronous STKOF UsageFault (HardFault without the Main Extension); whether pushes at or above the limit are performed is IMPLEMENTATION DEFINED | B3.21 RZLZG, RCMBW; pseudocode `_SP` (E2.1) | Confirmed, and it is why the core ignores the saved stack pointer of a faulted task and why PSPLIM sits 112 bytes above the guard (the software save of PendSV still writes below the SP the hardware left at the limit) |
| 6 | A fault raised with PRIMASK set (execution priority 0) escalates to HardFault | B3.29 RGNVS, B3.30 IBNJG | Confirmed for a synchronous exception whose priority is equal or lower than execution priority; a UsageFault configured at priority 0 is in that case, which is why the port programs faults at 0 and treats PRIMASK-set faults as a panic of its own |
| 7 | MSR to PSP/PSPLIM is not stack-limit checked; only MSR to SP_NS and the listed instructions are | B3.21 (list preceding IBJHX) | Confirmed: any order works; the port writes PSPLIM before PSP anyway |
| 8 | `CCR.STKOFHFNMIGN` ignores limit violations only while executing at a requested priority below 0 | B3.21 IRRDX; CCR bit [10]; pseudocode `LookUpSPLim` with `IsReqExcPriNeg` (E2.1.198, E2.1.185) | Confirmed: it lets a HardFault or NMI handler run past MSPLIM, it does not protect the entry of the HardFault itself, which is judged at the priority of the code that was running |
| 9 | A stack-limit violation inside the entry of the STKOF UsageFault of an overflowed interrupt stack leads to a HardFault entered with SP at the limit, or to Lockup | B3.31 RVGMR, RQMMB; pseudocode `DerivedLateArrival` (E2.1.72): a derived exception that cannot pre-empt escalates, a terminal one at the same priority is Lockup | Not settled by the text. Both outcomes leave a record (FAULT REPORT, or a watchdog reset and HANG REPORT); chip: `fault irqstack` after the totals, the first session records which |

The first board session therefore answers, with tests already in the suite: rows 1 and 2 (`ipi`, `idle_race`, `switch_unmasked`), 3 (first entry on core 0 and 1, and `regs` with FPU registers on the M33), and 9 (`fault irqstack`, ordered after the totals have been read).

### 7. The board session

Four images, one flag: `python3 tools/dbt.py flash kernel --ram --conformance=bringup`, then `=contract`, then `=clauses` (61 OSAL clauses; the bare flag means clauses), each in its own build directory. The flag is refused on this board without `--ram`: these images run from SRAM and write nothing to flash. The source lists are `platform/pico_sdk/images/<name>.txt`. Then the deliberate faults over the console of the clauses image: a task overflowing its stack on each core runs by itself after the totals, and `fault irqstack` (row 9) is ordered by hand.

Each image prints its name, build date, the lock's address and, per core, the registers the port's rules depend on (ACTLR, CPACR, FPCCR, CCR, VTOR, MSPLIM, MPU_CTRL, the PendSV and SysTick priorities). A reset at any point is explained by the next boot: the image keeps in RAM that survives the watchdog the test it was in and, when a run ends, its totals, so a PC that connects late reads them; a hang report is printed only from a heartbeat state the same image kept, never for the boot ROM's own watchdog reboot of a freshly loaded image. A port panic goes to the kept record, whose text the next boot prints. Estimate, not a measurement: the session takes one to two minutes on the chip (contract 5 to 15 s, clauses 30 to 60 s, the faults a few seconds each with their reset).

## The silicon capabilities principle

DuneOS should use as much of the silicon as there is, as optional capabilities of a chip with a software fallback, never as a requirement of the core.

1. The stack limit is the first: hardware where the chip has it (Armv8-M PSPLIM/MSPLIM), the guard words where it has not, one core contract for both.
2. **A protection context per task** (the M33's MPU regions here, the Cortex-M4's MPU on an STM32WB55, RISC-V PMP on the Hazard3 and the ESP32-P4, page tables one day). The port loads it at a switch: the one place it hooks in is the end of the port's switch, after `dsched_switch` has chosen the task and before its context is restored. The core carries at most one opaque pointer per task block, owned by the port (the pointer to its region table); a chip without protection carries nothing, and the cost when unused is zero: no field read, no register written. The core never learns what the pointer holds.
3. **Coprocessor state saved on demand.** The single-precision FPU is done (saved in the context when the frame says the task used it); the double-precision unit stays off for now, and an accelerator would follow the same rule: the frame says it was used, the port saves it, the core knows nothing.

## Addenda to earlier ADRs

- **ADR 050**, "Where each backend deviates": the dsched backend on a target uses `osal_critical_*` over one owner word per lock, nested on the same core, in its own 16-byte granule (`kernel/duneos_kernel/include/duneos/backend/dsched/duneos/osal_backend.h`); a section may call the scheduler because the owner word is not the scheduler's lock. `osal_mem_*` is the port's, and must be safe from both cores.
- **ADR 086**: a port is three layers (above); the core publishes its guard size and a stack-fault entry for ports with a hardware stack limit.

## Consequences

- The Hazard3 port needs the instruction-set half only. The M4 port of the STM32WB55 reuses the Arm half with the Armv7-M differences (no PSPLIM, MPU instead).
- The image of the conformance run is 57 KB of code in SRAM and 50 KB of data of the 252 KB of the data region, leaving about 200 KB of heap and 199 KB of unused image region (of 520 KB in all).
- The bare image has a hook (`dsched_arm_stack_fault`) the fault path of `arch/arm_cortex_m/arm_fault.c` must call first; it needs `.init_array` in `rp2350_sram.ld` for the suite's constructors.
- An interrupt stack overflow is a watchdog reset with a hint, never a report of the cause.
