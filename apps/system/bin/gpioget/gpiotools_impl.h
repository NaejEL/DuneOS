#include "gpiotools.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define CHIP_MAX 3

/* A command that includes this file defines the one it is (GPIOT_INFO, GPIOT_GET or GPIOT_SET)
 * and carries only its own code: the apps pay flash for every option they never read. With none
 * defined, as in the host suite, all three are built. */
#if !defined(GPIOT_INFO) && !defined(GPIOT_GET) && !defined(GPIOT_SET)
#define GPIOT_INFO
#define GPIOT_GET
#define GPIOT_SET
#endif
#if defined(GPIOT_GET) || defined(GPIOT_SET)
#define GPIOT_BIAS
#endif

typedef struct {
    const char *chip;
    uint64_t    bias;            /* the GPIO_V2_LINE_FLAG_BIAS_* the user asked for, or 0 */
    int         as_is, active_low, numeric, toggle0;
    int         argi;
} opts_t;

/* One string, each message ending in a NUL, so a call site passes an index and no pointer: the
 * app pays no relocation per message. Every message takes at most one %s. */
enum { M_OPT, M_NEEDS, M_BIAS, M_PERIOD, M_NOCHIP, M_CHIPREQ, M_LINES, M_LINE, M_USAGE_GET,
       M_USAGE_SET, M_REQUEST, M_READ, M_RANGE, M_NONE, M_PAIR, M_VALUE };
static const char MSG[] =
    "option %s is not supported\n\0"
    "option %s needs a value\n\0"
    "invalid bias '%s'\n\0"
    "%s: only a period of 0 is supported\n\0"
    "cannot find GPIO chip character device '%s'\n\0"
    "a line is an offset, so -c CHIP is required\n\0"
    "at most 16 lines at a time\n\0"
    "invalid line offset '%s'\n\0"
#ifdef GPIOT_GET
    "usage: gpioget [-a] [-b BIAS] [-l] [--numeric] -c CHIP LINE...\n\0"
#else
    "\0"
#endif
#ifdef GPIOT_SET
    "usage: gpioset [-b BIAS] [-l] [-t0] -c CHIP LINE=VALUE...\n\0"
#else
    "\0"
#endif
    "unable to request lines: %s\n\0"
    "unable to read %s\n\0"
    "line %s is out of range\n\0"
    "no GPIO chip found\n\0"
    "invalid line=value '%s'\n\0"
    "invalid line value '%s'\n";

static int fail(const gpiot_io_t *io, const char *tool, int m, const char *arg)
{
    const char *f = MSG;
    char buf[160];
    while (m--) f += strlen(f) + 1;
    int p = snprintf(buf, sizeof buf, "%s: ", tool);
    snprintf(buf + p, sizeof buf - (size_t)p, f, arg);
    io->err(io->ctx, buf);
    return 1;
}

int gpiot_chip_path(const char *chip, char out[24])
{
    if (strncmp(chip, "/dev/", 5) == 0) chip += 5;
    if (strncmp(chip, "gpiochip", 8) == 0) chip += 8;
    if (!*chip || chip[1] || *chip < '0' || *chip > '0' + CHIP_MAX) return -EINVAL;
    memcpy(out, "/dev/gpiochip0", 15);
    out[13] = *chip;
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

#ifdef GPIOT_BIAS
static int bias_of(const char *s, uint64_t *bias)
{
    static const char NAMES[] = "as-is\0disabled\0pull-up\0pull-down";
    const uint64_t F[] = { 0, GPIO_V2_LINE_FLAG_BIAS_DISABLED, GPIO_V2_LINE_FLAG_BIAS_PULL_UP,
                           GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN };
    int k = 0;
    for (const char *p = NAMES; *p; p += strlen(p) + 1, k++)
        if (strcmp(s, p) == 0) { *bias = F[k]; return 0; }
    return -EINVAL;
}
#endif

/* The short letter of a long option; 'N' (--numeric) has none. */
static char long_opt(const char *s, size_t n)
{
    static const char NAMES[] = "chip\0c\0"
#ifdef GPIOT_BIAS
        "bias\0b\0active-low\0l\0"
#endif
#ifdef GPIOT_GET
        "as-is\0a\0numeric\0N\0"
#endif
#ifdef GPIOT_SET
        "toggle\0t"
#endif
        ;
    for (const char *p = NAMES; *p;) {
        const char *key = p + strlen(p) + 1;
        if (strlen(p) == n && strncmp(p, s, n) == 0) return *key;
        p = key + 2;
    }
    return 0;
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
        int lng = s[1] == '-';
        const char *eq = lng ? strchr(s, '=') : NULL;
        for (int k = 1; s[k]; k++) {
            char c = s[k], shown[3] = { '-', c, '\0' };
            const char *val = NULL;
            if (lng) c = long_opt(s + 2, eq ? (size_t)(eq - s) - 2 : strlen(s + 2));
            if (!c || !strchr(allowed, c) || (c == 'N' && !lng))
                return fail(io, tool, M_OPT, lng ? s : shown);
            if (c == 'c' || c == 'b' || c == 't') {
                val = lng ? (eq ? eq + 1 : NULL) : (s[k + 1] ? s + k + 1 : NULL);
                if (!val && i + 1 < argc) val = argv[++i];
                if (!val) return fail(io, tool, M_NEEDS, lng ? s : shown);
            }
            switch (c) {
            case 'c': o->chip = val; break;
#ifdef GPIOT_BIAS
            case 'b':
                if (bias_of(val, &o->bias) != 0) return fail(io, tool, M_BIAS, val);
                break;
            case 'l': o->active_low = 1; break;
#endif
#ifdef GPIOT_GET
            case 'a': o->as_is = 1; break;
            case 'N': o->numeric = 1; break;
#endif
#ifdef GPIOT_SET
            case 't':
                if (strcmp(val, "0") != 0) return fail(io, tool, M_PERIOD, lng ? s : shown);
                o->toggle0 = 1;
                break;
#endif
            default: break;
            }
            if (lng || val) break;
        }
    }
    o->argi = i;
    return 0;
}

static int open_chip(const char *tool, const char *chip, const gpiot_io_t *io)
{
    char path[24];
    int h = gpiot_chip_path(chip, path) == 0 ? io->open_chip(io->ctx, path) : -ENODEV;
    if (h < 0) fail(io, tool, M_NOCHIP, chip);
    return h;
}

static int lines_of(const char *tool, int n, char **v, uint32_t *off, const gpiot_io_t *io)
{
    if (n > GPIOT_MAX_LINES) return fail(io, tool, M_LINES, NULL);
    for (int i = 0; i < n; i++)
        if (line_of(v[i], &off[i]) != 0) return fail(io, tool, M_LINE, v[i]);
    return 0;
}

#ifdef GPIOT_GET
int gpioget_main(int argc, char **argv, const gpiot_io_t *io)
{
    opts_t o;
    uint32_t off[GPIOT_MAX_LINES];
    if (parse_opts("gpioget", "cablN", argc, argv, &o, io) != 0) return 1;
    if (!o.chip) return fail(io, "gpioget", M_CHIPREQ, NULL);
    int n = argc - o.argi;
    if (n < 1) return fail(io, "gpioget", M_USAGE_GET, NULL);
    if (lines_of("gpioget", n, argv + o.argi, off, io) != 0) return 1;

    int chip = open_chip("gpioget", o.chip, io);
    if (chip < 0) return 1;
    uint64_t flags = (o.as_is ? 0 : GPIO_V2_LINE_FLAG_INPUT) | o.bias |
                     (o.active_low ? GPIO_V2_LINE_FLAG_ACTIVE_LOW : 0);
    int line = io->request(io->ctx, chip, off, (unsigned)n, flags, 0);
    int rc = 1;
    uint64_t bits = 0, mask = 0;
    for (int i = 0; i < n; i++) mask += mask + 1;
    if (line < 0) {
        fail(io, "gpioget", M_REQUEST, strerror(-line));
    } else if (io->get(io->ctx, line, mask, &bits) != 0) {
        fail(io, "gpioget", M_READ, "lines");
    } else {
        char row[GPIOT_MAX_LINES * 24];
        int p = 0;
        uint64_t bit = 1;
        for (int i = 0; i < n; i++, bit += bit) {
            int v = (bits & bit) != 0;
            if (o.numeric) {
                if (i) row[p++] = ' ';
                row[p++] = (char)('0' + v);
            } else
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

#endif

#ifdef GPIOT_SET
static int value_of(const char *s, int *v)
{
    static const char NAMES[] = "0\0inactive\0off\0" "1\0active\0on";
    int k = 0;
    for (const char *p = NAMES; *p; p += strlen(p) + 1, k++)
        if (strcmp(s, p) == 0) { *v = k >= 3; return 0; }
    return -EINVAL;
}

int gpioset_main(int argc, char **argv, const gpiot_io_t *io)
{
    opts_t o;
    uint32_t off[GPIOT_MAX_LINES];
    if (parse_opts("gpioset", "cblt", argc, argv, &o, io) != 0) return 1;
    if (!o.chip) return fail(io, "gpioset", M_CHIPREQ, NULL);
    int n = argc - o.argi;
    if (n < 1) return fail(io, "gpioset", M_USAGE_SET, NULL);
    if (n > GPIOT_MAX_LINES) return fail(io, "gpioset", M_LINES, NULL);

    uint64_t values = 0, bit = 1;
    for (int i = 0; i < n; i++, bit += bit) {
        char *a = argv[o.argi + i], *eq = strchr(a, '=');
        int v;
        char name[8];
        if (!eq || (size_t)(eq - a) >= sizeof name) return fail(io, "gpioset", M_PAIR, a);
        memcpy(name, a, (size_t)(eq - a));
        name[eq - a] = '\0';
        if (line_of(name, &off[i]) != 0) return fail(io, "gpioset", M_LINE, name);
        if (value_of(eq + 1, &v) != 0) return fail(io, "gpioset", M_VALUE, eq + 1);
        if (v) values |= bit;
    }

    int chip = open_chip("gpioset", o.chip, io);
    if (chip < 0) return 1;
    uint64_t flags = GPIO_V2_LINE_FLAG_OUTPUT | o.bias |
                     (o.active_low ? GPIO_V2_LINE_FLAG_ACTIVE_LOW : 0);
    int line = io->request(io->ctx, chip, off, (unsigned)n, flags, values);
    int rc = 1;
    if (line < 0) {
        fail(io, "gpioset", M_REQUEST, strerror(-line));
    } else {
        if (!o.toggle0) io->hold(io->ctx);
        io->close(io->ctx, line);
        rc = 0;
    }
    io->close(io->ctx, chip);
    return rc;
}

#endif

#ifdef GPIOT_INFO
static void put_line(const gpiot_io_t *io, const struct gpio_v2_line_info *li, unsigned offset)
{
    static const struct { uint64_t f; const char *s; } F[] = {
        { GPIO_V2_LINE_FLAG_ACTIVE_LOW, " active-low" },
        { GPIO_V2_LINE_FLAG_BIAS_PULL_UP, " bias=pull-up" },
        { GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN, " bias=pull-down" },
        { GPIO_V2_LINE_FLAG_BIAS_DISABLED, " bias=disabled" },
        { GPIO_V2_LINE_FLAG_USED, " consumer=\"unknown\"" },
    };
    char row[160];
    int p = snprintf(row, sizeof row, "\tline %3u:\tunnamed\t%s", offset,
                     (li->flags & GPIO_V2_LINE_FLAG_OUTPUT) ? "output" : "input");
    for (unsigned i = 0; i < sizeof F / sizeof F[0]; i++)
        if (li->flags & F[i].f) p += snprintf(row + p, sizeof row - (size_t)p, "%s", F[i].s);
    row[p++] = '\n';
    row[p] = '\0';
    io->out(io->ctx, row);
}

static int list_chip(const gpiot_io_t *io, int chip, const uint32_t *want, int nwant)
{
    struct gpiochip_info ci;
    char nb[12];
    if (io->chip_info(io->ctx, chip, &ci) != 0) return fail(io, "gpioinfo", M_READ, "the chip");
    if (nwant == 0) {
        char head[96];
        snprintf(head, sizeof head, "%s - %u lines:\n", ci.name, (unsigned)ci.lines);
        io->out(io->ctx, head);
    }
    struct gpio_v2_line_info li;
    unsigned count = nwant ? (unsigned)nwant : ci.lines;
    for (unsigned i = 0; i < count; i++) {
        unsigned offset = nwant ? want[i] : i;
        snprintf(nb, sizeof nb, "%u", offset);
        if (offset >= ci.lines) return fail(io, "gpioinfo", M_RANGE, nb);
        memset(&li, 0, sizeof li);
        if (io->line_info(io->ctx, chip, offset, &li) != 0) return fail(io, "gpioinfo", M_READ, nb);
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
    if (n > 0) return fail(io, "gpioinfo", M_CHIPREQ, NULL);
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
    if (!seen) return fail(io, "gpioinfo", M_NONE, NULL);
    return rc;
}
#endif
