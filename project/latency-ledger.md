# Latency ledger

What DuneOS's own scheduler and the placement of work on two cores need to know, measured on the
kernels that exist today (FreeRTOS in ESP-IDF 6.0.1). Stage 1 of the scheduler design and CP-0 of
[`specs/SPEC-core-place-01.md`](../specs/SPEC-core-place-01.md); the instrument is
[`specs/SPEC-measure-01.md`](../specs/SPEC-measure-01.md). Every cell is "not measured" until a board has
run it: nothing in this file was measured on a board when it was written.

The worst latency of a hard task is `L = I + N x S + E`. This ledger gives **I**, the longest time
interrupts are off outside our own kernel, and the numbers the placement decision needs: the delay from an
interrupt to the first instruction of the highest-priority task, what is left of each core for an app,
and how long a flash write holds both cores.

## The instrument

A kernel built with `python3 tools/dbt.py flash kernel --measure` (own build directory
`build-<board>.measure/`; no profile, board or release can select it, and the shipped images carry none of it).
It adds, from three seconds after boot:

| Figure | How |
|---|---|
| Interrupts kept off, per core | The level-1 probe timer's longest wait (direct). A level-5 timer interrupt (above everything the kernel masks) stamps every 40 us the cycle counter, the interrupted code's PS and its PC; a task folds the stream into streaks at "level 1 and above" and "level 3 and above" (upper bounds, with their addresses). Xtensa only. |
| Timer interrupt to the top task | A general-purpose timer (period 1013 us, level 1) per core, never reloaded: each alarm is armed for a time software computed, so an alarm served late reports its true lateness against the schedule, and the slots it swallowed are counted (`missed`). The interrupt pushes a record (due time, the clock at its entry) into a queue of 64; the task at the highest priority reads the same clock when it starts and pairs it with every record that woke it. Both stamps come from the timer's own 10 MHz counter, which does not depend on the CPU clock. Histogram, p50, p99, p99.9, max. |
| GPIO interrupt to the top task | A pad driven as input and output takes its own rising edge; alternates the target core. The stimulus' stamp, the interrupt's and the task's all come from one free-running 10 MHz timer no core owns, so the stamps of two cores subtract. Each edge has a number: an interrupt serving two edges at once pairs the oldest and counts the other as merged. Needs a free pin (`--measure-gpio N`). |
| Idle and usable CPU | FreeRTOS run-time statistics (idle task per core); a 1 ms computation every 20 ms at an app's priority: its elapsed cycles, less what the instrument's own interrupts took during it, against the cheapest one are the share of a core an app gets. The instrument's own interrupts are measured (`ownisr`) and the idle share is given with them taken out (`idle_floor`). |
| CPU clock check | At start each core compares its cycle counter with esp_timer over 200 ms and prints the MHz it measured (`clock`), with what one read of the latency clock costs. `ok=1` only when it is within 1 % of the frequency the build is meant for (160, 240 or, on the Guition, 360): the load scripts require it, and the report tool refuses a run that says otherwise or whose kernel is not the one its file name claims. |
| Flash | `esp_flash_write`, `esp_flash_erase_region`, `esp_flash_erase_chip` and the cache-off window of each operation are wrapped: count, bytes, duration, the time the caller is held and the time both caches are off. |
| Census | Every task (name, core or any, priority, CPU time) and every interrupt (core, number, level, source). |

Results are `measure:` lines in `/run/measure` and `/run/measure_census` and in klog (tag `meas`); a script writes
`echo reset|dump|census > /tmp/measure.ctl`. A report is also written every 30 s, to `/run/measure_auto` and with
`trigger=auto` in its `begin` line: the report tool never takes it as a run, so it cannot be mistaken for the last block of a
transcript. Every report ends with `end lines=N dropped=M`; a report whose lines are not all there is refused.

### What the method misses

- **Interrupts off.** Two figures, with different standing. `waited_max_us` is direct: the longest the level-1
  probe timer's interrupt was served after the time it was due, which is what a masked section does to a driver
  interrupt. The alarm is armed against an absolute schedule on a counter that is not reloaded, so a hold-off of
  one, two or ten periods is reported as that long (the slots it swallowed are counted), not modulo the period.
  It is exact, to the clock's 100 ns plus one clock read, for sections longer than the timer period (1013 us, so
  each such section covers an alarm) and probabilistic for shorter ones (a 0.4 ms section is caught about four
  times in ten). It includes the interrupt's own entry (the quickest entry seen is printed as `entry_floor_us`). The sampler's
  `streak` is an **upper bound only**: it counts consecutive samples (40 us apart) whose interrupted code had the
  level raised, so two separate short sections less than one period apart count as one streak. The first
  idle run showed 2.2 to 2.5 ms streaks against a longest wait of 0.43 ms; the streaks were bursts of short
  sections (heap, log ring and task-list locks, and the report's own printing, now excluded). Quote `waited`; use
  the streak's addresses only as a place to look, not as a duration. The level-3 streak also counts every sample taken
  in exception mode (PS.EXCM) as level 3, and two sections less than one sampler period (40 us) apart are one streak:
  both are said next to the figure in every table and in the `irqoff` line (`bound=upper merge_us=40 excm_as_l3=1`). The sampler misses what masks level 4 and above
  or the non-maskable interrupt (it shows as a **gap**), and time with the caches off (the flash hooks measure
  that). On the ESP32-P4 (RISC-V) there is no sampler and `waited` is all there is.
- **Latency.** The timer is an ordinary driver interrupt (level 1, its interrupt not flagged IRAM-safe): it waits out
  flash operations like every driver does; the driver's handler and the clock read are in IRAM so the instrument adds
  no cache miss of its own. Each stamp is one read of a 10 MHz counter and costs a few tens of CPU cycles at most
  (`stamp_ns` in the `clock` line, the cheapest of 64 reads), which every latency includes; the GPIO figure also
  includes the pad's own rise and the interrupt's entry. Run-time statistics are on in this kernel and add a clock
  read to each context switch.
- **The instrument's own interrupts.** The sampler takes about 2 % of a core and the timer 0.2 to 0.5 %; the time
  of an interrupt that hits the idle task is counted as idle. `ownisr` gives each share: the sampler's is counted
  inside its handler (exact, less the vector's entry), the timer's and the GPIO's are the callback plus the dispatch
  in and out, estimated as twice the quickest entry seen. `idle_floor_pct` takes them out of the idle share (a lower
  bound on true idle, the plain idle being an upper bound: the system's own interrupts are still in both), and the
  usable-CPU probe subtracts them from its elapsed cycles. The estimate leaves about a percentage point of slack in
  usable CPU.
- **Flash.** The kind of an operation is the last one entered; two tasks writing together can swap it (the stop
  windows are exact). An operation outside the wrapped calls is counted as `other`.
- **Usable CPU.** A probe, not a load. It says what an app gets when it starts computing, not what queued work gets. (The first run's figure was wrong: the compiler had removed the probe's loop. Fixed; the run is to be redone.)
- **Frequency.** With dynamic frequency (`--cpu-trial 240dfs`) the cycle counter runs at the current clock, so nothing
  counted in cycles is a time: that kernel runs no sampler and prints no interrupt-off, usable-CPU, own-interrupt or
  flash-stop figure (`freq=dfs` in `begin`), and the report tool refuses one that does. Its latency figures come from
  the timers' 10 MHz counter, which the driver keeps off the changing clock, and idle comes from esp_timer.
  On every other kernel the `clock` line proves the CPU runs at the frequency the build asked for.
- The census reads FreeRTOS's own lists: a task that exists only between two reads is missed.

## Procedure

Needs a person at the bench for the boards and the second board that is the WiFi peer. The orchestrator runs the
scripts; each is one headless session with a reboot of its own, run three times, with
`python3 tools/dbt.py shell script tests/board/<script>.yaml --usb <port> --log <role>-<board>-<n>.log`.

1. **Build and flash the measurement kernel** of the board: `python3 tools/dbt.py flash kernel --measure [--measure-gpio N]`
   (about 4 minutes to build, 1 to flash). The pin must be free on the board; none is chosen here. Nothing else
   changes: the board keeps its image and its apps. The peer board keeps its ordinary kernel.
2. **Run the roles in this order** (each at 3 runs; times include the reboot and the 20 s settling):

   | # | Script | Peer script, started first | One run takes |
   |---|---|---|---|
   | 1 | `measure-idle.yaml` | - | 2 min |
   | 2 | `measure-display.yaml` (`measure-display-dsi.yaml` on the Guition) | - | 2.5 min |
   | 3 | `measure-data.yaml` | - | 2 min |
   | 4 | `measure-usb.yaml` (not the M5 Core) | - | 2 min |
   | 5 | `measure-wifi-send.yaml` | `measure-peer-sink.yaml`, 15 s ahead | 3.5 min |
   | 6 | `measure-wifi-receive.yaml` | `measure-peer-source.yaml`, at most 20 s ahead | 3.5 min |
   | 7 | `measure-wifi-usb.yaml` (not the M5 Core) | `measure-peer-sink.yaml`, 15 s ahead | 3.5 min |
   | 8 | `measure-bala.yaml` (the M5 Core only; motors never enabled) | - | 3.5 min |

   About 60 minutes of board time per board for 3 runs of every role, 20 minutes more for the peers' setup.
3. **Read the `clock` lines first.** `ok=1` on both cores, `measured_mhz` within 1 % of 160 (240 on a `--cpu-trial 240`
   kernel, 360 on the Guition): the scripts stop on `ok=0`, and `measure-report.py add` refuses a transcript whose kernel
   is not the one named by `--variant`. **File each transcript**: `python3 tools/measure-report.py add --variant measure --board <board> --role <role> <log>...
   [--elf build-<board>.measure/duneos.elf]` (the ELF resolves the interrupt-off addresses to functions). It writes
   `project/latency-runs/` and rebuilds the tables below. `python3 tools/measure-report.py table <log>` shows one run.
4. **Idle current** (T-Embed only): `measure-current-start.yaml`, a person unplugs the cable for 12 minutes,
   plugs it back, `measure-current-read.yaml`. Once on the ordinary kernel and once on the 240 MHz one.
5. **240 MHz**: repeat steps 1 to 3 with `--cpu-trial 240` (and `240dfs` on one board) for the roles idle, WiFi send and
   display, adding `--measure` to the build to get the same figures. `project/cpu240-study.md` says what to compare.

The T-Embed is flashed last: a board that does not boot has to be opened.

<!-- tables:begin (generated by tools/measure-report.py render; do not edit) -->

### Interrupts kept off (term I of the worst latency)

`waited` is the longest the level-1 probe timer's interrupt was held up on that core, against an absolute schedule that does not restart at each alarm: a direct measurement, the figure to quote. A hold-off shorter than the 1013 us period is seen only if it covers an alarm. `streak` is the longest run of consecutive samples (40 us apart) whose interrupted code had interrupts raised to level 1 or 3: an UPPER BOUND only, because separate sections less than one sampler period apart join into one streak, and the level-3 streak also counts every entry into exception mode as level 3; `where` is where the longest streak began and ended. Microseconds. Worst-case columns are the maximum over the runs; `n` is the total of timer samples over the runs.

| Kernel | Board | Role | Runs | waited c0 | waited c1 | L1 streak c0 (upper bound) | where c0 | L1 streak c1 (upper bound) | where c1 | L3 streak c0 (upper bound, EXCM as L3) | L3 streak c1 (upper bound, EXCM as L3) |
|---|---|---|---|---|---|---|---|---|---|---|---|
| measure | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | bala | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | idle | 0 | not measured | not measured | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler |
| measure | guition-jc4880p443c | wifi-send | 0 | not measured | not measured | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler |
| measure | guition-jc4880p443c | wifi-receive | 0 | not measured | not measured | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler |
| measure | guition-jc4880p443c | usb | 0 | not measured | not measured | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler |
| measure | guition-jc4880p443c | wifi-usb | 0 | not measured | not measured | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler |
| measure | guition-jc4880p443c | data-writes | 0 | not measured | not measured | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler |
| measure | guition-jc4880p443c | display | 0 | not measured | not measured | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler |
| measure-cpu240 | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |

### Timer interrupt to the first instruction of the highest-priority task (microseconds)

Each alarm is measured against the time it was scheduled for; a late alarm is reported with its true lateness and the slots it swallowed are counted (`missed`). p99.9 and max are the maximum over the runs; p50 and p99 the median with the range; `n` is the total samples. Every figure includes one read of the latency clock (see the run's `one clock read`).

| Kernel | Board | Role | Runs | p50 c0 | p99 c0 | p99.9 c0 | max c0 | n c0 | missed c0 | p50 c1 | p99 c1 | p99.9 c1 | max c1 | n c1 | missed c1 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| measure | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | bala | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | wifi-usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |

### GPIO interrupt to the first instruction of the highest-priority task (microseconds)

Needs a free pin: `dbt flash kernel --measure --measure-gpio N`. All three stamps come from one free-running clock the cores share; the clock starts at the stimulus' own stamp, so the figure includes the pad's rise and the interrupt's entry.

| Kernel | Board | Role | Runs | p50 c0 | p99 c0 | p99.9 c0 | max c0 | n c0 | p50 c1 | p99 c1 | p99.9 c1 | max c1 | n c1 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| measure | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | bala | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | wifi-usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |

### What an app can use

Idle is the share of wall time in the idle task, which also counts every interrupt that hit it: the instrument's own are taken out in `idle floor` (a lower bound on true idle, the plain idle an upper bound). Usable is the share of a core, in MHz of the cycle counter, that a 1 ms computation at an app's priority obtained with the instrument's own interrupts removed (the sampler exactly; the timer and GPIO interrupts with their dispatch estimated as twice the quickest entry seen): about a percentage point of slack, and nothing the system's own interrupts took is removed. Not reported when the CPU clock changes.

| Kernel | Board | Role | Runs | idle % c0 | idle floor % c0 | own isr % c0 | idle % c1 | idle floor % c1 | own isr % c1 | usable MHz c0 | usable MHz c1 | CPU MHz | measured MHz c0 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| measure | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | bala | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | wifi-usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |

### Flash writes and erases

Operation and stop times in microseconds, longest over the runs; a stop is one window with the caches off and both cores held.

| Kernel | Board | Role | Runs | writes | write max us | write stops | write stop max us | erases | erase max us | erase stops | erase stop max us |
|---|---|---|---|---|---|---|---|---|---|---|---|
| measure | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | bala | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | wifi-usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured | not measured | not measured |

### The load's own figures

WiFi in kB/s as the test app prints it, bala's control cycle in microseconds.

| Kernel | Board | Role | Runs | send kB/s | receive kB/s | bala cycle max us | bala cycle mean us |
|---|---|---|---|---|---|---|---|
| measure | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-receive | 0 | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | usb | 0 | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-usb | 0 | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | data-writes | 0 | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-receive | 0 | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | usb | 0 | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-usb | 0 | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | data-writes | 0 | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured |
| measure | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured |
| measure | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured |
| measure | m5stack-core | wifi-receive | 0 | not measured | not measured | not measured | not measured |
| measure | m5stack-core | data-writes | 0 | not measured | not measured | not measured | not measured |
| measure | m5stack-core | display | 0 | not measured | not measured | not measured | not measured |
| measure | m5stack-core | bala | 0 | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | idle | 0 | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | wifi-send | 0 | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | wifi-receive | 0 | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | usb | 0 | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | wifi-usb | 0 | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | data-writes | 0 | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | display | 0 | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | display | 0 | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | display | 0 | not measured | not measured | not measured | not measured |

### Withdrawn runs

Kept in `project/latency-runs/` for the record, in no table above:

- `measure__m5stack-cardputer__display__1.txt`: first instrument (before the review of 2026-12-25): its timer lateness was read from a counter that reloads at each alarm, its GPIO stamps mixed two cores' cycle counters, its report was in a buffer that dropped lines unseen, and its usable-CPU probe had been removed by the compiler; take the role again
- `measure__m5stack-cardputer__display__2.txt`: first instrument (before the review of 2026-12-25): its timer lateness was read from a counter that reloads at each alarm, its GPIO stamps mixed two cores' cycle counters, its report was in a buffer that dropped lines unseen, and its usable-CPU probe had been removed by the compiler; take the role again
- `measure__m5stack-cardputer__display__3.txt`: first instrument (before the review of 2026-12-25): its timer lateness was read from a counter that reloads at each alarm, its GPIO stamps mixed two cores' cycle counters, its report was in a buffer that dropped lines unseen, and its usable-CPU probe had been removed by the compiler; take the role again
- `measure__m5stack-cardputer__idle__1.txt`: first instrument (before the review of 2026-12-25): its timer lateness was read from a counter that reloads at each alarm, its GPIO stamps mixed two cores' cycle counters, its report was in a buffer that dropped lines unseen, and its usable-CPU probe had been removed by the compiler; take the role again
- `measure__m5stack-cardputer__idle__2.txt`: first instrument (before the review of 2026-12-25): its timer lateness was read from a counter that reloads at each alarm, its GPIO stamps mixed two cores' cycle counters, its report was in a buffer that dropped lines unseen, and its usable-CPU probe had been removed by the compiler; take the role again
- `measure__m5stack-cardputer__idle__3.txt`: first instrument (before the review of 2026-12-25): its timer lateness was read from a counter that reloads at each alarm, its GPIO stamps mixed two cores' cycle counters, its report was in a buffer that dropped lines unseen, and its usable-CPU probe had been removed by the compiler; take the role again

### Rows that do not exist

- bala runs on the M5Stack Core only: 3 combination(s), e.g. `measure/guition-jc4880p443c/bala`.
- the ESP32 has no USB controller: 2 combination(s), e.g. `measure/m5stack-core/usb`.
- the ESP32-P4 runs at 360 MHz; the trial is for the ESP32-S3 and ESP32 boards: 16 combination(s), e.g. `measure-cpu240/guition-jc4880p443c/bala`.
- the trial's figures are idle, WiFi send and the redraw: 30 combination(s), e.g. `measure-cpu240/lilygo-t-embed-cc1101/bala`.

<!-- tables:end -->

## Findings

None yet: no board has run the instrument.
