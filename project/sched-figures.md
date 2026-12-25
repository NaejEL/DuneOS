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
| Record of one core with its idle task block, 1 core | about 300 (study) | 184 | 184 | 184 | the idle task block is the 112-byte task block, stack excluded |
| Record of one core with its idle task block, 2 cores | about 300 (study) | 184 | 184 | 184 | the idle task block is the 112-byte task block, stack excluded |

## Code at -Os (text + read-only data, the five files)

| Cores | Design | Xtensa | RV32IMAC | Cortex-M33 |
|---|---|---|---|---|
| 1 | 7000-10000 | 11341 | 12565 | 11000 |
| 2 | 7000-10000 | 13298 | 14765 | 12832 |

Per file, 2 cores:

| File | Xtensa | RV32IMAC | Cortex-M33 |
|---|---|---|---|
| dsched.c | 4913 | 5377 | 4380 |
| dsched_timer.c | 727 | 820 | 596 |
| dsched_class.c | 3366 | 3758 | 3230 |
| dsched_sync.c | 3291 | 3754 | 3696 |
| dsched_service.c | 1001 | 1056 | 930 |

Static data of the core (bss + data, 2 cores): ESP32-S3 (Xtensa LX7) 424 B, RV32IMAC 424 B, Cortex-M33 424 B.

## One core (AC23)

With `DSCHED_NUM_CORES=1` the objects of all three instruction sets contain no reference to `dsched_port_lock`, `dsched_port_unlock`, `dsched_port_ipi` or `dsched_port_core_id`, no atomic instruction (`ldrex`/`strex`, `amo*`/`lr.w`/`sc.w`, `s32c1i`/`l32ai`/`s32ri`) and define no steal function.

| Target | Code, 1 core | Code, 2 cores | Core record x cores, 1 | Core record x cores, 2 |
|---|---|---|---|---|
| ESP32-S3 (Xtensa LX7) | 11341 | 13298 | 184 | 368 |
| RV32IMAC | 12565 | 14765 | 184 | 368 |
| Cortex-M33 | 11000 | 12832 | 184 | 368 |

## Rows more than 25 % over their estimate

- ESP32-S3 (Xtensa LX7) with 2 core(s): 13298 B, more than 25 % above the 10 KB upper estimate
- RV32IMAC with 1 core(s): 12565 B, more than 25 % above the 10 KB upper estimate
- RV32IMAC with 2 core(s): 14765 B, more than 25 % above the 10 KB upper estimate
- Cortex-M33 with 2 core(s): 12832 B, more than 25 % above the 10 KB upper estimate

## Longest locked section per call (AC22)

Measured by running the real core in the simulator (2 virtual cores) with 32 ready tasks, 32 timers and 32 waiters, single-stepping the host process while the running activity holds the scheduler lock (`tests/host/sched/figures/lock_profile.c`). A node visit is a touch of a task block or object that follows a touch of another one (a page each in the profiler): a node walked twice counts twice. Loads and stores are classified from the disassembly of the host build (x86-64, `-O1`, stack traffic excluded). The cycle column is an ESTIMATE, not a measurement: the instructions executed inside the core's own functions (the simulator's port functions are excluded), scaled by the static ratio of Xtensa -Os to host -O1 instructions over the five files (0.90), plus one extra cycle per load, at one cycle per instruction, with no cache or flash wait states; it is a guide to the order of magnitude and can be 50 % off in either direction. The design's figure is 620 cycles.

| Call | Instructions | Of them in the core itself | Node visits | Loads | Stores | Estimated Xtensa cycles (core only) | Sections seen |
|---|---|---|---|---|---|---|---|
| task_init (32 ready tasks) | 680 | 629 | 42 | 106 | 8 | 653 | 2 |
| timer_start, earliest of 32 | 470 | 414 | 38 | 92 | 9 | 443 | 1 |
| sem_give, wakes 1 of 32 waiters | 1147 | 1090 | 154 | 229 | 15 | 1174 | 1 |
| sem_take, blocks (32 waiters, 32 timers | 215 | 158 | 2 | 13 | 3 | 149 | 1 |
| (interrupt handlers) | 1152 | 1045 | 40 | 153 | 32 | 1062 | 246 |
| evgrp_set, wakes 32 waiters | 9778 | 9637 | 1418 | 2222 | 99 | 10624 | 5 |
| sleep, 32 timers expire meanwhile | 260 | 191 | 6 | 22 | 8 | 185 | 2 |
| mutex_lock, chain depth 1 | 597 | 497 | 31 | 75 | 35 | 502 | 3 |
| (interrupt handlers) | 626 | 560 | 26 | 79 | 37 | 566 | 5 |
| mutex_lock, chain depth 2 | 685 | 585 | 45 | 96 | 47 | 598 | 3 |
| (interrupt handlers) | 712 | 646 | 40 | 99 | 49 | 660 | 5 |
| mutex_lock, chain depth 4 | 838 | 738 | 73 | 132 | 68 | 767 | 3 |
| (interrupt handlers) | 858 | 792 | 68 | 133 | 69 | 821 | 5 |
| mutex_lock, chain depth 8 | 838 | 738 | 73 | 132 | 68 | 767 | 3 |
| (interrupt handlers) | 858 | 792 | 68 | 133 | 69 | 821 | 5 |
| mutex_lock, chain depth 16 | 838 | 738 | 73 | 132 | 68 | 767 | 3 |
| (interrupt handlers) | 858 | 792 | 68 | 133 | 69 | 821 | 5 |

The instruction column includes the simulator's port functions (lock, trace, interrupt mask); the core column leaves them out. The build has no DSCHED_CHECKS. The interrupt-handler rows are the timer-expiry or timeout work of the same call; a row labelled twice is the same measurement from the task side and from the handler side. Read the figures as an upper bound on the core's own work, not as a promise about a port.

Worst section: about 10624 estimated cycles (design: 620). Rows over 96 node visits: sem_give, wakes 1 of 32 waiters (154), evgrp_set, wakes 32 waiters (1418).

