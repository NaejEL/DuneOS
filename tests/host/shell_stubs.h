/*
 * shell_stubs.h — what the shipped shell sources (apps/system/shell_core/shell_cmds.c,
 * #included by a test) call, stood in for on the host: the console, the heap (counted),
 * a sandbox filesystem under a temporary directory, and the kernel's child calls
 * (stub children with their own pid, argv and scripted life). The definitions are
 * in shell_stubs.c, so one binary can hold the line runner and `sh` side by side
 * (test_shell_handoff) as well as a single build of either (test_shell_script).
 *
 * Include this before shell_cmds.c; it redirects malloc, open, stat, ... to the stubs.
 */
#ifndef SHELL_STUBS_H
#define SHELL_STUBS_H

#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "duneos/abi.h"
#include "shell_errline.h"

/* ----- the console ------------------------------------------------------- */

#define OUT_MAX 16384
typedef struct { char buf[OUT_MAX]; int len; } out_buf_t;

extern out_buf_t  g_console;     /* what the operator sees */
extern out_buf_t *g_cur_out;     /* where sh_out writes now: a child's output while a stub runs it */
#define g_out     g_console.buf
#define g_out_len g_console.len

void out_append(const char *d, int n);

extern int g_ctrlc_in;           /* the console yields Ctrl-C at this poll, 0 for never */

extern out_buf_t g_errlog;       /* what the shell wrote as its own stderr (sh_out, sh_outln, sh_ewrite), also in g_out */
void errlog_append(const char *d, int n);
extern int g_errlog_writes;      /* sh_ewrite calls since the last shell_stubs_reset: a diagnostic line is one */

static inline void sh_raw_write_stub(const char *d, int len) { g_errlog_writes++; errlog_append(d, len); out_append(d, len); }
#define SH_RAW_WRITE sh_raw_write_stub
#include "../../apps/system/bin/sh/sh_diag.h"
static inline void sh_write(const char *d, int len) { out_append(d, len); }
static inline int  sh_poll_ctrl_c(void)
{
    if (g_ctrlc_in > 0 && --g_ctrlc_in == 0) return 1;
    return 0;
}

/* ----- the heap, counted -------------------------------------------------- */

extern int    g_live;
extern size_t g_bytes, g_peak;   /* live heap bytes, and the most since g_peak was cleared */
int stub_install_help(const char *app);   /* copy the shipped help.txt into the sandbox's /share/<app>/ */
extern int    g_malloc_fail;    /* N > 0: the Nth t_malloc from now fails, and all after it */
extern int    g_efault;         /* reads refused for landing in a heap block (the app-bounds rule) */

extern int    g_vars_fail;       /* 1: t_vars_alloc returns NULL */
extern int    g_vars_live;       /* 1 while the shell's variable table is allocated; not in g_live */
void  *t_vars_alloc(size_t n);
void  *t_malloc(size_t n);
void   t_free(void *p);

/* ----- the filesystem: a sandbox directory -------------------------------- */

extern char g_root[256];
const char *real(const char *path, char *buf, size_t n);
int     t_open(const char *path, int flags, ...);
int     t_stat(const char *path, struct stat *st);
int     t_unlink(const char *path);
DIR    *t_opendir(const char *path);
ssize_t t_read(int fd, void *buf, size_t n);

/* ----- the kernel calls the shell makes ------------------------------------ */

#define MAX_ARGS 24
#define MAX_CH 16
typedef struct {
    int  used, pid, instant, ended, code, outlen, outpos, argc, end_after;
    char name[32];
    char argv[MAX_ARGS][64];
    char out[4096];
    char err[256];     /* what the child wrote to fd 2 */
    int  errlen;
    int  bg;           /* a job: Ctrl-C is not for it */
} ch_t;

extern ch_t g_ch[MAX_CH];
extern char g_argv[MAX_ARGS][64];
extern char g_exec_cwd[256];   /* the first line of the args file of the last spawn */
extern int  g_argc;
extern int  g_ext_status;
extern char g_ext_err[256];       /* what the next "ext" child writes to its fd 2 */
extern char g_spawn_env[65536];    /* the environment the last spawn would have inherited, one NAME=value per line */
extern char g_child[64];
extern int  g_spawns;
extern int  g_exited;
extern int  g_exit_code;
extern char g_job_out[2048];
extern int  g_job_outlen;
extern char g_job_err[256];       /* what the next "job" child writes to its fd 2 */
extern int  g_stops[32], g_nstops;
extern int  g_wait_calls;
extern int  g_spawn_fail;
extern int  g_job_end_after;
extern int  g_wait_intr;          /* N > 0: the Nth wait on a running child ends in EINTR, the kernel having stopped it */
extern void (*g_wait_hook)(void);   /* called once, at the next wait on a child: what a command does to the terminal */
extern int  g_kstops;             /* the stops the kernel made that way */
extern int  g_live_at_spawn;
extern int  g_spawn_log[32], g_nlog;
extern char g_spawn_paths[32][128];
extern int  g_next_pid;
extern int  g_launches;           /* duneos_supervisor_launch calls (the detached launch) */
extern char g_launch_path[128];
extern int  g_launch_ok;          /* 1: the launch succeeds and the loader names the app */
extern int  g_last_upstream;      /* the `upstream` argument of the last duneos_child_spawn_piped */
extern int  g_kills[32], g_kill_sigs[32], g_nkills;   /* kill(pid, sig) calls, in order */
extern int  g_select_after;       /* select() has input at this call (1 = the next), 0 never */
extern int  g_select_fail;        /* 1: select() answers -1 */
extern int  g_ppid;               /* what getppid() answers: 1 is the boot context, no parent */
int t_getppid(void);
int t_kill(int pid, int sig);
int t_select(int n, fd_set *r, fd_set *w, fd_set *e, struct timeval *tv);

/* Run when a stub child named "sh" is first waited for: the other side of the
 * hand-off. It gets the child's argv and returns the exit code; what it writes
 * with sh_out lands in the child's output. NULL when there is none. */
extern int (*g_sh_hook)(int argc, char **argv);
extern int  g_sh_hang;            /* 1: the stub child "sh" never ends by itself (a Ctrl-C test) */

/* A Ctrl-C typed on purpose at one point (test_shell_ctrlc). An event is a call of the shell to
 * the kernel: the start and the end of a spawn, a look at a child, an open, a read. The key is typed at event
 * g_key_at and then waits on the line until something looks: g_key_hook, or with none the
 * terminal's owner in a wait that may block (ADR 087), as the kernel does it. */
extern int  g_key_at;             /* N > 0: typed at the Nth event from now */
extern int  g_key;                /* typed, and nobody has looked yet */
extern int  g_key_typed;          /* 1 once typed */
extern int  g_key_reader;         /* 1: a foreground child reads the terminal, and takes the key at once */
extern int  g_key_spawns;         /* g_spawns when it was typed */
extern int  g_key_out;            /* what the operator had seen by then: *g_key_outlen */
extern const int *g_key_outlen;
extern int  g_stuck;              /* the shell waited for ever: every child was ended to let it go */
extern void (*g_key_hook)(void);
void key_event(void);
void key_stop_foreground(void);   /* what the kernel does with the key: the running children, no job */

ch_t *ch_find(int pid);
int   ch_live(void);
void  child_end(int pid, int code);
void  ch_reset(void);
void  shell_stubs_reset(void);

#ifndef SHELL_STUBS_IMPL
#define malloc(n)          t_malloc(n)
#define free(p)            t_free(p)
#define SH_VARS_ALLOC(n)   t_vars_alloc(n)
#define open(...)          t_open(__VA_ARGS__)
#define stat(p, s)         t_stat(p, s)
#define unlink(p)          t_unlink(p)
#define opendir(p)         t_opendir(p)
#define read(f, b, n)      t_read(f, b, n)
#define kill(p, s)         t_kill(p, s)
#define getppid()          t_getppid()
#define select(n, r, w, e, t) t_select(n, r, w, e, t)
#endif

#endif
