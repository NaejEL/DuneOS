/*
 * shell_script.h — the limits and pure rules of shell functions, positional
 * parameters and scripts run by name (SCRIPT-01, ADR 037 addendum). No I/O, so
 * tests/host compiles it.
 */
#ifndef SHELL_SCRIPT_H
#define SHELL_SCRIPT_H

#include <stddef.h>
#include <string.h>

#define SHELL_FUNC_MAX         16     /* definitions alive at once */
#define SHELL_FUNC_BYTES_MAX   3072   /* stored bodies, summed */
#define SHELL_ARGS_BYTES_MAX   512    /* the words of one call's $1.. $9 */
#define SHELL_POSITIONAL_MAX   9      /* $1 .. $9 */

#define SHELL_SCRIPT_EXT ".sh"

/* Names a function may not take: the builtins that steer the interpreter. */
static inline int shell_func_name_reserved(const char *n)
{
    static const char *const r[] = { "break", "continue", "exit", "return", "shift",
                                     "local", "source", ".", "set" };
    for (unsigned i = 0; i < sizeof(r) / sizeof(r[0]); i++)
        if (strcmp(n, r[i]) == 0) return 1;
    return 0;
}

/* A command word naming a script: ends in ".sh", any case (FAT upper-cases). */
static inline int shell_is_script_name(const char *w)
{
    size_t n = strlen(w);
    const char *e = SHELL_SCRIPT_EXT;
    if (n < strlen(e)) return 0;
    w += n - strlen(e);
    for (; *e; e++, w++)
        if ((*w | 0x20) != *e) return 0;
    return 1;
}

#endif
