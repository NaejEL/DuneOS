#include "duneos/heap_blocks.h"

#include <stdio.h>

void heap_snapshot_clear(heap_snapshot_t *s)
{
    s->n = 0;
    s->other_count = 0;
    s->other_bytes = 0;
}

void heap_snapshot_add(heap_snapshot_t *s, uintptr_t caller, uintptr_t parent, size_t size)
{
    for (size_t i = 0; i < s->n; i++) {
        if (s->row[i].caller == caller) {
            s->row[i].count++;
            s->row[i].bytes += (uint32_t)size;
            return;
        }
    }
    if (s->n == HEAP_BLOCKS_CALLERS) {
        s->other_count++;
        s->other_bytes += (uint32_t)size;
        return;
    }
    s->row[s->n++] = (heap_caller_t){ caller, parent, 1u, (uint32_t)size };
}

static const heap_caller_t *find(const heap_snapshot_t *s, uintptr_t caller)
{
    for (size_t i = 0; i < s->n; i++)
        if (s->row[i].caller == caller) return &s->row[i];
    return NULL;
}

static int32_t magnitude(int32_t v)
{
    return v < 0 ? -v : v;
}

static void insert(heap_delta_t *out, size_t *n, size_t max, heap_delta_t d)
{
    if (d.dbytes == 0 && d.dcount == 0) return;
    size_t at = *n;
    while (at > 0 && magnitude(out[at - 1].dbytes) < magnitude(d.dbytes)) at--;
    if (at >= max) return;
    size_t last = *n < max ? *n : max - 1;
    for (size_t i = last; i > at; i--) out[i] = out[i - 1];
    out[at] = d;
    if (*n < max) (*n)++;
}

size_t heap_snapshot_diff(const heap_snapshot_t *base, const heap_snapshot_t *now,
                          heap_delta_t *out, size_t max)
{
    size_t n = 0;
    if (max == 0) return 0;
    for (size_t i = 0; i < now->n; i++) {
        const heap_caller_t *b = find(base, now->row[i].caller);
        heap_delta_t d = { now->row[i].caller, now->row[i].parent,
                           (int32_t)now->row[i].count - (b ? (int32_t)b->count : 0),
                           (int32_t)now->row[i].bytes - (b ? (int32_t)b->bytes : 0) };
        insert(out, &n, max, d);
    }
    for (size_t i = 0; i < base->n; i++) {
        if (find(now, base->row[i].caller)) continue;
        heap_delta_t d = { base->row[i].caller, base->row[i].parent,
                           -(int32_t)base->row[i].count, -(int32_t)base->row[i].bytes };
        insert(out, &n, max, d);
    }
    return n;
}

size_t heap_snapshot_row_line(char *out, size_t cap, const char *label, const heap_caller_t *r)
{
    int n = snprintf(out, cap, "heap blocks %s caller=0x%x parent=0x%x count=%u bytes=%u", label,
                     (unsigned)r->caller, (unsigned)r->parent, (unsigned)r->count,
                     (unsigned)r->bytes);
    return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}

size_t heap_snapshot_small_line(char *out, size_t cap, const char *label, const heap_snapshot_t *s,
                                uint32_t min_bytes)
{
    uint32_t callers = 0, count = s->other_count, bytes = s->other_bytes;
    for (size_t i = 0; i < s->n; i++) {
        if (s->row[i].bytes >= min_bytes) continue;
        callers++;
        count += s->row[i].count;
        bytes += s->row[i].bytes;
    }
    int n = snprintf(out, cap, "heap small %s callers=%u count=%u bytes=%u", label, (unsigned)callers,
                     (unsigned)count, (unsigned)bytes);
    return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}

size_t heap_delta_line(char *out, size_t cap, const char *label, const heap_delta_t *d)
{
    int n = snprintf(out, cap, "heap delta %s caller=0x%x parent=0x%x dcount=%+d dbytes=%+d", label,
                     (unsigned)d->caller, (unsigned)d->parent, (int)d->dcount, (int)d->dbytes);
    return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}
