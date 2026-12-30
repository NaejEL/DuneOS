#pragma once

/*
 * bin_args.h — argument passing for apps/system/bin/ utility apps.
 *
 * Convention for /sd/bin/<cmd>.dap apps launched by the shell PATH fallback:
 *
 *   1. Shell writes /tmp/.exec_args, then starts the bin as a child (the kernel
 *      renames the file to .exec_args.<pid> for it). The shell launches nothing
 *      when that write fails (SHELL-ARGS-01).
 *   2. Bin app calls duneos_bin_args() in app_main() to retrieve argc/argv/cwd.
 *   3. Bin app returns from app_main() or calls duneos_exit(): it runs in its
 *      own task.
 *
 * File format (/tmp/.exec_args):
 *   Line 1: current working directory
 *   Line 2: argc (decimal)
 *   Lines 3…N: one argv[] entry per line
 *
 * The shell always writes argv[0], so a received file gives argc >= 1:
 * argc == 0 means the file was never received. A bin that needs arguments
 * must refuse to run on 0, not treat it as "no operands".
 *
 * The file goes when the bin has opened it: the arguments are read once.
 *
 * Args cannot contain newlines — true for any shell-parsed input.
 */

#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#include "duneos/path_norm.h"

extern void duneos_exit(int code) __attribute__((noreturn));

#ifndef DUNEOS_EXEC_ARGS_PATH
#define DUNEOS_EXEC_ARGS_PATH     "/tmp/.exec_args"
#endif
#define DUNEOS_SHELLPIPE_ARG      "/dev/shellpipe"
#ifndef DUNEOS_SHELLPIPE_OPEN_PATH
#define DUNEOS_SHELLPIPE_OPEN_PATH DUNEOS_SHELLPIPE_ARG
#endif
#define DUNEOS_EXEC_ARGS_BUF_SIZE 512

/*
 * Read exec args into caller-supplied buffer.
 * buf must be DUNEOS_EXEC_ARGS_BUF_SIZE bytes.
 * Sets *cwd_out to point into buf (default "/sd" on failure).
 * Fills argv[0..argc-1] with pointers into buf.
 * Returns argc (0 on failure), or -E2BIG when the line has more than maxargv
 * words: argv[0] is filled, the rest is never a shortened list.
 */
static inline int duneos_bin_args_raw(char *buf, int bufsz,
                                       char **cwd_out,
                                       char **argv, int maxargv)
{
    if (cwd_out) *cwd_out = (char *)"/sd";

    int fd = open(DUNEOS_EXEC_ARGS_PATH, O_RDONLY);
    if (fd < 0) return 0;
    int n = (int)read(fd, buf, bufsz - 1);
    close(fd);
    if (n <= 0) return 0;
    buf[n] = '\0';

    char *p = buf;
    char *eol;

    /* Line 1: cwd */
    eol = strchr(p, '\n');
    if (!eol) return 0;
    *eol = '\0';
    if (cwd_out) *cwd_out = p;
    p = eol + 1;

    /* Line 2: argc */
    eol = strchr(p, '\n');
    if (!eol) return 0;
    *eol = '\0';
    int argc = atoi(p);
    p = eol + 1;

    /* Lines 3…: argv entries. More words than slots is an error the bin
     * reports, never a shortened argv. */
    int too_many = argc > maxargv;
    int fill = too_many ? 1 : argc;
    for (int i = 0; i < fill; i++) {
        eol = strchr(p, '\n');
        if (eol) *eol = '\0';
        argv[i] = p;
        if (eol) p = eol + 1;
    }
    if (too_many) return -E2BIG;
    return argc;
}

/*
 * duneos_bin_args_raw() for a service that takes flags only: the words after the two header
 * lines, counted rather than read from the argc line (so no atoi), no cwd. Returns argc, 0 when
 * there is no args file, -E2BIG when the line has more than maxargv words.
 */
static inline int duneos_bin_args_flags(char *buf, int bufsz, char **argv, int maxargv)
{
    int fd = open(DUNEOS_EXEC_ARGS_PATH, O_RDONLY);
    if (fd < 0) return 0;
    int n = (int)read(fd, buf, bufsz - 1);
    close(fd);
    if (n <= 0) return 0;
    buf[n] = '\0';

    char *p = strchr(buf, '\n');
    if (p) p = strchr(p + 1, '\n');
    if (!p) return 0;
    int argc = 0;
    for (p++; *p; p++) {
        if (argc == maxargv) return -E2BIG;
        argv[argc++] = p;
        p = strchr(p, '\n');
        if (!p) break;
        *p = '\0';
    }
    return argc;
}

/* The shell names the input of a pipeline stage as a trailing file argument
 * (/dev/shellpipe when streaming, a /tmp/.pipeN_D scratch when serial), and a
 * `<` file as DUNEOS_STDIN_MARK followed by the path. It is stdin, not an
 * operand: the file is opened and the argument(s) dropped, so a bin
 * reads stdin and prints no file name for it. Resolve is declared below. */
#define DUNEOS_STDIN_MARK "\x1e<"

static inline int duneos_bin_is_stage_input(const char *a)
{
    return strcmp(a, DUNEOS_SHELLPIPE_ARG) == 0 || strncmp(a, "/tmp/.pipe", 10) == 0;
}

/* The fd table is global to every task, so the input stays on a descriptor of
 * its own (closed with the app's other fds when it ends) and STDIN_FILENO, as a
 * bin spells it, names that descriptor from here on. fd 0 is never replaced: it
 * is the shell's and the other stages' too. */
static int duneos_bin_stdin_fd = 0;
#undef STDIN_FILENO
#define STDIN_FILENO duneos_bin_stdin_fd

static inline int duneos_bin_stdin_from(const char *path)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    duneos_bin_stdin_fd = fd;
    return 0;
}

static inline void duneos_bin_args_die(const char *cmd, const char *why)
{
    char m[96];
    int  n = snprintf(m, sizeof(m), "%s: %s\r\n", cmd, why);
    if (n > 0 && write(STDERR_FILENO, m, (size_t)(n < (int)sizeof(m) ? n : (int)sizeof(m) - 1)) < 0)
        duneos_exit(1);   /* nowhere left to say it */
    duneos_exit(1);
}

static inline int duneos_bin_args(char *buf, int bufsz,
                                   char **cwd_out,
                                   char **argv, int maxargv)
{
    char *cwd = NULL;
    int argc = duneos_bin_args_raw(buf, bufsz, &cwd, argv, maxargv);
    if (cwd_out) *cwd_out = cwd;
    if (argc < 0) duneos_bin_args_die(argv[0], "too many arguments");
    if (argc >= 3 && strcmp(argv[argc - 2], DUNEOS_STDIN_MARK) == 0) {
        char path[256];
        const char *f = argv[argc - 1];
        int pn = (f[0] == '/' || !cwd) ? snprintf(path, sizeof(path), "%s", f)
                                       : snprintf(path, sizeof(path), "%s/%s", cwd, f);
        if (pn >= (int)sizeof(path)) duneos_bin_args_die(argv[0], "input path too long");
        return duneos_bin_stdin_from(path) == 0 ? argc - 2 : argc;
    }
    if (argc < 2 || !duneos_bin_is_stage_input(argv[argc - 1])) return argc;
    const char *src = strcmp(argv[argc - 1], DUNEOS_SHELLPIPE_ARG) == 0
                      ? DUNEOS_SHELLPIPE_OPEN_PATH : argv[argc - 1];
    return duneos_bin_stdin_from(src) == 0 ? argc - 1 : argc;
}

/* Resolve a path argument against cwd (like the shell's resolve_path). */
static inline void duneos_bin_resolve(const char *arg, const char *cwd,
                                       char *out, int outsz)
{
    if (arg[0] == '/') {
        snprintf(out, outsz, "%s", arg);
    } else {
        snprintf(out, outsz, "%s/%s", cwd, arg);
    }
    duneos_path_normalize(out);
}

/* -------------------------------------------------------------------------
 * Shared option parsing — uniform single-char flags across every bin.
 *
 * Supports bundled flags (-lah == -l -a -h), "--" to end option parsing, and
 * unknown-flag detection. Option *arguments* (-n 5) are not handled here — the
 * few bins that need a value read the following argv[] entry by hand.
 * ---------------------------------------------------------------------- */

typedef struct {
    unsigned char set[128];   /* set[c]=1 when flag -c was given */
    int           argi;       /* argv index of the first non-flag (or argc) */
    char          bad;        /* offending flag on error, else 0 */
} duneos_opts_t;

/* Parse argv[1..] for the single-char flags listed in `valid`. Returns 0 on
 * success (opts->argi = first positional), -1 on an unknown flag (opts->bad). */
static inline int duneos_bin_getopts(int argc, char **argv, const char *valid,
                                     duneos_opts_t *opts)
{
    memset(opts->set, 0, sizeof(opts->set));
    opts->bad = 0;
    int i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || a[1] == '\0') break;             /* positional / "-" */
        if (a[1] == '-' && a[2] == '\0') { i++; break; }    /* "--" ends options */
        for (const char *f = a + 1; *f; f++) {
            if (!strchr(valid, *f)) { opts->bad = *f; opts->argi = i; return -1; }
            opts->set[(unsigned char)*f & 0x7f] = 1;
        }
    }
    opts->argi = i;
    return 0;
}

static inline int duneos_opt(const duneos_opts_t *o, char c)
{
    return o->set[(unsigned char)c & 0x7f];
}

/* Uniform diagnostics on stderr: the shell shows them on its console and a
 * `>` does not capture them. */
static inline void duneos_bin_err(const char *cmd, const char *msg)
{
    char b[192];
    int n = snprintf(b, sizeof(b), "%s: %s\r\n", cmd, msg);
    if (n <= 0) return;
    /* snprintf returns the would-be length — clamp on truncation. */
    if (n >= (int)sizeof(b)) n = (int)sizeof(b) - 1;
    write(STDERR_FILENO, b, (size_t)n);
}

static inline void duneos_bin_badopt(const char *cmd, char bad, const char *usage)
{
    char b[192];
    int n = snprintf(b, sizeof(b), "%s: invalid option -- '%c'\r\n%s\r\n",
                     cmd, bad, usage);
    if (n <= 0) return;
    if (n >= (int)sizeof(b)) n = (int)sizeof(b) - 1;
    write(STDERR_FILENO, b, (size_t)n);
}
