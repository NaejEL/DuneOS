/*
 * libdune — 64-bit string-to-integer conversions (POSIX-02).
 *
 * The toolchain's strtoll reads errno through a TLS variable the loader cannot
 * relocate, so it cannot be linked in as it is. This one reports errno through
 * __errno() like every other call in the app. strtol/strtoul stay kernel
 * exports; atol rides on strtol.
 */

#include <errno.h>
#include <limits.h>
#include <stdlib.h>

static int digit_of(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    return 99;
}

static unsigned long long convert(const char *s, char **end, int base,
                                  int *neg, int *overflow)
{
    const char *p = s;
    *neg = 0;
    *overflow = 0;
    if (end) *end = (char *)s;
    if (base != 0 && (base < 2 || base > 36)) {
        errno = EINVAL;
        return 0;
    }
    while (*p == ' ' || (*p >= '\t' && *p <= '\r')) p++;
    if (*p == '-' || *p == '+') *neg = (*p++ == '-');
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] | 0x20) == 'x'
        && digit_of(p[2]) < 16) {
        p += 2;
        base = 16;
    } else if (base == 0) {
        base = (p[0] == '0') ? 8 : 10;
    }

    unsigned long long limit = ULLONG_MAX / (unsigned)base;
    unsigned long long acc = 0;
    int any = 0;
    for (;; p++) {
        int d = digit_of((unsigned char)*p);
        if (d >= base) break;
        any = 1;
        if (acc > limit || (acc == limit && (unsigned)d > ULLONG_MAX % (unsigned)base))
            *overflow = 1;
        else
            acc = acc * (unsigned)base + (unsigned)d;
    }
    if (any && end) *end = (char *)p;
    return any ? acc : 0;
}

unsigned long long strtoull(const char *s, char **end, int base)
{
    int neg, ovf;
    unsigned long long v = convert(s, end, base, &neg, &ovf);
    if (ovf) {
        errno = ERANGE;
        return ULLONG_MAX;
    }
    return neg ? 0ULL - v : v;
}

long long strtoll(const char *s, char **end, int base)
{
    int neg, ovf;
    unsigned long long v = convert(s, end, base, &neg, &ovf);
    if (ovf || (!neg && v > (unsigned long long)LLONG_MAX)
        || (neg && v > (unsigned long long)LLONG_MAX + 1ULL)) {
        errno = ERANGE;
        return neg ? LLONG_MIN : LLONG_MAX;
    }
    return neg ? (long long)(0ULL - v) : (long long)v;
}

long long atoll(const char *s)
{
    return strtoll(s, NULL, 10);
}

long atol(const char *s)
{
    return strtol(s, NULL, 10);
}
