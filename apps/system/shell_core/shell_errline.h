/*
 * shell_errline.h — a diagnostic line on fd 2 as one write.
 *
 * The kernel drains a child's fd 1 and fd 2 in the order they were written, so a
 * line written whole stays whole: the status sentinel `dbt shell run` looks for
 * can only follow it, never split it. One write keeps the message and its
 * newline from being separated by anything the same task writes in between.
 * The line is built on the heap: `sh` calls this from deep in its recursion.
 */
#ifndef SHELL_ERRLINE_H
#define SHELL_ERRLINE_H

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

typedef void (*shell_errline_write_fn)(const char *data, int len);

static inline void shell_errline(const char *s, shell_errline_write_fn w)
{
    size_t n = strlen(s);
    char  *b = malloc(n + 1);
    if (b) {
        memcpy(b, s, n);
        b[n] = '\n';
        w(b, (int)n + 1);
        free(b);
        return;
    }
    w(s, (int)n);
    w("\n", 1);
}

#endif
