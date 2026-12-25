/*
 * dsched_posix_guard.c — the PC port preempts a task with a signal, and libc is not async-signal-safe: a
 * task stopped inside malloc() holds the arena lock, and the next task of that core that allocates waits
 * for it forever, because the stopped one runs again only when that task gives up the core. The same goes
 * for stdio. Programs link with the --wrap list DSCHED_POSIX_WRAPS of posix.mk: each wrapped call masks
 * the core's interrupts, so a preemption waits until it returns.
 */
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>

#include "duneos/dsched.h"

void *__real_malloc(size_t size);
void *__real_calloc(size_t n, size_t size);
void *__real_realloc(void *ptr, size_t size);
void *__real_aligned_alloc(size_t align, size_t size);
void __real_free(void *ptr);
int __real_vprintf(const char *fmt, va_list ap);
int __real_vfprintf(FILE *f, const char *fmt, va_list ap);
int __real_puts(const char *s);
int __real_putchar(int c);
int __real_fputs(const char *s, FILE *f);
int __real_fputc(int c, FILE *f);
size_t __real_fwrite(const void *p, size_t sz, size_t n, FILE *f);
int __real_fflush(FILE *f);

#define GUARDED(call)                          \
    dsched_irq_t guard_state = dsched_port_irq_off(); \
    call;                                      \
    dsched_port_irq_restore(guard_state)

void *__wrap_malloc(size_t size)
{
    void *p;
    GUARDED(p = __real_malloc(size));
    return p;
}

void *__wrap_calloc(size_t n, size_t size)
{
    void *p;
    GUARDED(p = __real_calloc(n, size));
    return p;
}

void *__wrap_realloc(void *ptr, size_t size)
{
    void *p;
    GUARDED(p = __real_realloc(ptr, size));
    return p;
}

void *__wrap_aligned_alloc(size_t align, size_t size)
{
    void *p;
    GUARDED(p = __real_aligned_alloc(align, size));
    return p;
}

void __wrap_free(void *ptr)
{
    GUARDED(__real_free(ptr));
}

int __wrap_vprintf(const char *fmt, va_list ap)
{
    int r;
    GUARDED(r = __real_vprintf(fmt, ap));
    return r;
}

int __wrap_vfprintf(FILE *f, const char *fmt, va_list ap)
{
    int r;
    GUARDED(r = __real_vfprintf(f, fmt, ap));
    return r;
}

int __wrap_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = __wrap_vprintf(fmt, ap);
    va_end(ap);
    return r;
}

int __wrap_fprintf(FILE *f, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = __wrap_vfprintf(f, fmt, ap);
    va_end(ap);
    return r;
}

int __wrap_puts(const char *s)
{
    int r;
    GUARDED(r = __real_puts(s));
    return r;
}

int __wrap_putchar(int c)
{
    int r;
    GUARDED(r = __real_putchar(c));
    return r;
}

int __wrap_fputs(const char *s, FILE *f)
{
    int r;
    GUARDED(r = __real_fputs(s, f));
    return r;
}

int __wrap_fputc(int c, FILE *f)
{
    int r;
    GUARDED(r = __real_fputc(c, f));
    return r;
}

size_t __wrap_fwrite(const void *p, size_t sz, size_t n, FILE *f)
{
    size_t r;
    GUARDED(r = __real_fwrite(p, sz, n, f));
    return r;
}

int __wrap_fflush(FILE *f)
{
    int r;
    GUARDED(r = __real_fflush(f));
    return r;
}
