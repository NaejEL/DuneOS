/*
 * libc_shim.c — what the conformance image needs of a C library, over the bare image (SPEC-SCHED-02 AC15): the stdio
 * calls of the runner, strcmp, abort/exit, and the task heap of osal_mem_*. The heap is the SRAM the linker script
 * leaves between the image's data and the kept area: a first-fit list under one spin word, so the two cores allocate
 * in turn. Nothing here is shipped; it is compiled into the conformance image only.
 */
#include <stdarg.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "bare.h"
#include "bare_fmt.h"
#include "duneos/osal.h"
#include "stdio.h"

extern uint8_t __heap_start[];
extern uint8_t __kept_start[];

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
    bare_print(s);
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

int strcmp(const char *a, const char *b)
{
    while (*a != 0 && *a == *b) {
        a++;
        b++;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

void exit(int rc)
{
    bare_printf("exit %d\r\n", rc);
    for (;;) {
    }
}

typedef struct blk {
    size_t      size;
    size_t      free;
    struct blk *next;
    struct blk *prev;
} blk_t;

#define HDR 32u

static blk_t       *g_first;
static _Atomic uint32_t g_lock;

/* Taken with interrupts masked on this core: a task that a higher one on the same core preempts while it holds the
 * lock would otherwise keep the core waiting for it for ever. The mask is per core, so it is the state of the caller
 * that is saved. */
static uint32_t g_saved_mask[2];

static void heap_lock(void)
{
    uint32_t primask;
#ifdef __riscv
    __asm__ volatile("csrrci %0, mstatus, 8" : "=r"(primask) : : "memory");
#else
    __asm__ volatile("mrs %0, primask\n\tcpsid i" : "=r"(primask) : : "memory");
#endif
    while (atomic_exchange_explicit(&g_lock, 1u, memory_order_acquire) != 0u) {
    }
    g_saved_mask[*(volatile uint32_t *)(uintptr_t)0xD0000000u & 1u] = primask;
}

static void heap_unlock(void)
{
    uint32_t primask = g_saved_mask[*(volatile uint32_t *)(uintptr_t)0xD0000000u & 1u];
    atomic_store_explicit(&g_lock, 0u, memory_order_release);
#ifdef __riscv
    __asm__ volatile("csrs mstatus, %0" : : "r"(primask & 8u) : "memory");
#else
    if ((primask & 1u) == 0u) {
        __asm__ volatile("cpsie i" : : : "memory");
    }
#endif
}

static void heap_init(void)
{
    uintptr_t a = ((uintptr_t)__heap_start + 15u) & ~(uintptr_t)15u;
    g_first = (blk_t *)a;
    g_first->size = (size_t)((uintptr_t)__kept_start - a) - HDR;
    g_first->free = 1u;
    g_first->next = NULL;
    g_first->prev = NULL;
}

static void *alloc_aligned(size_t align, size_t size)
{
    if (align < 16u) {
        align = 16u;
    }
    size = (size + 15u) & ~(size_t)15u;
    heap_lock();
    if (g_first == NULL) {
        heap_init();
    }
    for (blk_t *b = g_first; b != NULL; b = b->next) {
        if (!b->free) {
            continue;
        }
        uintptr_t data = (uintptr_t)b + HDR;
        uintptr_t aligned = (data + align - 1u) & ~(uintptr_t)(align - 1u);
        if (aligned != data) {
            while (aligned - data < HDR + 16u) {
                aligned += align;
            }
            uintptr_t nb = aligned - HDR;
            size_t head = (size_t)(nb - (uintptr_t)b);
            if (b->size + HDR < head + HDR + size) {
                continue;
            }
            blk_t *n = (blk_t *)nb;
            n->size = b->size - (head);
            n->free = 1u;
            n->next = b->next;
            n->prev = b;
            if (b->next != NULL) {
                b->next->prev = n;
            }
            b->next = n;
            b->size = head - HDR;
            b = n;
        }
        if (b->size < size) {
            continue;
        }
        if (b->size >= size + HDR + 16u) {
            blk_t *r = (blk_t *)((uintptr_t)b + HDR + size);
            r->size = b->size - size - HDR;
            r->free = 1u;
            r->next = b->next;
            r->prev = b;
            if (b->next != NULL) {
                b->next->prev = r;
            }
            b->next = r;
            b->size = size;
        }
        b->free = 0u;
        heap_unlock();
        return (void *)((uintptr_t)b + HDR);
    }
    heap_unlock();
    return NULL;
}

void osal_mem_free(void *ptr)
{
    if (ptr == NULL) {
        return;
    }
    heap_lock();
    blk_t *b = (blk_t *)((uintptr_t)ptr - HDR);
    b->free = 1u;
    if (b->next != NULL && b->next->free) {
        b->size += HDR + b->next->size;
        b->next = b->next->next;
        if (b->next != NULL) {
            b->next->prev = b;
        }
    }
    if (b->prev != NULL && b->prev->free) {
        b->prev->size += HDR + b->size;
        b->prev->next = b->next;
        if (b->next != NULL) {
            b->next->prev = b->prev;
        }
    }
    heap_unlock();
}

void *osal_mem_alloc(size_t size, uint32_t flags)
{
    return osal_mem_class_valid(flags) ? alloc_aligned(16u, size) : NULL;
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
        blk_t *b = (blk_t *)((uintptr_t)ptr - HDR);
        memcpy(p, ptr, b->size < size ? b->size : size);
        osal_mem_free(ptr);
    }
    return p;
}

void *osal_mem_aligned_alloc(size_t align, size_t size, uint32_t flags)
{
    return osal_mem_class_valid(flags) ? alloc_aligned(align, size) : NULL;
}

void osal_mem_info(uint32_t flags, osal_mem_info_t *out)
{
    (void)flags;
    memset(out, 0, sizeof(*out));
}
