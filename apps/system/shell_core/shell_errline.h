/*
 * shell_errline.h — a diagnostic line on fd 2 as one write.
 *
 * The line runner drains a child's stdout before its stderr. A message and its
 * newline written separately can be drained apart, with the stdout that follows
 * (the `echo` that ends a typed command) landing between them: that output then
 * starts mid-line, where `dbt shell run` looks for its status sentinel.
 */
#ifndef SHELL_ERRLINE_H
#define SHELL_ERRLINE_H

#include <stddef.h>
#include <string.h>

#define SHELL_ERRLINE_MAX 384

typedef void (*shell_errline_write_fn)(const char *data, int len);

static inline void shell_errline(const char *s, shell_errline_write_fn w)
{
    char   b[SHELL_ERRLINE_MAX];
    size_t n = strlen(s);
    if (n + 1 <= sizeof(b)) {
        memcpy(b, s, n);
        b[n] = '\n';
        w(b, (int)n + 1);
        return;
    }
    w(s, (int)n);
    w("\n", 1);
}

#endif
