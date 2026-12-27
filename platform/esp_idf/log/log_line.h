#pragma once

#include <stdarg.h>
#include <stddef.h>

/*
 * One line of ESP-IDF's log: the text goes to the console, and an error or a warning into the
 * dmesg ring as well. Not its INFO lines: the ring is small, and WiFi alone would push the
 * kernel's own boot out of it. Pure, for tests/host/test_log_line.c.
 */

typedef struct {
    void (*console)(const char *text, size_t n);
    void (*ring)(char level, const char *tag, const char *text);
} log_line_ops_t;

/* `fmt` gives "E (<ms>) <tag>: <text>\n", ESP-IDF's format; the ring gets the text alone.
 * `level` is its letter. Never waits for another writer, and needs no large stack. */
void log_line(const log_line_ops_t *ops, char level, const char *tag, const char *fmt, va_list ap);

/* The same line, to the console alone. */
void log_line_console(const log_line_ops_t *ops, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));
