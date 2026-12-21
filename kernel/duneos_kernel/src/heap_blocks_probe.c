#include "duneos/heap_blocks_probe.h"

#include "duneos/hal_heap.h"
#include "duneos/heap_blocks.h"
#include "duneos/klog.h"

#define TAG "duneos/heap"
#define CALLER_LOG_MIN_BYTES 1000u
#define DELTAS_LOGGED 12

static heap_snapshot_t s_base;
static heap_snapshot_t s_now;
static bool            s_tracing;
static bool            s_have_base;

static void on_block(void *ctx, const hal_heap_live_t *b)
{
    heap_snapshot_add(ctx, b->caller, b->parent, b->size);
}

static void take(heap_snapshot_t *into)
{
    heap_snapshot_clear(into);
    if (hal_heap_trace_each(on_block, into))
        klog_w(TAG, "heap trace overflowed: the snapshot is short");
}

void duneos_heap_blocks_start(void)
{
    int rc = hal_heap_trace_start();
    if (rc != 0) klog_w(TAG, "heap trace not started (%d)", rc);
    s_tracing = rc == 0;
}

/* Before app_main: the trace then sees every allocation the boot makes. */
__attribute__((constructor)) static void heap_blocks_autostart(void)
{
    duneos_heap_blocks_start();
}

void duneos_heap_blocks_log(const char *label, bool baseline)
{
    if (!s_tracing) return;
    char line[112];
    heap_snapshot_t *snap = baseline ? &s_base : &s_now;
    take(snap);
    s_have_base = s_have_base || baseline;

    for (size_t i = 0; i < snap->n; i++)
        if (snap->row[i].bytes >= CALLER_LOG_MIN_BYTES &&
            heap_snapshot_row_line(line, sizeof(line), label, &snap->row[i]))
            klog_i(TAG, "%s", line);
    if (heap_snapshot_small_line(line, sizeof(line), label, snap, CALLER_LOG_MIN_BYTES))
        klog_i(TAG, "%s", line);
    if (baseline || !s_have_base) return;

    heap_delta_t d[DELTAS_LOGGED];
    size_t n = heap_snapshot_diff(&s_base, &s_now, d, DELTAS_LOGGED);
    for (size_t i = 0; i < n; i++)
        if (heap_delta_line(line, sizeof(line), label, &d[i])) klog_i(TAG, "%s", line);
}
