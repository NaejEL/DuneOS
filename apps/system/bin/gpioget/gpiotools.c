#include "gpiotools.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define CHIP_MAX 3

typedef struct {
    const char *chip;
    uint64_t    bias;            /* the GPIO_V2_LINE_FLAG_BIAS_* the user asked for, or 0 */
    int         as_is, active_low, numeric, toggle0;
    int         argi;
} opts_t;

static void errf(const gpiot_io_t *io, const char *fmt, ...)
{
    char m[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(m, sizeof m, fmt, ap);
    va_end(ap);
    io->err(io->ctx, m);
}

int gpiot_chip_path(const char *chip, char out[24])
{
    if (strncmp(chip, "/dev/", 5) == 0) chip += 5;
    if (strncmp(chip, "gpiochip", 8) == 0) chip += 8;
    if (!*chip || chip[1] || *chip < '0' || *chip > '0' + CHIP_MAX) return -EINVAL;
    snprintf(out, 24, "/dev/gpiochip%c", *chip);
    return 0;
}

static int line_of(const char *s, uint32_t *out)
{
    uint32_t v = 0;
    if (!*s) return -EINVAL;
    for (; *s; s++) {
        if (*s < '0' || *s > '9' || v > 1000) return -EINVAL;
        v = v * 10 + (uint32_t)(*s - '0');
    }
    *out = v;
    return 0;
}

static char long_opt(const char *name, size_t n)
{
    static const struct { const char *name; char c; } t[] = {
        { "chip", 'c' }, { "bias", 'b' }, { "active-low", 'l' }, { "as-is", 'a' },
        { "numeric", 'N' }, { "toggle", 't' },
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++)
        if (strlen(t[i].name) == n && strncmp(t[i].name, name, n) == 0) return t[i].c;
    return 0;
}

static int takes_arg(char c) { return c == 'c' || c == 'b' || c == 't'; }

static int bias_of(const char *s, uint64_t *bias)
{
    if (strcmp(s, "as-is") == 0)    { *bias = 0; return 0; }
    if (strcmp(s, "disabled") == 0) { *bias = GPIO_V2_LINE_FLAG_BIAS_DISABLED; return 0; }
    if (strcmp(s, "pull-up") == 0)  { *bias = GPIO_V2_LINE_FLAG_BIAS_PULL_UP; return 0; }
    if (strcmp(s, "pull-down") == 0){ *bias = GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN; return 0; }
    return -EINVAL;
}

/* Apply one option. `shown` is how the user typed it, for the message. */
static int apply(const char *tool, char c, const char *val, const char *shown, opts_t *o,
                 const gpiot_io_t *io)
{
    switch (c) {
    case 'c': o->chip = val; return 0;
    case 'b':
        if (bias_of(val, &o->bias) == 0) return 0;
        errf(io, "%s: invalid bias '%s'\n", tool, val);
        return -1;
    case 'a': o->as_is = 1; return 0;
    case 'l': o->active_low = 1; return 0;
    case 'N': o->numeric = 1; return 0;
    default:
        if (strcmp(val, "0") == 0) { o->toggle0 = 1; return 0; }
        errf(io, "%s: %s: only a period of 0 is supported\n", tool, shown);
        return -1;
    }
}

/* Options up to the first word that is not one. Each tool lists the letters it takes; any
 * other option is refused by name. */
static int parse_opts(const char *tool, const char *allowed, int argc, char **argv, opts_t *o,
                      const gpiot_io_t *io)
{
    int i = 1;
    memset(o, 0, sizeof *o);
    for (; i < argc; i++) {
        const char *s = argv[i];
        if (s[0] != '-' || !s[1]) break;
        if (strcmp(s, "--") == 0) { i++; break; }

        if (s[1] == '-') {
            const char *eq = strchr(s, '=');
            size_t n = eq ? (size_t)(eq - s) - 2 : strlen(s + 2);
            char c = long_opt(s + 2, n);
            if (!c || !strchr(allowed, c)) {
                errf(io, "%s: option %.*s is not supported\n", tool, (int)n + 2, s);
                return -1;
            }
            const char *val = eq ? eq + 1 : NULL;
            if (takes_arg(c) && !val && i + 1 < argc) val = argv[++i];
            if (takes_arg(c) && !val) { errf(io, "%s: option %s needs a value\n", tool, s); return -1; }
            if (apply(tool, c, val, s, o, io) != 0) return -1;
            continue;
        }
        for (int k = 1; s[k]; k++) {
            char c = s[k], shown[3] = { '-', c, '\0' };
            if (!strchr(allowed, c) || c == 'N') {
                errf(io, "%s: option -%c is not supported\n", tool, c);
                return -1;
            }
            const char *val = NULL;
            if (takes_arg(c)) {
                val = s[k + 1] ? s + k + 1 : (i + 1 < argc ? argv[++i] : NULL);
                if (!val) { errf(io, "%s: option -%c needs a value\n", tool, c); return -1; }
            }
            if (apply(tool, c, val, shown, o, io) != 0) return -1;
            if (val) break;
        }
    }
    o->argi = i;
    return 0;
}

static int open_chip(const char *tool, const char *chip, const gpiot_io_t *io)
{
    char path[24];
    int h = gpiot_chip_path(chip, path) == 0 ? io->open_chip(io->ctx, path) : -ENODEV;
    if (h < 0) errf(io, "%s: cannot find GPIO chip character device '%s'\n", tool, chip);
    return h;
}

static int lines_of(const char *tool, int n, char **v, uint32_t *off, const gpiot_io_t *io)
{
    if (n > GPIOT_MAX_LINES) {
        errf(io, "%s: at most %d lines at a time\n", tool, GPIOT_MAX_LINES);
        return -1;
    }
    for (int i = 0; i < n; i++)
        if (line_of(v[i], &off[i]) != 0) {
            errf(io, "%s: invalid line offset '%s'\n", tool, v[i]);
            return -1;
        }
    return 0;
}

static uint64_t all_bits(unsigned n)
{
    uint64_t all = 0;
    for (unsigned i = 0; i < n; i++) all += all + 1;
    return all;
}

#define GPIOGET_USAGE "gpioget [-a] [-b BIAS] [-l] [--numeric] -c CHIP LINE..."

int gpioget_main(int argc, char **argv, const gpiot_io_t *io)
{
    opts_t o;
    uint32_t off[GPIOT_MAX_LINES];
    if (parse_opts("gpioget", "cablN", argc, argv, &o, io) != 0) return 1;
    if (!o.chip) { errf(io, "gpioget: a line is an offset, so -c CHIP is required\n"); return 1; }
    int n = argc - o.argi;
    if (n < 1) { errf(io, "usage: %s\n", GPIOGET_USAGE); return 1; }
    if (lines_of("gpioget", n, argv + o.argi, off, io) != 0) return 1;

    int chip = open_chip("gpioget", o.chip, io);
    if (chip < 0) return 1;
    uint64_t flags = (o.as_is ? 0 : GPIO_V2_LINE_FLAG_INPUT) | o.bias |
                     (o.active_low ? GPIO_V2_LINE_FLAG_ACTIVE_LOW : 0);
    int line = io->request(io->ctx, chip, off, (unsigned)n, flags, 0);
    int rc = 1;
    uint64_t bits = 0;
    if (line < 0) {
        errf(io, "gpioget: unable to request lines: %s\n", strerror(-line));
    } else if (io->get(io->ctx, line, all_bits((unsigned)n), &bits) != 0) {
        errf(io, "gpioget: unable to read lines\n");
    } else {
        char row[GPIOT_MAX_LINES * 24];
        int p = 0;
        uint64_t bit = 1;
        for (int i = 0; i < n; i++, bit += bit) {
            int v = (bits & bit) != 0;
            if (o.numeric)
                p += snprintf(row + p, sizeof row - (size_t)p, i ? " %d" : "%d", v);
            else
                p += snprintf(row + p, sizeof row - (size_t)p, "\"%u\"=%s\n", (unsigned)off[i],
                              v ? "active" : "inactive");
        }
        if (o.numeric) { row[p++] = '\n'; row[p] = '\0'; }
        io->out(io->ctx, row);
        rc = 0;
    }
    if (line >= 0) io->close(io->ctx, line);
    io->close(io->ctx, chip);
    return rc;
}

#define GPIOSET_USAGE "gpioset [-b BIAS] [-l] [-t0] -c CHIP LINE=VALUE..."

static int value_of(const char *s, int *v)
{
    static const struct { const char *name; int v; } t[] = {
        { "0", 0 }, { "inactive", 0 }, { "off", 0 }, { "1", 1 }, { "active", 1 }, { "on", 1 },
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++)
        if (strcmp(s, t[i].name) == 0) { *v = t[i].v; return 0; }
    return -EINVAL;
}

int gpioset_main(int argc, char **argv, const gpiot_io_t *io)
{
    opts_t o;
    uint32_t off[GPIOT_MAX_LINES];
    if (parse_opts("gpioset", "cblt", argc, argv, &o, io) != 0) return 1;
    if (!o.chip) { errf(io, "gpioset: a line is an offset, so -c CHIP is required\n"); return 1; }
    int n = argc - o.argi;
    if (n < 1) { errf(io, "usage: %s\n", GPIOSET_USAGE); return 1; }
    if (n > GPIOT_MAX_LINES) { errf(io, "gpioset: at most %d lines at a time\n", GPIOT_MAX_LINES); return 1; }

    uint64_t values = 0, bit = 1;
    for (int i = 0; i < n; i++, bit += bit) {
        char *a = argv[o.argi + i], *eq = strchr(a, '=');
        int v;
        char name[8];
        if (!eq || (size_t)(eq - a) >= sizeof name) {
            errf(io, "gpioset: invalid line=value '%s'\n", a);
            return 1;
        }
        memcpy(name, a, (size_t)(eq - a));
        name[eq - a] = '\0';
        if (line_of(name, &off[i]) != 0) { errf(io, "gpioset: invalid line offset '%s'\n", name); return 1; }
        if (value_of(eq + 1, &v) != 0) { errf(io, "gpioset: invalid line value '%s'\n", eq + 1); return 1; }
        if (v) values |= bit;
    }

    int chip = open_chip("gpioset", o.chip, io);
    if (chip < 0) return 1;
    uint64_t flags = GPIO_V2_LINE_FLAG_OUTPUT | o.bias |
                     (o.active_low ? GPIO_V2_LINE_FLAG_ACTIVE_LOW : 0);
    int line = io->request(io->ctx, chip, off, (unsigned)n, flags, values);
    int rc = 1;
    if (line < 0) {
        errf(io, "gpioset: unable to request lines: %s\n", strerror(-line));
    } else {
        if (!o.toggle0) io->hold(io->ctx);
        io->close(io->ctx, line);
        rc = 0;
    }
    io->close(io->ctx, chip);
    return rc;
}

#define GPIOINFO_USAGE "gpioinfo [-c CHIP] [LINE...]"

static void put_line(const gpiot_io_t *io, const struct gpio_v2_line_info *li, unsigned offset)
{
    uint64_t f = li->flags;
    char row[160];
    int p = snprintf(row, sizeof row, "\tline %3u: %-15s %s", offset, "unnamed",
                     (f & GPIO_V2_LINE_FLAG_OUTPUT) ? "output" : "input");
    if (f & GPIO_V2_LINE_FLAG_ACTIVE_LOW) p += snprintf(row + p, sizeof row - (size_t)p, " active-low");
    if (f & GPIO_V2_LINE_FLAG_BIAS_PULL_UP) p += snprintf(row + p, sizeof row - (size_t)p, " bias=pull-up");
    if (f & GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN) p += snprintf(row + p, sizeof row - (size_t)p, " bias=pull-down");
    if (f & GPIO_V2_LINE_FLAG_BIAS_DISABLED) p += snprintf(row + p, sizeof row - (size_t)p, " bias=disabled");
    if (f & GPIO_V2_LINE_FLAG_USED) p += snprintf(row + p, sizeof row - (size_t)p, " [used]");
    row[p++] = '\n';
    row[p] = '\0';
    io->out(io->ctx, row);
}

static int list_chip(const gpiot_io_t *io, int chip, const uint32_t *want, int nwant)
{
    struct gpiochip_info ci;
    if (io->chip_info(io->ctx, chip, &ci) != 0) { errf(io, "gpioinfo: unable to read the chip\n"); return 1; }
    char head[96];
    if (nwant == 0) {
        snprintf(head, sizeof head, "%s - %u lines:\n", ci.name, (unsigned)ci.lines);
        io->out(io->ctx, head);
    }
    struct gpio_v2_line_info li;
    unsigned count = nwant ? (unsigned)nwant : ci.lines;
    for (unsigned i = 0; i < count; i++) {
        unsigned offset = nwant ? want[i] : i;
        if (offset >= ci.lines) { errf(io, "gpioinfo: line %u is out of range (the chip has %u)\n", offset, (unsigned)ci.lines); return 1; }
        memset(&li, 0, sizeof li);
        if (io->line_info(io->ctx, chip, offset, &li) != 0) { errf(io, "gpioinfo: unable to read line %u\n", offset); return 1; }
        put_line(io, &li, offset);
    }
    return 0;
}

int gpioinfo_main(int argc, char **argv, const gpiot_io_t *io)
{
    opts_t o;
    uint32_t want[GPIOT_MAX_LINES];
    if (parse_opts("gpioinfo", "c", argc, argv, &o, io) != 0) return 1;
    int n = argc - o.argi;
    if (lines_of("gpioinfo", n, argv + o.argi, want, io) != 0) return 1;

    int rc = 1;
    if (o.chip) {
        int chip = open_chip("gpioinfo", o.chip, io);
        if (chip < 0) return 1;
        rc = list_chip(io, chip, want, n);
        io->close(io->ctx, chip);
        return rc;
    }
    if (n > 0) { errf(io, "gpioinfo: a line is an offset, so -c CHIP is required\nusage: %s\n", GPIOINFO_USAGE); return 1; }
    int seen = 0;
    rc = 0;
    for (int c = 0; c <= CHIP_MAX; c++) {
        char path[24], name[2] = { (char)('0' + c), '\0' };
        gpiot_chip_path(name, path);
        int chip = io->open_chip(io->ctx, path);
        if (chip < 0) continue;
        seen = 1;
        if (list_chip(io, chip, want, 0) != 0) rc = 1;
        io->close(io->ctx, chip);
    }
    if (!seen) { errf(io, "gpioinfo: no GPIO chip found\n"); return 1; }
    return rc;
}
