#include "i2cdetect_cli.h"

#include <stdio.h>
#include <string.h>

int i2cdetect_parse(int argc, char **argv, i2cdetect_args_t *a, const char **why)
{
    memset(a, 0, sizeof *a);
    a->bus = -1;
    *why = NULL;
    int i = 1;
    for (; i < argc; i++) {
        const char *s = argv[i];
        if (s[0] != '-' || !s[1]) break;
        if (strcmp(s, "--") == 0) { i++; break; }
        for (const char *f = s + 1; *f; f++) {
            if (*f == 'y') a->yes = 1;
            else if (*f == 'l') a->list = 1;
            else return *f;
        }
    }
    if (a->list) return 0;
    if (i >= argc || i + 1 < argc) {
        *why = "usage";
        return 1;
    }
    const char *b = argv[i];
    int v = 0;
    if (!*b) { *why = "bad bus"; return 1; }
    for (; *b; b++) {
        if (*b < '0' || *b > '9' || v > 100) { *why = "bad bus"; return 1; }
        v = v * 10 + (*b - '0');
    }
    a->bus = v;
    if (!a->yes) {
        *why = "use -y (interactive confirmation not supported)";
        return 1;
    }
    return 0;
}

void i2cdetect_grid(int (*present)(void *ctx, int addr), void *ctx,
                    void (*say)(const char *line, void *ctx))
{
    say("     0  1  2  3  4  5  6  7  8  9  a  b  c  d  e  f", ctx);
    for (int row = 0; row < 8; row++) {
        char line[64];
        int o = snprintf(line, sizeof line, "%02x:", row * 16);
        for (int col = 0; col < 16; col++) {
            int addr = row * 16 + col;
            if (addr < I2CDETECT_ADDR_MIN || addr > I2CDETECT_ADDR_MAX)
                o += snprintf(line + o, sizeof line - (size_t)o, "   ");
            else if (present(ctx, addr))
                o += snprintf(line + o, sizeof line - (size_t)o, " %02x", addr);
            else
                o += snprintf(line + o, sizeof line - (size_t)o, " --");
        }
        while (o > 0 && line[o - 1] == ' ') line[--o] = '\0';
        say(line, ctx);
    }
}
