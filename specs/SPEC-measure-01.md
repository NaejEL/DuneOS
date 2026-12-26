Status: APPROVED (owner, 2026-12-24)
Blocking questions: none
Priority: 2
Files scope: specs/SPEC-measure-01.md, kconfig/sdkconfig.measure, kconfig/sdkconfig.cpu240, kconfig/sdkconfig.cpu240-dfs, platform/esp_idf/setup.cmake, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/src/diag/**, tools/dbt/kernel.py, tools/dbt/cli.py, tools/measure-report.py, tools/dbt/tests/**, tests/host/**, tests/board/measure*.yaml, tests/board/measure/**, project/latency-ledger.md, project/cpu240-study.md, project/roadmap/board-runs-pending.md, docs/dev/build-and-flash.md, ROADMAP.md, .github/workflows/ci.yml
Depends on: none (it is stage 1 of the scheduler design and CP-0 of SPEC-core-place-01)
Delivered when: the verifier approves AC1-AC12 and the board runs of AC13 are recorded (they need a person at the bench and are pooled with the train).

# SPEC — MEASURE-01: the measuring stage, and a 240 MHz trial

The owner said yes on 2026-12-24. DuneOS's own scheduler and the placement of work on two cores
both need figures nobody has: how long interrupts stay off (term `I` of the worst latency
`L = I + N x S + E`), how late a task starts, how much CPU an app really gets, how long a flash
write stops each core. This spec builds the instrument, the loads and the report tool. It measures
today's FreeRTOS kernels; it changes no shipped image.

## Scope

1. A measurement kernel (`--measure`), off by default, in `build-<board>.measure/`, that no profile,
   board or release can select.
2. Eight headless load scripts under `tests/board/measure-*.yaml`.
3. A 240 MHz kernel (`--cpu240`, and `--cpu240 dfs` for esp_pm), same rules, plus the study.
4. A report tool (`tools/measure-report.py`) and `project/latency-ledger.md`.
5. The merge of the two timer services: studied; built only if simple and safe.

## Acceptance criteria

- AC1 (I) Per core, the longest time interrupts are off, at two thresholds (level 1 and above: the
  tick and the drivers; level 3 and above: the whole kernel), with the program addresses of its
  first and last sample, from the CPU's cycle counter and the PS interrupt level read by a level-5
  sampler (Xtensa). The ledger says what the method misses. RISC-V: not measured, the timer-ISR
  lateness stands in.
- AC2 (latency) Timer interrupt to the first instruction of the highest-priority task, and GPIO
  interrupt to the same, per core: histogram, p50, p99, p99.9, max.
- AC3 (CPU) Per core: idle time (FreeRTOS run-time statistics) and the share of a core (in MHz of the cycle counter) that a fixed
  computation at the priority of an app obtains.
- AC4 (flash) Each flash write and erase: duration, and each stop window (both cores) with the
  caller's core; kind, size, count, max and total.
- AC5 (census) Every task (name, core or any, priority, CPU time) and every interrupt (core,
  number, level, source).
- AC6 One file per run: `/run/measure` (results) and `/run/measure_census`, driven by
  `/tmp/measure.ctl` (`reset`, `dump`, `census`), also on the console through klog.
- AC7 Off by default: the Kconfig symbol is `n` everywhere; a pytest proves no profile, board,
  bspgen output, release path or `system` command can select the measurement or 240 MHz kernels,
  and that a stray environment variable cannot turn the ordinary build into one.
- AC8 Host tests: percentile arithmetic, run tracking, report format, the report tool's parsing,
  table and ledger update, address resolution.
- AC9 Loads, one script per role: idle, WiFi send, WiFi receive, USB transfer, WiFi and USB, writes
  to /data, display redraw, bala's sensor loop with motors off on the M5 Core. Nothing sounds, no
  motor, no SSID or password in a file; a pytest checks them.
- AC10 `project/latency-ledger.md` lists every board and role; unmeasured rows say "not measured".
- AC11 240 MHz: `project/cpu240-study.md` lists every 160 MHz assumption, what ESP-IDF needs,
  whether the clock can rise under load only, and what the board run must measure.
- AC12 Gates: the ordinary kernels are byte-identical (code and data) with and without the new
  files; measurement and 240 MHz kernels build for the CardPuter, T-Embed, M5 Core and, the
  measurement kernel only, the Guition; one full `python3 tools/dbt.py test`.
- AC13 Board runs (not possible here): the order and duration are in the ledger.

## Method and limits, stated once

- The sampler reads the interrupt level of the code it interrupted. It sees sections longer than one
  sample period (40 us by default) and gives their length to within one period. It cannot see
  sections that mask level 4 and above, the non-maskable interrupt, or time spent with the cache
  off (flash writes are measured by their own hooks). A late sample is counted as a gap.
- The timer-to-task latency includes the timer ISR's own lateness, read from the timer counter.
- A flash operation's kind is the last one entered; two tasks writing at once can swap it. The stop
  windows are exact.
- The usable figure comes from a probe, not a load: a fixed computation of about 1 ms every 20 ms
  at priority 2. Its elapsed cycles against the cheapest one seen give the share of a core an app
  gets when it starts computing; it says nothing about work that is already queued.

## Out of scope

The scheduler itself, placement changes, any default that moves, an affinity API, a new app, new
board field, new dbt command (`flash kernel` gains flags only), the Guition's interrupt-off
sampler, making 240 MHz a default (the owner's decision, with the figures).
