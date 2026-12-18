/* newlib and PicoLibc ship strlcpy; glibc does not. Force-included into the host build. */
#ifndef HOST_STUB_STRLCPY_COMPAT_H
#define HOST_STUB_STRLCPY_COMPAT_H

#include <stddef.h>
#include <string.h>

static inline size_t strlcpy(char *dst, const char *src, size_t size)
{
    size_t n = strlen(src);
    if (size) {
        size_t c = n >= size ? size - 1 : n;
        memcpy(dst, src, c);
        dst[c] = '\0';
    }
    return n;
}

#endif
