#pragma once

/*
 * The plain ESP32's instruction-only RAM: the tail of the IRAM-only region past the kernel's
 * own code (_iram_end up to the D/IRAM alias). The HAL takes it away from the allocator at
 * boot, so no heap_caps request can reach it and the loader's exec pool owns it outright.
 * It accepts 32-bit access only.
 */

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The reserved range, its start aligned to 16 bytes. 0 with *base and *size set, -ENOTSUP on a
 * target that reserves none. */
int hal_exec_ram_range(void **base, size_t *size);

#ifdef __cplusplus
}
#endif
