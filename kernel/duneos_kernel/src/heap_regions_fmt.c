#include "duneos/heap_regions.h"

#include <stdio.h>

size_t duneos_heap_region_line(char *out, size_t cap, const char *label, unsigned idx,
                               const hal_heap_region_t *r)
{
    int n = snprintf(out, cap, "heap %s region %u start=0x%08lx size=%lu free=%lu largest=%lu caps=0x%08lx",
                     label, idx, (unsigned long)r->start, (unsigned long)r->size,
                     (unsigned long)r->free, (unsigned long)r->largest, (unsigned long)r->caps);
    return (n > 0 && (size_t)n < cap) ? (size_t)n : 0;
}
