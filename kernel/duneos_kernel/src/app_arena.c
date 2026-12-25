#include "duneos/app_arena.h"

#include "duneos/osal.h"
#include "multi_heap.h"

static multi_heap_handle_t s_heap = NULL;
static osal_spinlock_t     s_mux  = OSAL_SPINLOCK_INIT;

void duneos_arena_init(void *heap)
{
    s_heap = (multi_heap_handle_t)heap;
}

bool duneos_arena_present(void)
{
    return s_heap != NULL;
}

void *duneos_arena_malloc(size_t size)
{
    if (!s_heap) return NULL;
    osal_critical_enter(&s_mux);
    void *p = multi_heap_malloc(s_heap, size);
    osal_critical_exit(&s_mux);
    return p;
}

void *duneos_arena_aligned_alloc(size_t align, size_t size)
{
    if (!s_heap) return NULL;
    osal_critical_enter(&s_mux);
    void *p = multi_heap_aligned_alloc(s_heap, size, align);
    osal_critical_exit(&s_mux);
    return p;
}

void duneos_arena_free(void *ptr)
{
    if (!s_heap || !ptr) return;
    osal_critical_enter(&s_mux);
    multi_heap_free(s_heap, ptr);
    osal_critical_exit(&s_mux);
}

bool duneos_arena_info(size_t *largest, size_t *total)
{
    if (!s_heap) return false;
    multi_heap_info_t a;
    osal_critical_enter(&s_mux);
    multi_heap_get_info(s_heap, &a);
    osal_critical_exit(&s_mux);
    *largest = a.largest_free_block;
    *total   = a.total_free_bytes;
    return true;
}
