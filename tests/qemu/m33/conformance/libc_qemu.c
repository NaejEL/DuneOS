/*
 * libc_qemu.c — what the conformance image needs of a C library and of the memory (SPEC-SCHED-02 AC14): newlib's
 * system calls over semihosting, the constructors that register the suite's tests, and osal_mem_* on a first-fit heap
 * of the RAM that is left after the stacks. The heap is guarded by one spin word, so the two cores allocate in turn.
 */
#include <errno.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>

#include "duneos/osal.h"
#include "semihost.h"

extern uint8_t __heap_start[], __heap_end[];
extern void (*__init_array_start[])(void);
extern void (*__init_array_end[])(void);

void qemu_libc_init(void)
{
    for (void (**f)(void) = __init_array_start; f < __init_array_end; f++) {
        (*f)();
    }
}

void _init(void) {}
void _fini(void) {}

int _write(int fd, const char *buf, int len)
{
    (void)fd;
    char chunk[96];
    int done = 0;
    while (done < len) {
        int n = len - done > (int)sizeof chunk - 1 ? (int)sizeof chunk - 1 : len - done;
        memcpy(chunk, buf + done, (size_t)n);
        chunk[n] = 0;
        sh_puts(chunk);
        done += n;
    }
    return len;
}

int _read(int fd, char *buf, int len) { (void)fd; (void)buf; (void)len; return 0; }
int _close(int fd) { (void)fd; return -1; }
int _fstat(int fd, struct stat *st) { (void)fd; st->st_mode = S_IFCHR; return 0; }
int _isatty(int fd) { (void)fd; return 1; }
int _lseek(int fd, int off, int whence) { (void)fd; (void)off; (void)whence; return 0; }
int _getpid(void) { return 1; }
int _kill(int pid, int sig) { (void)pid; (void)sig; errno = EINVAL; return -1; }
void _exit(int rc) { sh_exit(rc); }

/* newlib's own malloc, used by stdio buffers only. */
static uint8_t g_sbrk_area[16384] __attribute__((aligned(16)));
static uint8_t *g_brk;
void *_sbrk(int incr)
{
    if (g_brk == NULL) {
        g_brk = g_sbrk_area;
    }
    uint8_t *old = g_brk;
    if (g_brk + incr > g_sbrk_area + sizeof g_sbrk_area) {
        errno = ENOMEM;
        return (void *)-1;
    }
    g_brk += incr;
    return old;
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

static void heap_lock(void)
{
    while (atomic_exchange_explicit(&g_lock, 1u, memory_order_acquire) != 0u) {
    }
}

static void heap_unlock(void)
{
    atomic_store_explicit(&g_lock, 0u, memory_order_release);
}

static void heap_init(void)
{
    uintptr_t a = ((uintptr_t)__heap_start + 15u) & ~(uintptr_t)15u;
    g_first = (blk_t *)a;
    g_first->size = (size_t)((uintptr_t)__heap_end - a) - HDR;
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
