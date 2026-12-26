#include <stddef.h>
#include <stdint.h>

#include "bare.h"
#include "bare_internal.h"

/* The few libc functions the compiler and TinyUSB call. Freestanding: no libc is linked. */
void *memcpy(void *dst, const void *src, size_t n)
{
    uint8_t *d = dst;
    const uint8_t *s = src;
    while (n--)
        *d++ = *s++;
    return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
    uint8_t *d = dst;
    const uint8_t *s = src;
    if (d < s) {
        while (n--)
            *d++ = *s++;
    } else {
        d += n;
        s += n;
        while (n--)
            *--d = *--s;
    }
    return dst;
}

void *memset(void *dst, int c, size_t n)
{
    uint8_t *d = dst;
    while (n--)
        *d++ = (uint8_t)c;
    return dst;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const uint8_t *x = a;
    const uint8_t *y = b;
    for (; n; n--, x++, y++)
        if (*x != *y)
            return *x - *y;
    return 0;
}

size_t strlen(const char *s)
{
    size_t n = 0;
    while (s[n])
        n++;
    return n;
}

static void panic_with(const char *text)
{
    bare_report_t r = { .kind = BARE_REPORT_PANIC };
    for (unsigned i = 0; i + 1 < sizeof r.note && text[i]; i++)
        r.note[i] = text[i];
    bare_report_store(&r);
    bare_reboot_to_reporter();
}

void panic(const char *fmt, ...)
{
    panic_with(fmt ? fmt : "panic");
}

void __assert_func(const char *file, int line, const char *func, const char *expr)
{
    (void)file;
    (void)line;
    (void)func;
    panic_with(expr ? expr : "assert");
}
