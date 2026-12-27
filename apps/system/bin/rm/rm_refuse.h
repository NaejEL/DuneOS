#pragma once

#include <stddef.h>
#include <string.h>

/* As rm(1): an operand that ends in `.` or `..`, and the root, are never removed. `path` is the
 * operand made absolute. Text only, so the host suite checks it without removing anything. */
static inline int rm_refuses(const char *arg, const char *path)
{
    size_t n = strlen(arg);
    while (n > 1 && arg[n - 1] == '/') n--;
    const char *base = arg + n;
    while (base > arg && base[-1] != '/') base--;
    n -= (size_t)(base - arg);
    return strcmp(path, "/") == 0 || (n == 1 && base[0] == '.') || (n == 2 && memcmp(base, "..", 2) == 0);
}
