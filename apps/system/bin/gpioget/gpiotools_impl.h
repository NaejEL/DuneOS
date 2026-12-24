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
    uint32_t    bias;            /* the GPIO_V2_LINE_FLAG_BIAS_* the user asked for, or 0 */
    int         as_is, active_low, numeric, toggle0;
    int         argi, npos;
} opts_t;

/* One string, each message ending in a NUL, so a call site passes an index and no pointer: the
 * app pays no relocation per message. Every message takes at most one %s. */
enum { M_OPT, M_NEEDS, M_BIAS, M_PERIOD, M_NOCHIP, M_CHIPREQ, M_LINES, M_LINE, M_USAGE_GET,
       M_USAGE_SET, M_REQUEST, M_READ, M_RANGE, M_NONE, M_PAIR, M_VALUE };
/* A command carries only the messages it can print; the others are one NUL. */
static const char MSG[] =
    "option %s is not supported\n\0"
    "option %s needs a value\n\0"
#ifdef GPIOT_BIAS
    "invalid bias '%s'\n\0"
#else
    "\0"
#endif
#ifdef GPIOT_SET
    "%s: only a period of 0 is supported\n\0"
#else
    "\0"
#endif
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
#if defined(GPIOT_GET) || defined(GPIOT_SET)
    "unable to request lines: %s\n\0"
#else
    "\0"
#endif
    "unable to read %s\n\0"
#ifdef GPIOT_INFO
    "line %s is out of range\n\0"
    "no GPIO chip found\n\0"
#else
    "\0\0"
#endif
#ifdef GPIOT_SET
    "invalid line=value '%s'\n\0"
    "invalid line value '%s'\n";
#else
    "\0";
#endif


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
_Static_assert(GPIO_V2_LINE_FLAG_BIAS_PULL_UP == 1u << 8 && GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN == 1u << 9 &&
               GPIO_V2_LINE_FLAG_BIAS_DISABLED == 1u << 10, "bias_of derives the flag from its index");
static int bias_of(const char *s, uint32_t *bias)
{
    /* In the order of the flag bits: BIAS_PULL_UP, BIAS_PULL_DOWN, BIAS_DISABLED are 8, 9, 10. */
    static const char NAMES[] = "as-is\0pull-up\0pull-down\0disabled";
    const char *p = NAMES;
    for (int k = 0; k < 4; k++, p += strlen(p) + 1)
        if (strcmp(s, p) == 0) { *bias = k ? 1u << (7 + k) : 0; return 0; }
    return -EINVAL;
}
#endif

/* Options anywhere on the line, as getopt permutes them; the other words are gathered, in order,
 * from argv[argi], npos of them. Each tool lists the letters it takes; any other option is
 * refused by name. A short option takes its value attached or as the next word;
 * the one long option is --numeric. */
static int parse_opts(const char *tool, const char *allowed, int argc, char **argv, opts_t *o,
                      const gpiot_io_t *io)
{
    int i = 1, w = 1;
    memset(o, 0, sizeof *o);
    for (; i < argc; i++) {
        const char *s = argv[i];
        if (s[0] != '-' || !s[1]) { argv[w++] = argv[i]; continue; }
        if (strcmp(s, "--") == 0) {
            while (++i < argc) argv[w++] = argv[i];
            break;
        }
        for (int k = 1; s[k]; k++) {
            char c = s[k], shown[3] = { '-', c, '\0' };
            const char *val = NULL;
            if (s[1] == '-') c = strcmp(s, "--numeric") == 0 ? 'N' : 0;
            if (!c || !strchr(allowed, c) || (c == 'N' && s[1] != '-'))
                return fail(io, tool, M_OPT, s[1] == '-' ? s : shown);
            if (c == 'c' || c == 'b' || c == 't') {
                val = s[k + 1] ? s + k + 1 : NULL;
                if (!val && i + 1 < argc) val = argv[++i];
                if (!val) return fail(io, tool, M_NEEDS, shown);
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
                if (strcmp(val, "0") != 0) return fail(io, tool, M_PERIOD, shown);
                o->toggle0 = 1;
                break;
#endif
            default: break;
            }
            if (s[1] == '-' || val) break;
        }
    }
    o->argi = 1;
    o->npos = w - 1;
    return 0;
}

static int open_chip(const char *tool, const char *chip, const gpiot_io_t *io)
{
    char path[24];
    int h = gpiot_chip_path(chip, path) == 0 ? io->open_chip(io->ctx, path) : -ENODEV;
    if (h < 0) fail(io, tool, M_NOCHIP, chip);
    return h;
}

#if defined(GPIOT_INFO) || defined(GPIOT_GET)
static int lines_of(const char *tool, int n, char **v, uint32_t *off, const gpiot_io_t *io)
{
    if (n > GPIOT_MAX_LINES) return fail(io, tool, M_LINES, NULL);
    for (int i = 0; i < n; i++)
        if (line_of(v[i], &off[i]) != 0) return fail(io, tool, M_LINE, v[i]);
    return 0;
}
#endif

#if defined(GPIOT_GET) || defined(GPIOT_SET)
/* The kernel refuses a request that names a line twice. */
static int repeated(const uint32_t *off, int n)
{
    for (int i = 1; i < n; i++)
        for (int j = 0; j < i; j++)
            if (off[i] == off[j]) return 1;
    return 0;
}
#endif

#ifdef GPIOT_GET
int gpioget_main(int argc, char **argv, const gpiot_io_t *io)
{
    opts_t o;
    uint32_t off[GPIOT_MAX_LINES];
    if (parse_opts("gpioget", "cablN", argc, argv, &o, io) != 0) return 1;
    if (!o.chip) return fail(io, "gpioget", M_CHIPREQ, NULL);
    int n = o.npos;
    if (n < 1) return fail(io, "gpioget", M_USAGE_GET, NULL);
    if (lines_of("gpioget", n, argv + o.argi, off, io) != 0) return 1;
    if (repeated(off, n)) return fail(io, "gpioget", M_REQUEST, strerror(EINVAL));

    int chip = open_chip("gpioget", o.chip, io);
    if (chip < 0) return 1;
    uint32_t flags = (o.as_is ? 0 : (uint32_t)GPIO_V2_LINE_FLAG_INPUT) | o.bias |
                     (o.active_low ? (uint32_t)GPIO_V2_LINE_FLAG_ACTIVE_LOW : 0);
    int line = io->request(io->ctx, chip, off, (unsigned)n, flags, 0);
    int rc = 1;
    uint64_t bits = 0;
    uint32_t mask = (1u << n) - 1;
    if (line < 0) {
        fail(io, "gpioget", M_REQUEST, strerror(-line));
    } else if (io->get(io->ctx, line, mask, &bits) != 0) {
        fail(io, "gpioget", M_READ, "lines");
    } else {
        char row[GPIOT_MAX_LINES * 24];
        int p = 0;
        for (int i = 0; i < n; i++) {
            int v = (int)(((uint32_t)bits >> i) & 1);
            if (i) row[p++] = ' ';
            if (o.numeric)
                row[p++] = (char)('0' + v);
            else
                p += snprintf(row + p, sizeof row - (size_t)p, "\"%u\"=%s", (unsigned)off[i],
                              v ? "active" : "inactive");
        }
        row[p++] = '\n';
        row[p] = '\0';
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
    const char *p = NAMES;
    for (int k = 0; k < 6; k++, p += strlen(p) + 1)
        if (strcmp(s, p) == 0) { *v = k >= 3; return 0; }
    return -EINVAL;
}

int gpioset_main(int argc, char **argv, const gpiot_io_t *io)
{
    opts_t o;
    uint32_t off[GPIOT_MAX_LINES];
    if (parse_opts("gpioset", "cblt", argc, argv, &o, io) != 0) return 1;
    if (!o.chip) return fail(io, "gpioset", M_CHIPREQ, NULL);
    int n = o.npos;
    if (n < 1) return fail(io, "gpioset", M_USAGE_SET, NULL);
    if (n > GPIOT_MAX_LINES) return fail(io, "gpioset", M_LINES, NULL);

    uint32_t values = 0;
    for (int i = 0; i < n; i++) {
        char *a = argv[o.argi + i], *eq = strchr(a, '=');
        int v;
        char name[8];
        if (!eq || (size_t)(eq - a) >= sizeof name) return fail(io, "gpioset", M_PAIR, a);
        memcpy(name, a, (size_t)(eq - a));
        name[eq - a] = '\0';
        if (line_of(name, &off[i]) != 0) return fail(io, "gpioset", M_LINE, name);
        if (value_of(eq + 1, &v) != 0) return fail(io, "gpioset", M_VALUE, eq + 1);
        values |= (uint32_t)v << i;
    }

    if (repeated(off, n)) return fail(io, "gpioset", M_REQUEST, strerror(EINVAL));
    int chip = open_chip("gpioset", o.chip, io);
    if (chip < 0) return 1;
    uint32_t flags = (uint32_t)GPIO_V2_LINE_FLAG_OUTPUT | o.bias |
                     (o.active_low ? (uint32_t)GPIO_V2_LINE_FLAG_ACTIVE_LOW : 0);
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
static void put_line(const gpiot_io_t *io, const struct gpio_v2_line_info *li, const char *chip,
                     unsigned offset, int asked)
{
    static const uint32_t F[] = { GPIO_V2_LINE_FLAG_ACTIVE_LOW, GPIO_V2_LINE_FLAG_BIAS_PULL_UP,
                                  GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN, GPIO_V2_LINE_FLAG_BIAS_DISABLED,
                                  GPIO_V2_LINE_FLAG_USED };
    static const char TXT[] = " active-low\0 bias=pull-up\0 bias=pull-down\0 bias=disabled\0"
                              " consumer=\"unknown\"";
    char row[160];
    uint32_t flags = (uint32_t)li->flags;
    int p = asked ? snprintf(row, sizeof row, "%s %u", chip, offset)
                  : snprintf(row, sizeof row, "\tline %3u:", offset);
    p += snprintf(row + p, sizeof row - (size_t)p, "\tunnamed         \t%s",
                  (flags & (uint32_t)GPIO_V2_LINE_FLAG_OUTPUT) ? "output" : "input");
    const char *t = TXT;
    for (unsigned i = 0; i < sizeof F / sizeof F[0]; i++, t += strlen(t) + 1)
        if (flags & F[i]) p += snprintf(row + p, sizeof row - (size_t)p, "%s", t);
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
        put_line(io, &li, ci.name, offset, nwant);
    }
    return 0;
}

int gpioinfo_main(int argc, char **argv, const gpiot_io_t *io)
{
    opts_t o;
    uint32_t want[GPIOT_MAX_LINES];
    if (parse_opts("gpioinfo", "c", argc, argv, &o, io) != 0) return 1;
    int n = o.npos;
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
