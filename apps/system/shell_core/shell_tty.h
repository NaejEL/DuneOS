/*
 * shell_tty.h — how a shell lends its terminal to the one command that must read it
 * (TELNET-LOGIN-01). A child's fd 0 is the ESP-IDF console, a null device on a board with
 * `console: none`, and the shell itself reads its input while a child runs (Ctrl-C), so a
 * password typed into `passwd` would be split between the two and the shell's share replayed
 * as type-ahead. For `passwd` only, the shell
 *   - writes /tmp/.tty.<shell pid> with "<in fd> <out fd> <remote>\n" before it starts the
 *     command and removes it after, and
 *   - does not read its input while the command runs.
 * The command opens the file of its parent's pid and reads and writes those descriptors (the fd
 * table is global). `remote` is 1 for a socket (end of input is a zero read; telnet bytes).
 * No I/O here, so tests/host/test_auth.c compiles it.
 */
#ifndef SHELL_TTY_H
#define SHELL_TTY_H

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define SHELL_TTY_PREFIX "/tmp/.tty."

static inline int shell_tty_name(char *out, size_t cap, int pid)
{
    int n = snprintf(out, cap, SHELL_TTY_PREFIX "%d", pid);
    return n > 0 && (size_t)n < cap ? 0 : -1;
}

static inline int shell_tty_format(char *out, size_t cap, int in_fd, int out_fd, int remote)
{
    int n = snprintf(out, cap, "%d %d %d\n", in_fd, out_fd, remote ? 1 : 0);
    return n > 0 && (size_t)n < cap ? n : -1;
}

/* 0, or -1 for anything that is not three small non-negative numbers. */
static inline int shell_tty_parse(const char *text, int *in_fd, int *out_fd, int *remote)
{
    int v[3];
    const char *p = text;
    for (int i = 0; i < 3; i++) {
        int n = 0, digits = 0;
        for (; *p >= '0' && *p <= '9' && digits < 6; p++, digits++) n = n * 10 + (*p - '0');
        if (digits == 0) return -1;
        v[i] = n;
        if (i < 2) {
            if (*p++ != ' ') return -1;
        }
    }
    if (*p != '\n' && *p != '\0') return -1;
    if (v[2] > 1) return -1;
    *in_fd = v[0]; *out_fd = v[1]; *remote = v[2];
    return 0;
}

/* The command that reads the terminal itself: the file name of `path` without ".dap" is
 * `passwd`. */
static inline int shell_tty_claims(const char *path)
{
    const char *b = strrchr(path, '/');
    b = b ? b + 1 : path;
    size_t n = strlen(b);
    if (n > 4 && strcmp(b + n - 4, ".dap") == 0) n -= 4;
    return n == 6 && strncmp(b, "passwd", 6) == 0;
}

#endif
