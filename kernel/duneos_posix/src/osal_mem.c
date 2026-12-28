/*
 * osal_mem_* on lib/heap, for a chip whose memory is all alike: every class of ADR 003 may have any piece of it. The
 * pieces are the platform's (duneos_posix_heap_start), and so is their lock, which works before the scheduler does.
 */
#include <stdint.h>
#include <string.h>

#include "duneos/dheap_regions.h"
#include "duneos/dheap_report.h"
#include "duneos/osal.h"

static void refused(const char *what, const void *p, const char *why, const void *caller)
{
    static uint32_t s_times;
    uint32_t n = __atomic_add_fetch(&s_times, 1, __ATOMIC_RELAXED);
    if (n & (n - 1u)) return;                    /* the 1st, 2nd, 4th, 8th... */
    osal_panic_print("heap: %s(%p) refused: %s, called from %p (%u so far)\n", what, p, why, caller, (unsigned)n);
}

static const char *reason(dheap_error_t why)
{
    return why == DHEAP_FREED_TWICE ? "freed already" : why == DHEAP_OVERRUN ? "written past its end" : "not a block";
}

/* An app's pool or the arena (multi_heap_dheap.c). */
void dheap_refused(const char *what, const void *p, dheap_error_t why)
{
    refused(what, p, reason(why), NULL);
}

static bool may(const char *what, const void *p, const void *caller)
{
    if (!osal_in_isr()) return true;
    refused(what, p, "from an interrupt", caller);
    return false;
}

static void *serve(size_t align, size_t size, uint32_t flags, const void *caller)
{
    if (!osal_mem_class_valid(flags) || !may("alloc", (void *)size, caller)) return NULL;
    if (!align || (align & (align - 1u))) return NULL;
    return dheap_regions_alloc(size, align, DHEAP_DEFAULT);
}

void *osal_mem_aligned_alloc(size_t align, size_t size, uint32_t flags)
{
    return serve(align, size, flags, __builtin_return_address(0));
}

void *osal_mem_alloc(size_t size, uint32_t flags)
{
    return serve(1, size, flags, __builtin_return_address(0));
}

void *osal_mem_calloc(size_t n, size_t size, uint32_t flags)
{
    size_t bytes;
    if (__builtin_mul_overflow(n, size, &bytes)) return NULL;
    void *p = serve(1, bytes, flags, __builtin_return_address(0));
    return p ? memset(p, 0, bytes) : NULL;
}

void osal_mem_free(void *ptr)
{
    if (!ptr || !may("free", ptr, __builtin_return_address(0))) return;
    dheap_error_t bad = dheap_regions_free(ptr);
    if (bad) refused("free", ptr, reason(bad), __builtin_return_address(0));
}

void *osal_mem_realloc(void *ptr, size_t size, uint32_t flags)
{
    const void *caller = __builtin_return_address(0);
    if (!ptr) return serve(1, size, flags, caller);
    if (!size) {
        osal_mem_free(ptr);
        return NULL;
    }
    if (!osal_mem_class_valid(flags) || !may("realloc", ptr, caller)) return NULL;
    dheap_error_t bad;
    void *p = dheap_regions_realloc(ptr, size, 1, DHEAP_DEFAULT, &bad);
    if (bad) refused("realloc", ptr, reason(bad), caller);
    return p;
}

void osal_mem_info(uint32_t flags, osal_mem_info_t *out)
{
    dheap_info_t in = { 0 };
    if (osal_mem_class_valid(flags)) dheap_regions_info(DHEAP_DEFAULT, &in);
    *out = (osal_mem_info_t){ .total_free = in.free, .total_allocated = in.total - in.free,
                              .largest_free = in.largest, .min_free = in.min_free };
}
