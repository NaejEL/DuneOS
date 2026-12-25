/* MEASURE-01 report lines. */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "measure_fmt.h"

static int finish(char *buf, size_t n, int w)
{
    if (w < 0 || (size_t)w >= n) {
        if (n) buf[n - 1] = '\0';
        return -1;
    }
    return w;
}

int measure_fmt_us(char *buf, size_t n, uint32_t units)
{
    return finish(buf, n, snprintf(buf, n, "%" PRIu32 ".%02" PRIu32,
                                   units / MEASURE_UNITS_PER_US,
                                   (units % MEASURE_UNITS_PER_US) * 25u));
}

int measure_fmt_begin(char *buf, size_t n, uint32_t run, const char *board, uint32_t cpu_mhz,
                      uint32_t cores, uint32_t uptime_s, uint32_t sampler_period_us,
                      const char *trigger, bool freq_fixed)
{
    return finish(buf, n, snprintf(buf, n,
        "measure: begin run=%" PRIu32 " board=%s cpu_mhz=%" PRIu32 " cores=%" PRIu32
        " uptime_s=%" PRIu32 " sampler_period_us=%" PRIu32 " trigger=%s freq=%s",
        run, board, cpu_mhz, cores, uptime_s, sampler_period_us, trigger,
        freq_fixed ? "fixed" : "dfs"));
}

int measure_fmt_end(char *buf, size_t n, uint32_t lines, uint32_t dropped)
{
    return finish(buf, n, snprintf(buf, n, "measure: end lines=%" PRIu32 " dropped=%" PRIu32,
                                   lines, dropped));
}

int measure_fmt_census_end(char *buf, size_t n, uint32_t lines, uint32_t dropped)
{
    return finish(buf, n, snprintf(buf, n, "measure: census_end lines=%" PRIu32 " dropped=%" PRIu32,
                                   lines, dropped));
}

static int tenths(char *buf, size_t n, uint32_t x10)
{
    return snprintf(buf, n, "%" PRIu32 ".%" PRIu32, x10 / 10u, x10 % 10u);
}

int measure_fmt_clock(char *buf, size_t n, int core, uint32_t expect_mhz, uint32_t cpu_mhz,
                      uint32_t measured_x10, uint32_t window_ms, uint32_t stamp_ns, bool ok,
                      bool freq_fixed)
{
    char m[16];
    tenths(m, sizeof(m), measured_x10);
    return finish(buf, n, snprintf(buf, n,
        "measure: clock core=%d expect_mhz=%" PRIu32 " cpu_mhz=%" PRIu32 " measured_mhz=%s"
        " window_ms=%" PRIu32 " stamp_ns=%" PRIu32 " ok=%d freq=%s",
        core, expect_mhz, cpu_mhz, m, window_ms, stamp_ns, ok ? 1 : 0,
        freq_fixed ? "fixed" : "dfs"));
}

int measure_fmt_timer(char *buf, size_t n, int core, uint32_t period_us, uint64_t fired,
                      uint64_t missed, uint32_t late_events, uint32_t lost, uint32_t skipped,
                      uint32_t entry_floor_units)
{
    char fl[16];
    measure_fmt_us(fl, sizeof(fl), entry_floor_units);
    return finish(buf, n, snprintf(buf, n,
        "measure: timer core=%d period_us=%" PRIu32 " fired=%" PRIu64 " missed=%" PRIu64
        " late_events=%" PRIu32 " lost=%" PRIu32 " skipped=%" PRIu32 " entry_floor_us=%s",
        core, period_us, fired, missed, late_events, lost, skipped, fl));
}

int measure_fmt_gpio(char *buf, size_t n, uint32_t events, uint32_t paired, uint32_t merged,
                     uint32_t lost, uint32_t stamp_ns)
{
    return finish(buf, n, snprintf(buf, n,
        "measure: gpio events=%" PRIu32 " paired=%" PRIu32 " merged=%" PRIu32 " lost=%" PRIu32
        " stamp_ns=%" PRIu32, events, paired, merged, lost, stamp_ns));
}

int measure_fmt_ownisr(char *buf, size_t n, int core, uint32_t sampler_x10, uint32_t timer_x10,
                       uint32_t gpio_x10)
{
    char a[16], b[16], c[16], d[16];
    tenths(a, sizeof(a), sampler_x10);
    tenths(b, sizeof(b), timer_x10);
    tenths(c, sizeof(c), gpio_x10);
    tenths(d, sizeof(d), sampler_x10 + timer_x10 + gpio_x10);
    return finish(buf, n, snprintf(buf, n,
        "measure: ownisr core=%d sampler_pct=%s timer_pct=%s gpio_pct=%s total_pct=%s", core,
        a, b, c, d));
}

int measure_fmt_hist(char *buf, size_t n, const char *name, int core, const measure_hist_t *h)
{
    char p50[16], p99[16], p999[16], mx[16];
    measure_fmt_us(p50, sizeof(p50), measure_hist_percentile(h, 500));
    measure_fmt_us(p99, sizeof(p99), measure_hist_percentile(h, 990));
    measure_fmt_us(p999, sizeof(p999), measure_hist_percentile(h, 999));
    measure_fmt_us(mx, sizeof(mx), h->max);

    char where[16];
    if (core < 0) snprintf(where, sizeof(where), "any");
    else snprintf(where, sizeof(where), "%d", core);

    return finish(buf, n, snprintf(buf, n,
        "measure: hist name=%s core=%s n=%" PRIu32 " p50_us=%s p99_us=%s p999_us=%s max_us=%s",
        name, where, h->n, p50, p99, p999, mx));
}

static uint32_t cycles_to_units(uint32_t cycles, uint32_t mhz)
{
    return measure_units_from_cycles(cycles, mhz);
}

int measure_fmt_irq(char *buf, size_t n, int core, const measure_irq_t *t, uint32_t waited_units,
                    uint32_t period_us)
{
    char p50[16], p99[16], mx[16], gap[16], waited[16];
    measure_fmt_us(waited, sizeof(waited), waited_units);
    measure_fmt_us(p50, sizeof(p50), measure_hist_percentile(&t->lengths, 500));
    measure_fmt_us(p99, sizeof(p99), measure_hist_percentile(&t->lengths, 990));
    measure_fmt_us(mx, sizeof(mx), cycles_to_units(t->top[0].len_cycles, t->mhz));
    measure_fmt_us(gap, sizeof(gap), cycles_to_units(t->gap_max_cycles, t->mhz));

    return finish(buf, n, snprintf(buf, n,
        "measure: irqoff core=%d level=%" PRIu32 " runs=%" PRIu32 " p50_us=%s p99_us=%s max_us=%s"
        " gaps=%" PRIu32 " gap_max_us=%s waited_max_us=%s bound=upper merge_us=%" PRIu32
        " excm_as_l3=1",
        core, t->threshold, t->runs, p50, p99, mx, t->gaps, gap, waited, period_us));
}

int measure_fmt_irq_top(char *buf, size_t n, int core, const measure_irq_t *t, uint32_t rank)
{
    if (rank == 0 || rank > MEASURE_IRQ_TOP) return finish(buf, n, -1);
    const measure_irq_run_t *r = &t->top[rank - 1u];
    char len[16];
    measure_fmt_us(len, sizeof(len), cycles_to_units(r->len_cycles, t->mhz));

    return finish(buf, n, snprintf(buf, n,
        "measure: irqtop core=%d level=%" PRIu32 " rank=%" PRIu32 " len_us=%s samples=%" PRIu32
        " pc_first=0x%08" PRIx32 " pc_last=0x%08" PRIx32,
        core, t->threshold, rank, len, r->samples, r->pc_first, r->pc_last));
}

int measure_fmt_cpu(char *buf, size_t n, int core, uint64_t wall_us, uint64_t idle_us,
                    uint64_t own_us)
{
    uint64_t pct10 = wall_us ? idle_us * 1000u / wall_us : 0;
    if (own_us == MEASURE_NO_OWN)
        return finish(buf, n, snprintf(buf, n,
            "measure: cpu core=%d wall_ms=%" PRIu64 " idle_ms=%" PRIu64 " idle_pct=%" PRIu64 ".%" PRIu64,
            core, wall_us / 1000u, idle_us / 1000u, pct10 / 10u, pct10 % 10u));

    uint64_t floor_us = idle_us > own_us ? idle_us - own_us : 0;
    uint64_t floor10 = wall_us ? floor_us * 1000u / wall_us : 0;
    return finish(buf, n, snprintf(buf, n,
        "measure: cpu core=%d wall_ms=%" PRIu64 " idle_ms=%" PRIu64 " idle_pct=%" PRIu64 ".%" PRIu64
        " own_isr_ms=%" PRIu64 " idle_floor_pct=%" PRIu64 ".%" PRIu64,
        core, wall_us / 1000u, idle_us / 1000u, pct10 / 10u, pct10 % 10u, own_us / 1000u,
        floor10 / 10u, floor10 % 10u));
}

int measure_fmt_work(char *buf, size_t n, int core, uint64_t work_cycles, uint64_t net_cycles,
                     uint64_t own_cycles, uint64_t probes, uint32_t cpu_mhz)
{
    uint64_t pct10 = net_cycles ? work_cycles * 1000u / net_cycles : 0;
    if (pct10 > 1000u) pct10 = 1000u;
    uint64_t mhz10 = pct10 * cpu_mhz / 100u;
    uint64_t mhz = cpu_mhz ? cpu_mhz : 1u;
    return finish(buf, n, snprintf(buf, n,
        "measure: work core=%d probes=%" PRIu64 " probe_ms=%" PRIu64 " own_removed_ms=%" PRIu64
        " usable_mhz=%" PRIu64 ".%" PRIu64 " usable_pct=%" PRIu64 ".%" PRIu64,
        core, probes, net_cycles / mhz / 1000u, own_cycles / mhz / 1000u, mhz10 / 10u, mhz10 % 10u,
        pct10 / 10u, pct10 % 10u));
}

int measure_fmt_flash(char *buf, size_t n, const char *op, uint32_t count, uint32_t bytes_max,
                      uint64_t bytes_total, uint32_t stop_count, uint64_t stop_total_us,
                      uint32_t stops_lost)
{
    if (stop_total_us == MEASURE_NO_OWN)
        return finish(buf, n, snprintf(buf, n,
            "measure: flash op=%s n=%" PRIu32 " bytes_max=%" PRIu32 " bytes_total=%" PRIu64
            " stops=%" PRIu32 " stops_lost=%" PRIu32, op, count, bytes_max, bytes_total, stop_count,
            stops_lost));
    return finish(buf, n, snprintf(buf, n,
        "measure: flash op=%s n=%" PRIu32 " bytes_max=%" PRIu32 " bytes_total=%" PRIu64
        " stops=%" PRIu32 " stop_total_ms=%" PRIu64 " stops_lost=%" PRIu32,
        op, count, bytes_max, bytes_total, stop_count, stop_total_us / 1000u, stops_lost));
}

static void word_of(char *out, size_t n, const char *in)
{
    size_t i = 0;
    for (; in[i] != '\0' && i + 1 < n; i++) {
        char ch = in[i];
        out[i] = (ch == ' ' || ch == '=' || ch == '\t') ? '_' : ch;
    }
    out[i] = '\0';
}

int measure_fmt_task(char *buf, size_t n, const char *name, int core, uint32_t prio, uint32_t cpu_ms,
                     char state)
{
    char clean[32], where[16];
    word_of(clean, sizeof(clean), name);
    if (core < 0) snprintf(where, sizeof(where), "any");
    else snprintf(where, sizeof(where), "%d", core);
    return finish(buf, n, snprintf(buf, n,
        "measure: task name=%s core=%s prio=%" PRIu32 " cpu_ms=%" PRIu32 " state=%c",
        clean, where, prio, cpu_ms, state));
}

int measure_intr_dump_core(const char *dump_line)
{
    int core;
    if (sscanf(dump_line, "CPU %d interrupt status:", &core) == 1) return core;
    return -1;
}

int measure_fmt_intr(char *buf, size_t n, int core, const char *dump_line)
{
    int num, level;
    char type[8];
    if (sscanf(dump_line, " %d %d %7s", &num, &level, type) != 3) return 0;

    const char *src = strstr(dump_line, "Used: ");
    size_t skip = 6;
    if (!src) {
        src = strstr(dump_line, "Shared: ");
        skip = 8;
    }
    if (!src) return 0;
    src += skip;

    char name[48];
    size_t i = 0;
    for (; src[i] != '\0' && src[i] != '\n' && i + 1 < sizeof(name); i++)
        name[i] = (src[i] == ' ') ? ',' : src[i];
    while (i > 0 && name[i - 1] == ',') i--;
    name[i] = '\0';

    return finish(buf, n, snprintf(buf, n,
        "measure: intr core=%d num=%d level=%d type=%s src=%s", core, num, level, type, name));
}
