#include "duneos/heap_regions.h"

#include <string.h>

#include "duneos/heap_blocks_probe.h"
#include "duneos/klog.h"

#define HEAP_REGIONS_MAX 16

static hal_heap_region_t s_regions[HEAP_REGIONS_MAX];

void duneos_heap_regions_log(const char *label)
{
    size_t n = hal_heap_regions(s_regions, HEAP_REGIONS_MAX);
    if (n > HEAP_REGIONS_MAX) {
        klog_w("duneos/heap", "%s: more than %d regions, the dump is truncated", label,
               HEAP_REGIONS_MAX);
        n = HEAP_REGIONS_MAX;
    }
    for (size_t i = 0; i < n; i++) {
        char line[128];
        if (duneos_heap_region_line(line, sizeof(line), label, (unsigned)i, &s_regions[i]))
            klog_i("duneos/heap", "%s", line);
    }
    if (strcmp(label, "kernel-ready") == 0) duneos_heap_blocks_log(label, true);
    else if (strcmp(label, "boot-set") == 0) duneos_heap_blocks_log(label, false);
}
