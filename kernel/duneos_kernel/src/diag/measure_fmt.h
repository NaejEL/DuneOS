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

#include <stddef.h>
#include <stdint.h>

#include "measure_hist.h"
#include "measure_irq.h"

/* Quarter-microsecond units as "12.25". */
int measure_fmt_us(char *buf, size_t n, uint32_t units);

int measure_fmt_begin(char *buf, size_t n, uint32_t run, const char *board, uint32_t cpu_mhz,
                      uint32_t cores, uint32_t uptime_s, uint32_t sampler_period_us);
int measure_fmt_end(char *buf, size_t n);

/* core < 0 prints core=any. */
int measure_fmt_hist(char *buf, size_t n, const char *name, int core, const measure_hist_t *h);

/* waited_units: the longest the level-1 probe timer's interrupt was seen waiting on this core (a
 * direct measurement, unlike a streak of sampled raised levels, which can join separate short sections). */
int measure_fmt_irq(char *buf, size_t n, int core, const measure_irq_t *t, uint32_t waited_units);
int measure_fmt_irq_top(char *buf, size_t n, int core, const measure_irq_t *t, uint32_t rank);

int measure_fmt_cpu(char *buf, size_t n, int core, uint64_t wall_us, uint64_t idle_us);
/* work_cycles: what the probes cost uncontended; probe_us: what they took. Their ratio, in MHz of
 * the cycle counter and as a share of cpu_mhz, is what an app at that priority gets. */
int measure_fmt_work(char *buf, size_t n, int core, uint64_t work_cycles, uint64_t probe_us,
                     uint64_t probes, uint32_t cpu_mhz);

int measure_fmt_flash(char *buf, size_t n, const char *op, uint32_t count, uint32_t bytes_max,
                      uint64_t bytes_total, uint32_t stop_count, uint64_t stop_total_us);

/* One task: `core` < 0 prints core=any. A name with a space or an `=` is rewritten with `_`. */
int measure_fmt_task(char *buf, size_t n, const char *name, int core, uint32_t prio, uint32_t cpu_ms,
                     char state);

/* One line of esp_intr_dump(): when it describes a used or shared interrupt, the `measure: intr`
 * line for it (the return is its length); 0 when the line is anything else; -1 when `n` is short. */
int measure_fmt_intr(char *buf, size_t n, int core, const char *dump_line);

/* The core named by an esp_intr_dump() "CPU <n> interrupt status:" line, or -1. */
int measure_intr_dump_core(const char *dump_line);

#endif
