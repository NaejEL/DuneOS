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
| Interrupts off, per core, with the address | A level-5 timer interrupt (above everything the kernel masks) stamps every 40 us the cycle counter, the interrupted code's PS and its PC. A task folds the stream into the longest runs at "level 1 and above" (masks the tick and the drivers) and "level 3 and above" (masks the whole kernel). Xtensa only. |
| Timer interrupt to the top task | A general-purpose timer (period 1013 us, level 1) wakes a task at the highest priority on each core. The interrupt's own lateness is read from the timer counter, the wake-up from the cycle counter. Histogram, p50, p99, p99.9, max. |
| GPIO interrupt to the top task | A pad driven as input and output takes its own rising edge; alternates the target core. Needs a free pin (`--measure-gpio N`). |
| Idle and usable CPU | FreeRTOS run-time statistics (idle task per core); a 1 ms computation every 20 ms at an app's priority: its elapsed cycles against the cheapest one are the share of a core an app gets. |
| Flash | `esp_flash_write`, `esp_flash_erase_region`, `esp_flash_erase_chip` and the cache-off window of each operation are wrapped: count, bytes, duration, the time the caller is held and the time both caches are off. |
| Census | Every task (name, core or any, priority, CPU time) and every interrupt (core, number, level, source). |

Results are `measure:` lines in `/run/measure` and `/run/measure_census` and in klog (tag `meas`); a script writes
`echo reset|dump|census > /tmp/measure.ctl`. A report is also printed every 30 s.

### What the method misses

- **Interrupts off.** The sampler sees a masked section only when it lasts longer than one period (40 us) and gives
  its length to within one period; a run is reported as (last sample - first sample) + one period. A section that
  masks level 4 and above (the interrupt watchdog, the cache-error path) or the non-maskable interrupt holds the sampler
  off too: it shows as a **gap**, not as a run. Time with the caches off (flash operations) is not interrupt-off time
  in the PS sense; it is measured by the flash hooks. `where` is where the first and the last sample of the longest run
  landed, not where the section began: the function holding a long section is almost always one of the two.
  On the ESP32-P4 (RISC-V) there is no sampler: the timer interrupt's lateness stands in and is a lower bound.
- **Latency.** The timer is an ordinary driver interrupt (level 1, not in IRAM): it waits out flash operations like
  every driver does. Run-time statistics are on in this kernel and add a clock read to each context switch.
- **Flash.** The kind of an operation is the last one entered; two tasks writing together can swap it (the stop
  windows are exact). An operation outside the wrapped calls is counted as `other`.
- **Usable CPU.** A probe, not a load. It says what an app gets when it starts computing, not what queued work gets.
- **Frequency.** With dynamic frequency (`--cpu-trial 240dfs`) the cycle counter runs at the current clock; microseconds
  of the interrupt-off figures are then approximate, the counts are exact.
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
3. **File each transcript**: `python3 tools/measure-report.py add --variant measure --board <board> --role <role> <log>...
   [--elf build-<board>.measure/duneos.elf]` (the ELF resolves the interrupt-off addresses to functions). It writes
   `project/latency-runs/` and rebuilds the tables below. `python3 tools/measure-report.py table <log>` shows one run.
4. **Idle current** (T-Embed only): `measure-current-start.yaml`, a person unplugs the cable for 12 minutes,
   plugs it back, `measure-current-read.yaml`. Once on the ordinary kernel and once on the 240 MHz one.
5. **240 MHz**: repeat steps 1 to 3 with `--cpu-trial 240` (and `240dfs` on one board) for the roles idle, WiFi send and
   display, adding `--measure` to the build to get the same figures. `project/cpu240-study.md` says what to compare.

The T-Embed is flashed last: a board that does not boot has to be opened.

<!-- tables:begin (generated by tools/measure-report.py render; do not edit) -->

### Interrupts off: the longest section seen (term I of the worst latency)

Level 1 and above masks the tick and the drivers; level 3 and above masks the whole kernel. Microseconds, to within one sampler period; `where` is the first and last sampled address of the longest run.

| Kernel | Board | Role | Runs | L1 us c0 | where c0 | L1 us c1 | where c1 | L3 us c0 | L3 us c1 |
|---|---|---|---|---|---|---|---|---|---|
| measure | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | bala | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | idle | 0 | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler |
| measure | guition-jc4880p443c | wifi-send | 0 | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler |
| measure | guition-jc4880p443c | wifi-receive | 0 | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler |
| measure | guition-jc4880p443c | usb | 0 | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler |
| measure | guition-jc4880p443c | wifi-usb | 0 | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler |
| measure | guition-jc4880p443c | data-writes | 0 | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler |
| measure | guition-jc4880p443c | display | 0 | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler | n/a: RISC-V, no level-5 sampler |
| measure-cpu240 | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured |

### Timer interrupt to the first instruction of the highest-priority task (microseconds)

| Kernel | Board | Role | Runs | p50 c0 | p99 c0 | p99.9 c0 | max c0 | p50 c1 | p99 c1 | p99.9 c1 | max c1 |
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

### GPIO interrupt to the first instruction of the highest-priority task (microseconds)

Needs a free pin: `dbt flash kernel --measure --measure-gpio N`.

| Kernel | Board | Role | Runs | p50 c0 | p99 c0 | max c0 | p50 c1 | p99 c1 | max c1 |
|---|---|---|---|---|---|---|---|---|---|
| measure | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | bala | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | wifi-usb | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | data-writes | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | display | 0 | not measured | not measured | not measured | not measured | not measured | not measured |

### What an app can use

Idle is the share of wall time in the idle task; usable is the share of a core, in MHz of the cycle counter, that a 1 ms computation at an app's priority obtained (the clock itself when nothing else wanted the core).

| Kernel | Board | Role | Runs | idle % c0 | idle % c1 | usable MHz c0 | usable MHz c1 | CPU MHz |
|---|---|---|---|---|---|---|---|---|
| measure | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | usb | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | wifi-usb | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | data-writes | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | usb | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | wifi-usb | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | data-writes | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | data-writes | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | display | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | m5stack-core | bala | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | idle | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | wifi-receive | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | usb | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | wifi-usb | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | data-writes | 0 | not measured | not measured | not measured | not measured | not measured |
| measure | guition-jc4880p443c | display | 0 | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240 | m5stack-core | display | 0 | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | idle | 0 | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-cardputer | display | 0 | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | idle | 0 | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | lilygo-t-embed-cc1101 | display | 0 | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | idle | 0 | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | wifi-send | 0 | not measured | not measured | not measured | not measured | not measured |
| measure-cpu240dfs | m5stack-core | display | 0 | not measured | not measured | not measured | not measured | not measured |

### Flash writes and erases

Operation and stop times in microseconds; a stop is one window with the caches off and both cores held.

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

### Rows that do not exist

- bala runs on the M5Stack Core only: 3 combination(s), e.g. `measure/guition-jc4880p443c/bala`.
- the ESP32 has no USB controller: 2 combination(s), e.g. `measure/m5stack-core/usb`.
- the ESP32-P4 runs at 360 MHz; the trial is for the ESP32-S3 and ESP32 boards: 16 combination(s), e.g. `measure-cpu240/guition-jc4880p443c/bala`.
- the trial's figures are idle, WiFi send and the redraw: 30 combination(s), e.g. `measure-cpu240/lilygo-t-embed-cc1101/bala`.

<!-- tables:end -->

## Findings

None yet: no board has run the instrument.
