/*
 * osal_port_posix.c — the functions a port gives osal_freertos.c besides its two
 * headers, for the host conformance run over FreeRTOS-Kernel's GCC/Posix port: the
 * allocator (every capability class is the libc heap) and the arch HAL's clock.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "duneos/osal.h"

uint64_t duneos_hal_monotonic_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

void *osal_mem_alloc(size_t size, uint32_t flags)
{
    return osal_mem_class_valid(flags) ? malloc(size) : NULL;
}

void *osal_mem_calloc(size_t n, size_t size, uint32_t flags)
{
    return osal_mem_class_valid(flags) ? calloc(n, size) : NULL;
}

void *osal_mem_realloc(void *ptr, size_t size, uint32_t flags)
{
    return osal_mem_class_valid(flags) ? realloc(ptr, size) : NULL;
}

void *osal_mem_aligned_alloc(size_t align, size_t size, uint32_t flags)
{
    return osal_mem_class_valid(flags) ? aligned_alloc(align, (size + align - 1u) / align * align)
                                       : NULL;
}

void osal_mem_free(void *ptr)
{
    free(ptr);
}

void osal_mem_info(uint32_t flags, osal_mem_info_t *out)
{
    (void)flags;
    memset(out, 0, sizeof(*out));
}
