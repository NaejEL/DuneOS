#pragma once

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

/* The ESP-IDF log line, written to a console handle of its own. ESP-IDF's stdout is
 * a stream on fd 1 of the native table, and a captured run binds /dev/shellpipe there
 * (captured_stdout.c), so a log line sent through stdout ends up in a command's output.
 * The handle held here is the esp_vfs handle of a private open of /dev/console: it is
 * in no fd table an app or the loader can reach. */
typedef struct {
    int     (*open)(const char *path, int flags);   /* handle, or -errno */
    ssize_t (*write)(int handle, const void *buf, size_t n);
} console_log_ops_t;

/* Open the console for the log. Returns 0, or -errno with the log left on stdout. */
int  console_log_open(const console_log_ops_t *ops);
int  console_log_vprintf(const char *fmt, va_list ap);
bool console_log_active(void);
