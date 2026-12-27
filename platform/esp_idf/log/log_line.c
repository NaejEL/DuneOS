#include "log_line.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

/* A klog line is at most 255 B. The line sits in static memory: a stack buffer of
 * that size on every ESP_LOG call eats the boot task's margin (LEG-37). A second
 * writer that finds it taken (another task, or a log inside a write) formats a short
 * line on its own stack rather than wait for a preempted holder. */
#define LOG_LINE  256
#define LOG_BRIEF 48

static char        s_line[LOG_LINE];
static atomic_flag s_busy = ATOMIC_FLAG_INIT;

/* What follows "E (123) " and, when it is the caller's tag, "<tag>: ". The WiFi library writes
 * its own "wifi:" without the space. */
static const char *text_of(const char *line, char level, const char *tag)
{
    const char *p = line;
    if (*p++ != level || *p++ != ' ' || *p++ != '(') return line;
    while (*p >= '0' && *p <= '9') p++;
    if (*p++ != ')' || *p++ != ' ') return line;
    size_t n = tag ? strlen(tag) : 0;
    if (n && !strncmp(p, tag, n) && p[n] == ':') {
        p += n + 1;
        if (*p == ' ') p++;
    }
    return p;
}

static void emit(const log_line_ops_t *ops, char level, const char *tag, char *line, size_t cap,
                 const char *fmt, va_list ap)
{
    int n = vsnprintf(line, cap, fmt, ap);
    if (n <= 0) return;
    size_t len = (size_t)n;
    if (len >= cap) {
        len = cap - 1;
        line[len - 1] = '\n';
    }
    ops->console(line, len);
    if (level == 'E' || level == 'W') ops->ring(level, tag ? tag : "", text_of(line, level, tag));
}

void log_line(const log_line_ops_t *ops, char level, const char *tag, const char *fmt, va_list ap)
{
    if (!atomic_flag_test_and_set(&s_busy)) {
        emit(ops, level, tag, s_line, sizeof(s_line), fmt, ap);
        atomic_flag_clear(&s_busy);
        return;
    }
    char brief[LOG_BRIEF];
    emit(ops, level, tag, brief, sizeof(brief), fmt, ap);
}

void log_line_console(const log_line_ops_t *ops, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    log_line(ops, 0, NULL, fmt, ap);
    va_end(ap);
}
