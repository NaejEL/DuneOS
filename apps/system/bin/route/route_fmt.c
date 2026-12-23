#include "route_fmt.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define FIELDS 8

static size_t put(char *out, size_t cap, size_t at, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));

static size_t put(char *out, size_t cap, size_t at, const char *fmt, ...)
{
    if (at >= cap) return at;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(out + at, cap - at, fmt, ap);
    va_end(ap);
    if (n < 0) return at;
    size_t end = at + (size_t)n;
    return end < cap ? end : cap - 1;
}

static uint32_t number(const char *s, unsigned base)
{
    uint32_t v = 0;
    for (; *s; s++) {
        unsigned d = *s >= '0' && *s <= '9' ? (unsigned)(*s - '0')
                   : *s >= 'A' && *s <= 'F' ? (unsigned)(*s - 'A' + 10)
                   : *s >= 'a' && *s <= 'f' ? (unsigned)(*s - 'a' + 10) : 99u;
        if (d >= base) break;
        v = v * base + d;
    }
    return v;
}

/* The file prints an address as the little-endian hex of the network-order word, so the
 * first octet is the low byte. */
static void dotted(char buf[16], uint32_t a)
{
    snprintf(buf, 16, "%u.%u.%u.%u", (unsigned)(a & 0xff), (unsigned)((a >> 8) & 0xff),
             (unsigned)((a >> 16) & 0xff), (unsigned)((a >> 24) & 0xff));
}

/* One row into its first FIELDS whitespace-separated fields; *p ends on the newline. */
static int fields(const char **p, char f[FIELDS][20])
{
    int n = 0;
    const char *s = *p;
    while (*s && *s != '\n') {
        while (*s == ' ' || *s == '\t') s++;
        size_t len = 0;
        while (s[len] && s[len] != ' ' && s[len] != '\t' && s[len] != '\n') len++;
        if (len == 0) break;
        if (n < FIELDS) {
            size_t c = len < 19 ? len : 19;
            memcpy(f[n], s, c);
            f[n][c] = '\0';
            n++;
        }
        s += len;
    }
    while (*s && *s != '\n') s++;
    *p = s;
    return n;
}

size_t route_format_table(const char *text, char *out, size_t cap)
{
    if (cap == 0) return 0;
    out[0] = '\0';
    size_t at = put(out, cap, 0, "Kernel IP routing table\r\n");
    at = put(out, cap, at, "Destination     Gateway         Genmask         Flags Metric Ref    Use Iface\r\n");

    const char *p = text;
    char f[FIELDS][20];
    fields(&p, f);                                 /* the file's own header */
    while (*p == '\n') {
        p++;
        if (fields(&p, f) < FIELDS) continue;
        uint32_t flags = number(f[3], 16);
        char flagtxt[4], dst[16], gw[16], mask[16];
        size_t k = 0;
        if (flags & 0x1u) flagtxt[k++] = 'U';
        if (flags & 0x2u) flagtxt[k++] = 'G';
        if (flags & 0x4u) flagtxt[k++] = 'H';
        flagtxt[k] = '\0';
        dotted(dst, number(f[1], 16));
        dotted(gw, number(f[2], 16));
        dotted(mask, number(f[7], 16));
        at = put(out, cap, at, "%-15s %-15s %-15s %-5s %-6u %-6u %5u %s\r\n", dst, gw, mask, flagtxt,
                 (unsigned)number(f[6], 10), (unsigned)number(f[4], 10), (unsigned)number(f[5], 10),
                 f[0]);
    }
    return at;
}
