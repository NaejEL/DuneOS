#include "free_fmt.h"

#include <stdio.h>
#include <string.h>

static int key_kb(const char *text, const char *key, uint64_t *out)
{
    size_t klen = strlen(key);
    for (const char *p = text; *p;) {
        if (strncmp(p, key, klen) == 0 && p[klen] == ':') {
            const char *v = p + klen + 1;
            while (*v == ' ' || *v == '\t') v++;
            uint64_t n = 0;
            int digits = 0;
            for (; *v >= '0' && *v <= '9'; v++, digits++) n = n * 10 + (uint64_t)(*v - '0');
            if (!digits) return -1;
            *out = n;
            return 0;
        }
        const char *eol = strchr(p, '\n');
        if (!eol) break;
        p = eol + 1;
    }
    return -1;
}

int free_parse_meminfo(const char *text, free_mem_t *mem)
{
    uint64_t total, free_kb, ext_total, ext_free;
    if (key_kb(text, "MemTotal", &total) != 0 || key_kb(text, "MemFree", &free_kb) != 0) return -1;
    if (key_kb(text, "ExtTotal", &ext_total) == 0 && key_kb(text, "ExtFree", &ext_free) == 0) {
        total += ext_total;
        free_kb += ext_free;
    }
    mem->total = total * 1024;
    mem->free  = free_kb * 1024;
    return 0;
}

typedef enum { UNIT_KIB, UNIT_BYTES, UNIT_MIB, UNIT_HUMAN } unit_t;

static void human(uint64_t bytes, char out[24])
{
    static const char *const suffix[] = { "B", "Ki", "Mi", "Gi", "Ti" };
    unsigned i = 0;
    uint64_t div = 1;
    while (bytes / div >= 1024 && i < 4) {
        div *= 1024;
        i++;
    }
    if (i == 0) {
        snprintf(out, 24, "%luB", (unsigned long)bytes);
        return;
    }
    uint64_t whole = bytes / div, tenth = (bytes * 10 / div) % 10;
    if (whole < 10) snprintf(out, 24, "%lu.%lu%s", (unsigned long)whole, (unsigned long)tenth, suffix[i]);
    else            snprintf(out, 24, "%lu%s", (unsigned long)whole, suffix[i]);
}

static void value(char out[24], uint64_t bytes, unit_t u)
{
    switch (u) {
    case UNIT_BYTES: snprintf(out, 24, "%lu", (unsigned long)bytes); break;
    case UNIT_MIB:   snprintf(out, 24, "%lu", (unsigned long)(bytes / (1024 * 1024))); break;
    case UNIT_HUMAN: human(bytes, out); break;
    default:         snprintf(out, 24, "%lu", (unsigned long)(bytes / 1024)); break;
    }
}

int free_run(int argc, char **argv, const free_mem_t *mem, free_say_fn say, void *ctx)
{
    unit_t unit = UNIT_KIB;
    int i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        if (strcmp(a, "--") == 0) { i++; break; }
        for (const char *f = a + 1; *f; f++) {
            switch (*f) {
            case 'b': unit = UNIT_BYTES; break;
            case 'k': unit = UNIT_KIB; break;
            case 'm': unit = UNIT_MIB; break;
            case 'h': unit = UNIT_HUMAN; break;
            default: {
                char line[64];
                snprintf(line, sizeof line, "free: invalid option -- '%c'", *f);
                say(line, 1, ctx);
                say(FREE_USAGE, 1, ctx);
                return FREE_EXIT_USAGE;
            }
            }
        }
    }
    if (i < argc) {
        say(FREE_USAGE, 1, ctx);
        return FREE_EXIT_USAGE;
    }

    uint64_t used = mem->total > mem->free ? mem->total - mem->free : 0;
    char t[24], u[24], f[24], z[24];
    char line[192];

    say("              total        used        free      shared  buff/cache   available", 0, ctx);
    value(t, mem->total, unit);
    value(u, used, unit);
    value(f, mem->free, unit);
    value(z, 0, unit);
    snprintf(line, sizeof line, "%-7s%12s%12s%12s%12s%12s%12s", "Mem:", t, u, f, z, z, f);
    say(line, 0, ctx);
    snprintf(line, sizeof line, "%-7s%12s%12s%12s", "Swap:", z, z, z);
    say(line, 0, ctx);
    return FREE_EXIT_OK;
}
