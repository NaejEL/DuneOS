#include "dmesg_cli.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char s_levels[8][7] = {
    "emerg", "alert", "crit", "err", "warn", "notice", "info", "debug",
};

/* "err", "err+" (and every graver level) or "+err" (and every lesser one): the bits, 0 when
 * it names no level. */
static uint8_t level_bits(const char *w, size_t n)
{
    int below = n > 0 && w[0] == '+';
    int above = !below && n > 0 && w[n - 1] == '+';
    w += below;
    n -= (size_t)(below + above);
    for (int i = 0; i < 8; i++) {
        if (strlen(s_levels[i]) != n || memcmp(s_levels[i], w, n) != 0) continue;
        if (above) return (uint8_t)((2u << i) - 1u);
        return (uint8_t)(below ? 0xFFu << i : 1u << i);
    }
    return 0;
}

int dmesg_parse(int argc, char **argv, dmesg_opts_t *o, char *msg, size_t n)
{
    memset(o, 0, sizeof(*o));
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || a[1] == '\0') {
            snprintf(msg, n, "%s", DMESG_USAGE);
            return -1;
        }
        if (a[1] == '-') {
            snprintf(msg, n, "%s is not supported", a);
            return -1;
        }
        for (const char *f = a + 1; *f; f++) {
            if (*f == 'r') o->raw = 1;
            else if (*f == 't') o->notime = 1;
            else if (*f == 'w') o->follow = 1;
            else if (*f == 'x') o->decode = 1;
            else if (*f == 'l') {
                const char *list = f[1] ? f + 1 : i + 1 < argc ? argv[++i] : "";
                do {
                    size_t  len  = strcspn(list, ",");
                    uint8_t bits = level_bits(list, len);
                    if (!bits) {
                        snprintf(msg, n, "unknown level '%.*s'", (int)(len < 32 ? len : 32), list);
                        return -1;
                    }
                    o->levels |= bits;
                    list += len;
                } while (*list++ == ',');
                break;
            } else {
                snprintf(msg, n, "-%c is not supported", *f);
                return -1;
            }
        }
    }
    if (o->raw && (o->notime || o->decode)) {
        snprintf(msg, n, "-r cannot be combined with -%c", o->notime ? 't' : 'x');
        return -1;
    }
    if (!o->levels) o->levels = 0xFF;
    return 0;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

/* snprintf at the end of what `out` holds: the new length, never past the buffer. */
__attribute__((format(printf, 4, 5))) static size_t add(char *out, size_t at, size_t outsz,
                                                        const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(out + at, outsz - at, fmt, ap);
    va_end(ap);
    if (n < 0) return at;
    return (size_t)n < outsz - at ? at + (size_t)n : outsz - 1;
}

size_t dmesg_format(const dmesg_opts_t *o, const char *rec, size_t n, char *out, size_t outsz)
{
    const char *stop = rec + n;
    const char *semi = memchr(rec, ';', n);
    char       *p;
    if (!semi) return 0;
    unsigned pri = (unsigned)strtoul(rec, &p, 10) & 7u;
    if (*p != ',' || !(o->levels & (1u << pri))) return 0;
    strtoul(p + 1, &p, 10);                                  /* the sequence number */
    uint64_t us = *p == ',' ? strtoull(p + 1, &p, 10) : 0;

    size_t at = 0;
    out[0] = '\0';
    if (o->raw)    at = add(out, at, outsz, "<%u>", pri);
    if (o->decode) at = add(out, at, outsz, "%-6s:%-6s: ", "kern", s_levels[pri]);
    if (!o->notime)
        at = add(out, at, outsz, "[%5lu.%06lu] ", (unsigned long)(us / 1000000u),
                 (unsigned long)(us % 1000000u));

    const char *text = semi + 1;
    const char *end  = memchr(text, '\n', (size_t)(stop - text));
    if (!end) end = stop;
    if (stop - end > 6 && memcmp(end + 1, " TAG=", 5) == 0) {
        const char *tag  = end + 6;
        const char *tend = memchr(tag, '\n', (size_t)(stop - tag));
        int         len  = (int)((tend ? tend : stop) - tag);
        at = add(out, at, outsz, "%.*s: ", len < 48 ? len : 48, tag);
    }
    for (const char *c = text; c < end && at + 1 < outsz; c++) {
        if (c[0] == '\\' && c + 3 < end && c[1] == 'x' && hexval(c[2]) >= 0 && hexval(c[3]) >= 0) {
            out[at++] = (char)(hexval(c[2]) * 16 + hexval(c[3]));
            c += 3;
        } else {
            out[at++] = *c;
        }
    }
    out[at] = '\0';
    return at;
}
