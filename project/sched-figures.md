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

Measured by running the real core in the simulator (2 virtual cores) with 32 ready tasks, 32 timers and 32 waiters, single-stepping the host process while the running activity holds the scheduler lock (`tests/host/sched/figures/lock_profile.c`). A node is a task block or object the section touched (a page each in the profiler). Loads and stores are classified from the disassembly of the host build (x86-64, `-O1`, stack traffic excluded). The cycle column is an ESTIMATE, not a measurement: host instructions plus one extra cycle per load, at one cycle per Xtensa instruction, with no cache or flash wait states; it is a guide to the order of magnitude and can be 50 % off in either direction. The design's figure is 620 cycles.

| Call | Instructions | Nodes visited | Loads | Stores | Estimated Xtensa cycles | Sections seen |
|---|---|---|---|---|---|---|
| task_init (32 ready tasks) | 687 | 35 | 114 | 7 | 801 | 2 |
| timer_start, earliest of 32 | 498 | 35 | 100 | 10 | 598 | 1 |
| sem_give, wakes 1 of 32 waiters | 831 | 38 | 141 | 15 | 972 | 1 |
| sem_take, blocks (32 waiters, 32 timers | 189 | 2 | 9 | 4 | 198 | 1 |
| (interrupt handlers) | 1008 | 66 | 184 | 15 | 1192 | 246 |
| evgrp_set, wakes 32 waiters | 845 | 38 | 142 | 16 | 987 | 34 |
| sleep, 32 timers expire meanwhile | 279 | 2 | 26 | 9 | 305 | 2 |
| mutex_lock, chain depth 1 | 661 | 5 | 92 | 31 | 753 | 3 |
| (interrupt handlers) | 627 | 5 | 100 | 35 | 727 | 5 |
| mutex_lock, chain depth 2 | 775 | 7 | 118 | 41 | 893 | 3 |
| (interrupt handlers) | 741 | 7 | 126 | 45 | 867 | 5 |
| mutex_lock, chain depth 4 | 1003 | 11 | 170 | 61 | 1173 | 3 |
| (interrupt handlers) | 969 | 11 | 178 | 65 | 1147 | 5 |
| mutex_lock, chain depth 8 | 1459 | 19 | 274 | 101 | 1733 | 3 |
| (interrupt handlers) | 1425 | 19 | 282 | 105 | 1707 | 5 |
| mutex_lock, chain depth 16 | 2339 | 35 | 474 | 178 | 2813 | 3 |
| (interrupt handlers) | 2301 | 35 | 481 | 181 | 2782 | 5 |

The counts include the simulator's port functions (lock, trace, interrupt mask) that the section calls, which a real port replaces with a few instructions, and the interrupt-handler rows are the timer-expiry or timeout work of the same call; a row labelled twice is the same measurement from the task side and from the handler side. Read the figures as an upper bound on the core's own work, not as a promise about a port.

Worst section: about 2813 estimated cycles (design: 620). Every row visits at most 96 nodes: yes.

