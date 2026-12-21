#pragma once

#include <stdbool.h>

/*
 * Calibration build only (DUNEOS_NET_RAM_PROBE, CONFIG_DUNEOS_HEAP_REGION_DUMP): the live heap
 * blocks by allocating caller, through klog. `start` begins the allocator's tracing, the earliest
 * point of the boot; `log` with `baseline` keeps the snapshot every later one is diffed against and
 * logs the callers holding 1000 B or more; without it, it logs those callers and the biggest
 * changes against the baseline. The addresses are code addresses of the kernel image: resolve
 * them with addr2line against the build's elf.
 */
void duneos_heap_blocks_start(void);
void duneos_heap_blocks_log(const char *label, bool baseline);
