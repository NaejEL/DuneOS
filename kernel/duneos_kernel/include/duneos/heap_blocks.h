#pragma once

/*
 * Calibration build only (DUNEOS_NET_RAM_PROBE): the live heap blocks, summed by the code address
 * that allocated them, and the difference between two such snapshots. It names the owner of a
 * residue: a snapshot at the boot is the baseline and the one taken when a service is reaped is
 * diffed against it. A shipped image has neither this code nor the allocator's tracing.
 */

#include <stddef.h>
#include <stdint.h>

#define HEAP_BLOCKS_CALLERS 40

typedef struct {
    uintptr_t caller;   /* the allocating call site */
    uintptr_t parent;   /* its own caller, 0 when unknown */
    uint32_t  count;
    uint32_t  bytes;
} heap_caller_t;

typedef struct {
    heap_caller_t row[HEAP_BLOCKS_CALLERS];
    size_t        n;
    uint32_t      other_count;   /* blocks whose caller no longer fits in `row` */
    uint32_t      other_bytes;
} heap_snapshot_t;

typedef struct {
    uintptr_t caller;
    uintptr_t parent;
    int32_t   dcount;
    int32_t   dbytes;
} heap_delta_t;

void heap_snapshot_clear(heap_snapshot_t *s);
void heap_snapshot_add(heap_snapshot_t *s, uintptr_t caller, uintptr_t parent, size_t size);

/* The callers whose total changed from `base` to `now`, biggest change first, at most `max`.
 * Blocks in the overflow row of either snapshot are not compared. Returns how many were written. */
size_t heap_snapshot_diff(const heap_snapshot_t *base, const heap_snapshot_t *now,
                          heap_delta_t *out, size_t max);

/* "heap blocks <label> caller=0x<C> parent=0x<P> count=<n> bytes=<b>" and
 * "heap delta <label> caller=0x<C> parent=0x<P> dcount=<+n> dbytes=<+b>"; the length written, or 0
 * when it does not fit. */
size_t heap_snapshot_row_line(char *out, size_t cap, const char *label, const heap_caller_t *r);

/* "heap small <label> callers=<n> count=<c> bytes=<b>": what the rows under `min_bytes` and the
 * overflow row hold in all, the callers a log that lists only the big ones leaves out. */
size_t heap_snapshot_small_line(char *out, size_t cap, const char *label, const heap_snapshot_t *s,
                                uint32_t min_bytes);
size_t heap_delta_line(char *out, size_t cap, const char *label, const heap_delta_t *d);
