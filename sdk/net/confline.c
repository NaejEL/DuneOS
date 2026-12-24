#include "duneos/confline.h"

#include <errno.h>

int conf_next_line(const char **text, char *line, size_t cap)
{
    const char *p = *text;
    if (*p == '\0') return 0;

    size_t n = 0;
    int rc = 1;
    while (*p != '\0' && *p != '\n') {
        if (n + 1 < cap) {
            line[n++] = *p;
        } else {
            rc = -E2BIG;
        }
        p++;
    }
    if (*p == '\n') p++;
    *text = p;
    if (n > 0 && line[n - 1] == '\r') n--;
    line[n] = '\0';
    return rc;
}

const char *conf_skip_space(const char *s)
{
    while (*s == ' ' || *s == '\t') s++;
    return s;
}

void conf_wipe(void *buf, size_t len)
{
    volatile unsigned char *p = buf;
    for (size_t i = 0; i < len; i++) p[i] = 0;
}
