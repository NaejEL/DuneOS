/*
 * stdio.h — the five stdio calls the OSAL conformance runner makes, over the bare image's formatter
 * (platform/pico_sdk/bare_fmt.h). The bare image links no C library; this header stands in front of the
 * toolchain's own, only in the image of tests/board/rp2350, so the runner and the suite run unchanged.
 */
#ifndef DUNEOS_BOARD_SHIM_STDIO_H
#define DUNEOS_BOARD_SHIM_STDIO_H

#include <stdarg.h>
#include <stddef.h>

typedef struct { int unit; } FILE;
extern FILE shim_stdout;
extern FILE shim_stderr;
#define stdout (&shim_stdout)
#define stderr (&shim_stderr)

int fputs(const char *s, FILE *stream);
int fprintf(FILE *stream, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
int fflush(FILE *stream);
int snprintf(char *out, size_t cap, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
int vsnprintf(char *out, size_t cap, const char *fmt, va_list ap) __attribute__((format(printf, 3, 0)));

#endif
