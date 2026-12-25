# Scheduler core figures

Produced by `make -C tests/host sched-figures` (`tests/host/sched/figures/figures.py`); do not edit by hand. Compilers: xtensa-esp32s3-elf-gcc (ESP-IDF toolchain); riscv32-esp-elf-gcc (ESP-IDF toolchain); clang (Cortex-M33, thumbv8m.main). Flags `-Os -ffunction-sections`, nothing linked.

## Object sizes (32-bit targets, bytes)

| Figure | Design | Xtensa | RV32IMAC | Cortex-M33 | Note |
|---|---|---|---|---|---|
| Task block | 112 | 112 | 112 | 112 | pinned by `_Static_assert` (<= design) |
| Semaphore | 16 | 16 | 16 | 16 | pinned by `_Static_assert` (<= design) |
| Mutex | 20 | 20 | 20 | 20 | pinned by `_Static_assert` (<= design) |
| Queue | 28 | 28 | 28 | 28 | pinned by `_Static_assert` (<= design) |
| Timer | 32 | 32 | 32 | 32 | pinned by `_Static_assert` (<= design) |
| Event group | no estimate | 12 | 12 | 12 | measured |
| Record of one core with its idle task block, 1 core | about 300 (study) | 176 | 176 | 176 | the idle task block is the 112-byte task block, stack excluded |
| Record of one core with its idle task block, 2 cores | about 300 (study) | 176 | 176 | 176 | the idle task block is the 112-byte task block, stack excluded |

## Code at -Os (text + read-only data, the five files)

| Cores | Design | Xtensa | RV32IMAC | Cortex-M33 |
|---|---|---|---|---|
| 1 | 7000-10000 | 10885 | 12049 | 10631 |
| 2 | 7000-10000 | 12448 | 13735 | 12141 |

Per file, 2 cores:

| File | Xtensa | RV32IMAC | Cortex-M33 |
|---|---|---|---|
| dsched.c | 4461 | 4781 | 4007 |
| dsched_timer.c | 737 | 820 | 596 |
| dsched_class.c | 3089 | 3450 | 3064 |
| dsched_sync.c | 3157 | 3628 | 3544 |
| dsched_service.c | 1004 | 1056 | 930 |

Static data of the core (bss + data, 2 cores): ESP32-S3 (Xtensa LX7) 408 B, RV32IMAC 408 B, Cortex-M33 408 B.

## One core (AC23)

With `DSCHED_NUM_CORES=1` the objects of all three instruction sets contain no reference to `dsched_port_lock`, `dsched_port_unlock`, `dsched_port_ipi` or `dsched_port_core_id`, no atomic instruction (`ldrex`/`strex`, `amo*`/`lr.w`/`sc.w`, `s32c1i`/`l32ai`/`s32ri`) and define no steal function.

| Target | Code, 1 core | Code, 2 cores | Core record x cores, 1 | Core record x cores, 2 |
|---|---|---|---|---|
| ESP32-S3 (Xtensa LX7) | 10885 | 12448 | 176 | 352 |
| RV32IMAC | 12049 | 13735 | 176 | 352 |
| Cortex-M33 | 10631 | 12141 | 176 | 352 |

## Rows more than 25 % over their estimate

- RV32IMAC with 2 core(s): 13735 B, more than 25 % above the 10 KB upper estimate

## Longest locked section per call (AC22)

Measured by running the real core in the simulator (2 virtual cores) with 32 ready tasks, 32 timers and 32 waiters, single-stepping the host process while the running activity holds the scheduler lock (`tests/host/sched/figures/lock_profile.c`). A node is a task block or object the section touched (a page each in the profiler). Loads and stores are classified from the disassembly of the host build (x86-64, `-O1`, stack traffic excluded). The cycle column is an ESTIMATE, not a measurement: the instructions executed inside the core's own functions (the simulator's port functions are excluded), scaled by the static ratio of Xtensa -Os to host -O1 instructions over the five files (0.90), plus one extra cycle per load, at one cycle per instruction, with no cache or flash wait states; it is a guide to the order of magnitude and can be 50 % off in either direction. The design's figure is 620 cycles.

| Call | Instructions | Of them in the core itself | Nodes visited | Loads | Stores | Estimated Xtensa cycles (core only) | Sections seen |
|---|---|---|---|---|---|---|---|
| task_init (32 ready tasks) | 966 | 917 | 35 | 208 | 8 | 1003 | 2 |
| timer_start, earliest of 32 | 789 | 733 | 67 | 193 | 9 | 821 | 1 |
| sem_give, wakes 1 of 32 waiters | 1442 | 1387 | 38 | 334 | 15 | 1538 | 1 |
| sem_take, blocks (32 waiters, 32 timers | 193 | 138 | 2 | 10 | 3 | 130 | 1 |
| (interrupt handlers) | 1597 | 1546 | 66 | 379 | 23 | 1723 | 246 |
| evgrp_set, wakes 32 waiters | 49721 | 49356 | 68 | 13014 | 419 | 56114 | 2 |
| sleep, 32 timers expire meanwhile | 261 | 192 | 2 | 22 | 8 | 187 | 2 |
| mutex_lock, chain depth 1 | 597 | 499 | 5 | 74 | 35 | 504 | 3 |
| (interrupt handlers) | 594 | 530 | 5 | 79 | 37 | 540 | 5 |
| mutex_lock, chain depth 2 | 685 | 587 | 7 | 95 | 47 | 601 | 3 |
| (interrupt handlers) | 680 | 616 | 7 | 99 | 49 | 635 | 5 |
| mutex_lock, chain depth 4 | 838 | 740 | 11 | 131 | 68 | 770 | 3 |
| (interrupt handlers) | 826 | 762 | 11 | 133 | 69 | 796 | 5 |
| mutex_lock, chain depth 8 | 838 | 740 | 12 | 131 | 68 | 770 | 3 |
| (interrupt handlers) | 826 | 762 | 12 | 133 | 69 | 796 | 5 |
| mutex_lock, chain depth 16 | 838 | 740 | 12 | 131 | 68 | 770 | 3 |
| (interrupt handlers) | 826 | 762 | 12 | 133 | 69 | 796 | 5 |

The instruction column includes the simulator's port functions (lock, trace, interrupt mask); the core column leaves them out. The build has no DSCHED_CHECKS. The interrupt-handler rows are the timer-expiry or timeout work of the same call; a row labelled twice is the same measurement from the task side and from the handler side. Read the figures as an upper bound on the core's own work, not as a promise about a port.

Worst section: about 56114 estimated cycles (design: 620). Every row visits at most 96 nodes: yes.

