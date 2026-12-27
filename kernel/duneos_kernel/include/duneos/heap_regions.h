#pragma once

/*
 * Calibration build only (DUNEOS_NET_RAM_PROBE): one klog line per heap region at a named
 * point of the boot, so the idle RAM of a board is itemised region by region
 * (project/net-ram-ledger.md). A shipped image has neither the lines nor this code.
 */

#include <stddef.h>

#include "duneos/hal_heap.h"

/* "heap <label> region <idx> start=0x<S> size=<B> free=<F> largest=<L> caps=0x<C>
 * table=<T> idf_table=<I> idf_rounding=<R>"; the length written, or 0 when it does not fit. */
size_t duneos_heap_region_line(char *out, size_t cap, const char *label, unsigned idx,
                               const hal_heap_region_t *r);

/* Log every region under `label`. */
void duneos_heap_regions_log(const char *label);
