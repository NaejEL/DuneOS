/*
 * MEASURE-01: the lines of a measurement report. One record per line, `measure: <type> key=value
 * ...`, values without spaces. tools/measure-report.py parses exactly these; the golden lines in
 * tests/host/measure_golden.h are read by both sides. Pure C, host-tested.
 *
 * Every function returns the length written, or -1 when `n` is too small (the buffer then holds a
 * terminated prefix).
 */
#ifndef DUNEOS_MEASURE_FMT_H
#define DUNEOS_MEASURE_FMT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "measure_hist.h"
#include "measure_irq.h"

/* Quarter-microsecond units as "12.25". */
int measure_fmt_us(char *buf, size_t n, uint32_t units);

/* trigger: "dump" for a report a script asked for, "auto" for the periodic one, which the report tool
 * never takes as a run. freq_fixed 0 marks a kernel whose CPU clock changes: nothing in it that
 * is counted in CPU cycles is reported. */
int measure_fmt_begin(char *buf, size_t n, uint32_t run, const char *board, uint32_t cpu_mhz,
                      uint32_t cores, uint32_t uptime_s, uint32_t sampler_period_us,
                      const char *trigger, bool freq_fixed);
/* lines: every line the report produced before this one; dropped: those the file did not get. */
int measure_fmt_end(char *buf, size_t n, uint32_t lines, uint32_t dropped);
int measure_fmt_census_end(char *buf, size_t n, uint32_t lines, uint32_t dropped);

/* The CPU clock measured against a clock it does not drive. measured_x10 is in tenths of a MHz;
 * stamp_ns is what one read of the latency clock costs, which every latency figure includes. */
int measure_fmt_clock(char *buf, size_t n, int core, uint32_t expect_mhz, uint32_t cpu_mhz,
                      uint32_t measured_x10, uint32_t window_ms, uint32_t stamp_ns, bool ok,
                      bool freq_fixed);

/* The timer probe's schedule: `fired` alarms were served, `missed` slots passed unserved (a late
 * alarm swallows the slots after it), `late_events` alarms swallowed at least one, `lost` pairs
 * overwritten before the task read them, `skipped` taken while a report ran. entry_floor_units is
 * the quickest interrupt entry seen. */
int measure_fmt_timer(char *buf, size_t n, int core, uint32_t period_us, uint64_t fired,
                      uint64_t missed, uint32_t late_events, uint32_t lost, uint32_t skipped,
                      uint32_t entry_floor_units);
int measure_fmt_gpio(char *buf, size_t n, uint32_t events, uint32_t paired, uint32_t merged,
                     uint32_t lost, uint32_t stamp_ns);

/* Shares of a core, tenths of a percent, taken by the instrument's own interrupts. */
int measure_fmt_ownisr(char *buf, size_t n, int core, uint32_t sampler_x10, uint32_t timer_x10,
                       uint32_t gpio_x10);

/* core < 0 prints core=any. */
int measure_fmt_hist(char *buf, size_t n, const char *name, int core, const measure_hist_t *h);

/* waited_units: the longest the level-1 probe timer's interrupt was seen waiting on this core (a
 * direct measurement, unlike a streak of sampled raised levels, which can join separate short sections). */
int measure_fmt_irq(char *buf, size_t n, int core, const measure_irq_t *t, uint32_t waited_units,
                    uint32_t period_us);
int measure_fmt_irq_top(char *buf, size_t n, int core, const measure_irq_t *t, uint32_t rank);

#define MEASURE_NO_OWN UINT64_MAX

/* idle_us is the time in the idle task, which counts every interrupt that hit it, the instrument's
 * (own_us) and the system's. idle_floor takes the instrument's out; MEASURE_NO_OWN omits it. */
int measure_fmt_cpu(char *buf, size_t n, int core, uint64_t wall_us, uint64_t idle_us,
                    uint64_t own_us);
/* work_cycles: what the probes cost uncontended; net_cycles: what they took, less own_cycles taken
 * by the instrument's interrupts. Their ratio, in MHz of the cycle counter and as a share of cpu_mhz,
 * is what an app at that priority gets. */
int measure_fmt_work(char *buf, size_t n, int core, uint64_t work_cycles, uint64_t net_cycles,
                     uint64_t own_cycles, uint64_t probes, uint32_t cpu_mhz);

/* stop_total_us == MEASURE_NO_OWN: the stop time is not counted (the clock changes). */
int measure_fmt_flash(char *buf, size_t n, const char *op, uint32_t count, uint32_t bytes_max,
                      uint64_t bytes_total, uint32_t stop_count, uint64_t stop_total_us,
                      uint32_t stops_lost);

/* One task: `core` < 0 prints core=any. A name with a space or an `=` is rewritten with `_`. */
int measure_fmt_task(char *buf, size_t n, const char *name, int core, uint32_t prio, uint32_t cpu_ms,
                     char state);

/* One line of esp_intr_dump(): when it describes a used or shared interrupt, the `measure: intr`
 * line for it (the return is its length); 0 when the line is anything else; -1 when `n` is short. */
int measure_fmt_intr(char *buf, size_t n, int core, const char *dump_line);

/* The core named by an esp_intr_dump() "CPU <n> interrupt status:" line, or -1. */
int measure_intr_dump_core(const char *dump_line);

#endif
