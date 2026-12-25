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
| 1 | 7000-10000 | 9761 | 10774 | 9446 |
| 2 | 7000-10000 | 11053 | 12156 | 10634 |

Per file, 2 cores:

| File | Xtensa | RV32IMAC | Cortex-M33 |
|---|---|---|---|
| dsched.c | 3996 | 4247 | 3539 |
| dsched_timer.c | 737 | 820 | 596 |
| dsched_class.c | 2440 | 2766 | 2424 |
| dsched_sync.c | 2955 | 3331 | 3229 |
| dsched_service.c | 925 | 992 | 846 |

Static data of the core (bss + data, 2 cores): ESP32-S3 (Xtensa LX7) 404 B, RV32IMAC 404 B, Cortex-M33 404 B.

## One core (AC23)

With `DSCHED_NUM_CORES=1` the objects of all three instruction sets contain no reference to `dsched_port_lock`, `dsched_port_unlock`, `dsched_port_ipi` or `dsched_port_core_id`, no atomic instruction (`ldrex`/`strex`, `amo*`/`lr.w`/`sc.w`, `s32c1i`/`l32ai`/`s32ri`) and define no steal function.

| Target | Code, 1 core | Code, 2 cores | Core record x cores, 1 | Core record x cores, 2 |
|---|---|---|---|---|
| ESP32-S3 (Xtensa LX7) | 9761 | 11053 | 176 | 352 |
| RV32IMAC | 10774 | 12156 | 176 | 352 |
| Cortex-M33 | 9446 | 10634 | 176 | 352 |

## Longest locked section per call (AC22)

Measured by running the real core in the simulator (2 virtual cores) with 32 ready tasks, 32 timers and 32 waiters, single-stepping the host process while the running activity holds the scheduler lock (`tests/host/sched/figures/lock_profile.c`). A node is a task block or object the section touched (a page each in the profiler). Loads and stores are classified from the disassembly of the host build (x86-64, `-O1`, stack traffic excluded). The cycle column is an ESTIMATE, not a measurement: the instructions executed inside the core's own functions (the simulator's port functions are excluded), scaled by the static ratio of Xtensa -Os to host -O1 instructions over the five files (0.91), plus one extra cycle per load, at one cycle per instruction, with no cache or flash wait states; it is a guide to the order of magnitude and can be 50 % off in either direction. The design's figure is 620 cycles.

| Call | Instructions | Of them in the core itself | Nodes visited | Loads | Stores | Estimated Xtensa cycles (core only) | Sections seen |
|---|---|---|---|---|---|---|---|
| task_init (32 ready tasks) | 646 | 597 | 35 | 105 | 7 | 627 | 2 |
| timer_start, earliest of 32 | 472 | 416 | 35 | 94 | 9 | 451 | 1 |
| sem_give, wakes 1 of 32 waiters | 769 | 714 | 38 | 126 | 16 | 751 | 1 |
| sem_take, blocks (32 waiters, 32 timers | 189 | 138 | 2 | 9 | 4 | 130 | 1 |
| (interrupt handlers) | 955 | 891 | 66 | 171 | 15 | 951 | 246 |
| evgrp_set, wakes 32 waiters | 783 | 728 | 38 | 127 | 17 | 765 | 34 |
| sleep, 32 timers expire meanwhile | 266 | 197 | 2 | 22 | 8 | 192 | 2 |
| mutex_lock, chain depth 1 | 582 | 487 | 5 | 74 | 34 | 497 | 3 |
| (interrupt handlers) | 534 | 470 | 5 | 77 | 37 | 486 | 5 |
| mutex_lock, chain depth 2 | 669 | 574 | 7 | 94 | 46 | 593 | 3 |
| (interrupt handlers) | 621 | 557 | 7 | 97 | 49 | 582 | 5 |
| mutex_lock, chain depth 4 | 843 | 748 | 11 | 134 | 70 | 784 | 3 |
| (interrupt handlers) | 795 | 731 | 11 | 137 | 73 | 776 | 5 |
| mutex_lock, chain depth 8 | 1191 | 1096 | 19 | 214 | 118 | 1171 | 3 |
| (interrupt handlers) | 1143 | 1079 | 19 | 217 | 121 | 1162 | 5 |
| mutex_lock, chain depth 16 | 1861 | 1766 | 35 | 368 | 211 | 1916 | 3 |
| (interrupt handlers) | 1809 | 1745 | 35 | 370 | 213 | 1904 | 5 |

The instruction column includes the simulator's port functions (lock, trace, interrupt mask); the core column leaves them out. The build has no DSCHED_CHECKS. The interrupt-handler rows are the timer-expiry or timeout work of the same call; a row labelled twice is the same measurement from the task side and from the handler side. Read the figures as an upper bound on the core's own work, not as a promise about a port.

Worst section: about 1916 estimated cycles (design: 620). Every row visits at most 96 nodes: yes.

