/*
 * libc_shim.c — what the conformance image needs of a C library: the stdio calls of the runner over the image's log, and
 * osal_mem_* over the SRAM the image leaves. A free block is cut from its end, which makes any alignment easy.
 */
#include <stdarg.h>
#include <stdint.h>
#include <string.h>

#include "bare_fmt.h"
#include "dsched_xtensa.h"
#include "duneos/dsched.h"
#include "duneos/osal.h"
#include "image.h"
#include "stdio.h"

FILE shim_stdout = { 1 };
FILE shim_stderr = { 2 };

int vsnprintf(char *out, size_t cap, const char *fmt, va_list ap)
{
    return (int)bare_vformat(out, cap, fmt, ap);
}

int snprintf(char *out, size_t cap, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(out, cap, fmt, ap);
    va_end(ap);
    return n;
}

int fputs(const char *s, FILE *stream)
{
    (void)stream;
    image_print(s);
    return 0;
}

int fprintf(FILE *stream, const char *fmt, ...)
{
    char line[200];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    fputs(line, stream);
    return n;
}

int fflush(FILE *stream)
{
    (void)stream;
    return 0;
}

void exit(int rc)
{
    image_printf("exit %d\r\n", rc);
    dsched_port_panic("exit");
}

typedef struct blk {
    size_t      size;
    size_t      free;
    struct blk *next;
    struct blk *prev;
} blk_t;

#define HDR sizeof(blk_t)
_Static_assert(sizeof(blk_t) == 16u, "data stays aligned to 16 bytes");

extern uint8_t image_heap[], image_heap_end[];
static blk_t *g_first;

/* The heap has its own lock: a task holds it with interrupts masked on its core. */
static volatile uint32_t g_lock;

static uint32_t heap_lock(void)
{
    uint32_t s = dsched_port_irq_off();
    while (__atomic_exchange_n(&g_lock, 1u, __ATOMIC_ACQUIRE) != 0u) {
    }
    return s;
}

static void heap_unlock(uint32_t s)
{
    __atomic_store_n(&g_lock, 0u, __ATOMIC_RELEASE);
    dsched_port_irq_restore(s);
}

static void *alloc_aligned(size_t align, size_t size)
{
    align = align < 16u ? 16u : align;
    size = (size + 15u) & ~(size_t)15u;
    void *out = NULL;
    uint32_t s = heap_lock();
    if (g_first == NULL) {
        g_first = (blk_t *)(void *)image_heap;
        *g_first = (blk_t){ (size_t)(image_heap_end - image_heap) - HDR, 1u, NULL, NULL };
    }
    for (blk_t *b = g_first; b != NULL && out == NULL; b = b->next) {
        uintptr_t data = (uintptr_t)b + HDR;
        if (!b->free || b->size < size) {
            continue;
        }
        uintptr_t p = (data + b->size - size) & ~(uintptr_t)(align - 1u);
        if (p >= data + HDR) {
            blk_t *n = (blk_t *)(p - HDR);
            *n = (blk_t){ data + b->size - p, 0u, b->next, b };
            if (b->next != NULL) {
                b->next->prev = n;
            }
            b->next = n;
            b->size = p - HDR - data;
            out = (void *)p;
        } else if ((data & (align - 1u)) == 0u) {
            b->free = 0u;
            out = (void *)data;
        }
    }
    heap_unlock(s);
    return out;
}

static void merge_next(blk_t *b)
{
    blk_t *n = b->next;
    if (n != NULL && n->free && b->free) {
        b->size += HDR + n->size;
        b->next = n->next;
        if (n->next != NULL) {
            n->next->prev = b;
        }
    }
}

void osal_mem_free(void *ptr)
{
    if (ptr == NULL) {
        return;
    }
    uint32_t s = heap_lock();
    blk_t *b = (blk_t *)((uintptr_t)ptr - HDR);
    b->free = 1u;
    merge_next(b);
    if (b->prev != NULL) {
        merge_next(b->prev);
    }
    heap_unlock(s);
}

void *osal_mem_alloc(size_t size, uint32_t flags)
{
    return osal_mem_class_valid(flags) ? alloc_aligned(16u, size) : NULL;
}

void *osal_mem_aligned_alloc(size_t align, size_t size, uint32_t flags)
{
    return osal_mem_class_valid(flags) ? alloc_aligned(align, size) : NULL;
}

void *osal_mem_calloc(size_t n, size_t size, uint32_t flags)
{
    void *p = osal_mem_alloc(n * size, flags);
    if (p != NULL) {
        memset(p, 0, n * size);
    }
    return p;
}

void *osal_mem_realloc(void *ptr, size_t size, uint32_t flags)
{
    void *p = osal_mem_alloc(size, flags);
    if (p != NULL && ptr != NULL) {
        size_t old = ((blk_t *)((uintptr_t)ptr - HDR))->size;
        memcpy(p, ptr, old < size ? old : size);
        osal_mem_free(ptr);
    }
    return p;
}

void osal_mem_info(uint32_t flags, osal_mem_info_t *out)
{
    (void)flags;
    memset(out, 0, sizeof *out);
}
