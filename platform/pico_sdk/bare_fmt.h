#pragma once
#include <stdarg.h>
#include <stddef.h>

/* %c %s %d %u %x %p %%, an optional 0 flag and width, and l (32 bit) or ll (64 bit). */
size_t bare_vformat(char *out, size_t cap, const char *fmt, va_list ap);
