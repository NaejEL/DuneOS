#include "bare_fmt.h"

#include <stdint.h>

typedef struct { char *out; size_t cap; size_t len; } sink_t;

static void put(sink_t *s, char c)
{
    if (s->len + 1 < s->cap)
        s->out[s->len] = c;
    s->len++;
}

static void put_number(sink_t *s, uint64_t v, unsigned base, int neg, int zero, unsigned width)
{
    char digits[24];
    unsigned n = 0;
    do {
        unsigned d = (unsigned)(v % base);
        digits[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
        v /= base;
    } while (v != 0);
    unsigned total = n + (neg ? 1u : 0u);
    if (neg && zero)
        put(s, '-');
    for (; total < width; total++)
        put(s, zero ? '0' : ' ');
    if (neg && !zero)
        put(s, '-');
    while (n)
        put(s, digits[--n]);
}

size_t bare_vformat(char *out, size_t cap, const char *fmt, va_list ap)
{
    sink_t s = { out, cap, 0 };
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            put(&s, *fmt);
            continue;
        }
        fmt++;
        int zero = 0;
        unsigned width = 0;
        unsigned longs = 0;
        if (*fmt == '0') {
            zero = 1;
            fmt++;
        }
        while (*fmt >= '0' && *fmt <= '9')
            width = width * 10 + (unsigned)(*fmt++ - '0');
        while (*fmt == 'l') {
            longs++;
            fmt++;
        }
        switch (*fmt) {
        case 'c':
            put(&s, (char)va_arg(ap, int));
            break;
        case 's': {
            const char *str = va_arg(ap, const char *);
            if (!str)
                str = "(null)";
            size_t n = 0;
            while (str[n])
                n++;
            for (; n < width; n++)
                put(&s, ' ');
            while (*str)
                put(&s, *str++);
            break;
        }
        case 'd': {
            int64_t v = longs >= 2 ? va_arg(ap, long long) : (int64_t)va_arg(ap, int);
            put_number(&s, v < 0 ? (uint64_t)(-v) : (uint64_t)v, 10, v < 0, zero, width);
            break;
        }
        case 'u':
        case 'x':
        case 'p': {
            uint64_t v = longs >= 2 ? (uint64_t)va_arg(ap, unsigned long long)
                                    : (uint64_t)va_arg(ap, unsigned);
            if (*fmt == 'p') {
                put(&s, '0');
                put(&s, 'x');
                put_number(&s, v, 16, 0, 1, 8);
            } else {
                put_number(&s, v, *fmt == 'u' ? 10 : 16, 0, zero, width);
            }
            break;
        }
        case '%':
            put(&s, '%');
            break;
        case '\0':
            fmt--;
            break;
        default:
            put(&s, '%');
            put(&s, *fmt);
            break;
        }
    }
    if (cap)
        out[s.len < cap ? s.len : cap - 1] = '\0';
    return s.len;
}
