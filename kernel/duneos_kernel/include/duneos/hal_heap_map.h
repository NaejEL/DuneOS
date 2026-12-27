#pragma once

/*
 * The ESP32-S3's two idle RAM regions (policy in duneos/heap_map.h): the 32 KB bank is the
 * heap's, served first, and the 16 KB half of the data cache is kept out of it for /tmp's
 * chunk pool. Every other chip and cache size has an empty implementation.
 */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* First thing in the boot sequence. Checks both regions and records the outcome for
 * hal_heap_map_report(). */
void hal_heap_map_init(void);

/* The 16 KB pool: 0 with *base and *size set when it exists and passed its checks, -ENOTSUP
 * otherwise. */
int hal_heap_map_pool(void **base, size_t *size);

/* One line about the outcome into buf. Returns 0 when there is nothing to say (no region on this
 * chip), 1 for an info line, -1 for an error line. */
int hal_heap_map_report(char *buf, size_t cap);

#ifdef __cplusplus
}
#endif
