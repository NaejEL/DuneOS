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
| Record of one core with its idle task block, 1 core | about 300 (study) | 192 | 192 | 192 | the idle task block is the 112-byte task block, stack excluded |
| Record of one core with its idle task block, 2 cores | about 300 (study) | 192 | 192 | 192 | the idle task block is the 112-byte task block, stack excluded |

## Code at -Os (text + read-only data, the five files)

| Cores | Design | Xtensa | RV32IMAC | Cortex-M33 |
|---|---|---|---|---|
| 1 | 7000-10000 | 11767 | 13003 | 11594 |
| 2 | 7000-10000 | 13752 | 15277 | 13534 |

Per file, 2 cores:

| File | Xtensa | RV32IMAC | Cortex-M33 |
|---|---|---|---|
| dsched.c | 5119 | 5651 | 4790 |
| dsched_timer.c | 710 | 820 | 602 |
| dsched_class.c | 3462 | 3876 | 3346 |
| dsched_sync.c | 3451 | 3864 | 3840 |
| dsched_service.c | 1010 | 1066 | 956 |

Static data of the core (bss + data, 2 cores): ESP32-S3 (Xtensa LX7) 456 B, RV32IMAC 456 B, Cortex-M33 456 B.

## One core (AC23)

With `DSCHED_NUM_CORES=1` the objects of all three instruction sets contain no reference to `dsched_port_lock`, `dsched_port_unlock`, `dsched_port_ipi` or `dsched_port_core_id`, no atomic instruction (`ldrex`/`strex`, `amo*`/`lr.w`/`sc.w`, `s32c1i`/`l32ai`/`s32ri`) and define no steal function.

| Target | Code, 1 core | Code, 2 cores | Core record x cores, 1 | Core record x cores, 2 |
|---|---|---|---|---|
| ESP32-S3 (Xtensa LX7) | 11767 | 13752 | 192 | 384 |
| RV32IMAC | 13003 | 15277 | 192 | 384 |
| Cortex-M33 | 11594 | 13534 | 192 | 384 |

## Rows more than 25 % over their estimate

- ESP32-S3 (Xtensa LX7) with 2 core(s): 13752 B, more than 25 % above the 10 KB upper estimate
- RV32IMAC with 1 core(s): 13003 B, more than 25 % above the 10 KB upper estimate
- RV32IMAC with 2 core(s): 15277 B, more than 25 % above the 10 KB upper estimate
- Cortex-M33 with 2 core(s): 13534 B, more than 25 % above the 10 KB upper estimate

## Longest locked section per call (AC22)

Measured by running the real core in the simulator (2 virtual cores) with 32 ready tasks, 32 timers and 32 waiters, single-stepping the host process while the running activity holds the scheduler lock (`tests/host/sched/figures/lock_profile.c`). A node visit is a touch of a task block or object that follows a touch of another one (a page each in the profiler): a node walked twice counts twice. Loads and stores are classified from the disassembly of the host build (x86-64, `-O1`, stack traffic excluded). The cycle column is an ESTIMATE, not a measurement: the instructions executed inside the core's own functions (the simulator's port functions are excluded), scaled by the static ratio of Xtensa -Os to host -O1 instructions over the five files (0.89), plus one extra cycle per load, at one cycle per instruction, with no cache or flash wait states; it is a guide to the order of magnitude and can be 50 % off in either direction. The design's figure is 620 cycles.

| Call | Instructions | Of them in the core itself | Node visits | Loads | Stores | Estimated Xtensa cycles (core only) | Sections seen |
|---|---|---|---|---|---|---|---|
| task_init (32 ready tasks) | 685 | 634 | 42 | 107 | 8 | 649 | 2 |
| timer_start, earliest of 32 | 476 | 420 | 38 | 93 | 9 | 444 | 1 |
| timer_stop | 177 | 132 | 3 | 12 | 8 | 124 | 1 |
| timer_active | 156 | 111 | 1 | 7 | 3 | 102 | 1 |
| sem_give, wakes 1 of 32 waiters | 1161 | 1099 | 154 | 231 | 17 | 1167 | 1 |
| sem_give, no waiter | 164 | 119 | 1 | 9 | 4 | 110 | 1 |
| sem_take, immediate | 201 | 154 | 2 | 10 | 4 | 142 | 1 |
| sem_take, blocks (32 waiters, 32 timers) | 620 | 523 | 42 | 105 | 19 | 541 | 2 |
| switch | 1415 | 1307 | 69 | 218 | 33 | 1337 | 118 |
| on_ipi | 383 | 327 | 4 | 42 | 9 | 321 | 48 |
| on_timer | 967 | 901 | 73 | 172 | 15 | 941 | 91 |
| sem_deinit | 156 | 111 | 1 | 7 | 3 | 102 | 1 |
| sem_give, wakes a task of the other core | 647 | 545 | 8 | 52 | 17 | 521 | 1 |
| mutex_lock, free | 218 | 169 | 5 | 12 | 6 | 157 | 1 |
| mutex_unlock, no waiter | 210 | 163 | 5 | 13 | 10 | 152 | 2 |
| mutex_deinit | 161 | 116 | 1 | 8 | 5 | 107 | 1 |
| evgrp_wait, blocks (32 waiters) | 784 | 688 | 78 | 170 | 18 | 742 | 2 |
| evgrp_get | 155 | 110 | 1 | 7 | 3 | 101 | 1 |
| evgrp_clear | 156 | 111 | 1 | 6 | 3 | 101 | 1 |
| evgrp_set, wakes 32 waiters | 1390 | 1333 | 179 | 291 | 15 | 1429 | 33 |
| evgrp_wait, satisfied | 211 | 164 | 2 | 10 | 4 | 151 | 1 |
| yield | 175 | 128 | 2 | 12 | 3 | 120 | 1 |
| task_suspend, a ready task | 250 | 201 | 6 | 22 | 8 | 193 | 1 |
| task_resume | 1016 | 963 | 79 | 184 | 9 | 1008 | 1 |
| task_delete, a ready task | 271 | 222 | 6 | 25 | 13 | 214 | 1 |
| task_wait_dead, a task that is gone | 207 | 162 | 1 | 11 | 3 | 150 | 1 |
| task_consumed_us | 158 | 113 | 1 | 8 | 3 | 105 | 1 |
| core_idle_us | 177 | 130 | 0 | 11 | 3 | 122 | 1 |
| task_overruns | 155 | 110 | 1 | 7 | 3 | 101 | 1 |
| sleep_until, 32 timers expire meanwhile | 515 | 439 | 36 | 98 | 12 | 463 | 2 |
| sleep, 32 timers expire meanwhile | 261 | 192 | 6 | 22 | 8 | 184 | 2 |
| task_exit | 227 | 164 | 1 | 21 | 12 | 158 | 1 |
| mutex_lock, chain depth 1 | 617 | 517 | 31 | 78 | 35 | 515 | 3 |
| switch | 495 | 443 | 1 | 49 | 19 | 430 | 2 |
| on_timer | 627 | 561 | 26 | 79 | 37 | 559 | 3 |
| mutex_lock, chain depth 2 | 705 | 605 | 45 | 99 | 47 | 611 | 3 |
| switch | 495 | 443 | 1 | 49 | 19 | 430 | 2 |
| on_timer | 713 | 647 | 40 | 99 | 49 | 652 | 3 |
| mutex_lock, chain depth 4 | 858 | 758 | 73 | 135 | 68 | 777 | 3 |
| switch | 495 | 443 | 1 | 49 | 19 | 430 | 2 |
| on_timer | 859 | 793 | 68 | 133 | 69 | 811 | 3 |
| mutex_lock, chain depth 8 | 858 | 758 | 73 | 135 | 68 | 777 | 3 |
| switch | 495 | 443 | 1 | 49 | 19 | 430 | 2 |
| on_timer | 859 | 793 | 68 | 133 | 69 | 811 | 3 |
| mutex_lock, chain depth 16 | 858 | 758 | 73 | 135 | 68 | 777 | 3 |
| switch | 495 | 443 | 1 | 49 | 19 | 430 | 2 |
| on_timer | 859 | 793 | 68 | 133 | 69 | 811 | 3 |
| evgrp_deinit, 32 waiters | 801 | 748 | 44 | 122 | 14 | 764 | 34 |
| switch | 762 | 709 | 45 | 122 | 24 | 728 | 2 |
| on_timer | 711 | 645 | 39 | 108 | 15 | 658 | 3 |
| mutex_unlock, 32 waiters | 665 | 610 | 23 | 75 | 26 | 601 | 2 |
| switch | 514 | 461 | 10 | 60 | 24 | 455 | 2 |
| on_timer | 463 | 397 | 4 | 46 | 15 | 386 | 3 |
| queue_send, largest item, wakes a receiver | 1420 | 1363 | 15 | 228 | 178 | 1402 | 2 |
| queue_receive, largest item, wakes a sender | 1609 | 1554 | 24 | 234 | 177 | 1578 | 1 |
| queue_send, largest item, to the front | 1004 | 959 | 3 | 174 | 166 | 997 | 1 |
| queue_send, largest item, queue full | 164 | 119 | 1 | 8 | 3 | 110 | 1 |
| queue_receive, largest item, immediate | 1200 | 1153 | 4 | 178 | 166 | 1173 | 1 |
| queue_receive, largest item, empty | 200 | 153 | 2 | 10 | 3 | 141 | 1 |
| queue_deinit | 158 | 114 | 1 | 8 | 2 | 106 | 1 |
| switch | 1492 | 1437 | 157 | 341 | 25 | 1565 | 106 |
| on_timer | 1282 | 1209 | 58 | 220 | 38 | 1255 | 263 |
| reap_one | 179 | 134 | 3 | 12 | 9 | 125 | 3 |
| reap_one, none to reap | 179 | 134 | 3 | 12 | 9 | 125 | 2 |

`evgrp_set, wakes 32 waiters` takes the lock 33 times, and keeps its own core's interrupts off through all of them: about 41615 instructions in all (about 36906 estimated Xtensa cycles at the ratio above, 153 us at 240 MHz), against 1390 for its longest hold.

`evgrp_deinit, 32 waiters` takes the lock 34 times, and keeps its own core's interrupts off through all of them: about 22384 instructions in all (about 19851 estimated Xtensa cycles at the ratio above, 82 us at 240 MHz), against 801 for its longest hold.

The instruction column includes the simulator's port functions (lock, trace, interrupt mask); the core column leaves them out. The build has no DSCHED_CHECKS. The interrupt-handler rows are the timer-expiry or timeout work of the same call; a row labelled twice is the same measurement from the task side and from the handler side. Read the figures as an upper bound on the core's own work, not as a promise about a port.

Worst single hold: about 1578 estimated cycles (design: 620; limit 2400, 10 us at 240 MHz). Rows over the limit: none.

