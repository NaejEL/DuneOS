/*
 * osal_mem_* on a chip with one kind of memory: every class of ADR 003 is the same heap, which the
 * platform's linker script gives as [__heap_start, __heap_end).
 */
#include <stdint.h>
#include <string.h>

#include "duneos/osal.h"
#include "multi_heap.h"

extern uint8_t __heap_start[], __heap_end[];

static osal_spinlock_t     s_mux = OSAL_SPINLOCK_INIT;
static multi_heap_handle_t s_heap;

static multi_heap_handle_t lock(void)
{
    osal_critical_enter(&s_mux);
    if (!s_heap) s_heap = multi_heap_register(__heap_start, (size_t)(__heap_end - __heap_start));
    return s_heap;
}

static void *unlock(void *p)
{
    osal_critical_exit(&s_mux);
    return p;
}

void *osal_mem_aligned_alloc(size_t align, size_t size, uint32_t flags)
{
    if (!osal_mem_class_valid(flags)) return NULL;
    return unlock(multi_heap_aligned_alloc(lock(), size, align));
}

void *osal_mem_alloc(size_t size, uint32_t flags)
{
    return osal_mem_aligned_alloc(8, size, flags);
}

void *osal_mem_calloc(size_t n, size_t size, uint32_t flags)
{
    size_t bytes;
    if (__builtin_mul_overflow(n, size, &bytes)) return NULL;
    void *p = osal_mem_alloc(bytes, flags);
    return p ? memset(p, 0, bytes) : NULL;
}

void *osal_mem_realloc(void *ptr, size_t size, uint32_t flags)
{
    if (!osal_mem_class_valid(flags)) return NULL;
    return unlock(multi_heap_realloc(lock(), ptr, size));
}

void osal_mem_free(void *ptr)
{
    if (!ptr) return;
    multi_heap_free(lock(), ptr);
    unlock(NULL);
}

void osal_mem_info(uint32_t flags, osal_mem_info_t *out)
{
    multi_heap_info_t in = { 0 };
    if (osal_mem_class_valid(flags)) {
        multi_heap_get_info(lock(), &in);
        unlock(NULL);
    }
    *out = (osal_mem_info_t){ .total_free = in.total_free_bytes, .total_allocated = in.total_allocated_bytes,
                              .largest_free = in.largest_free_block, .min_free = in.minimum_free_bytes };
}
