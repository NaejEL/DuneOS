#pragma once

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/*
 * POSIX-05 (ADR 066): the pure decisions behind posix_spawn and waitpid — the
 * status word, the argument block, the standard-stream plan a set of file
 * actions makes, the path posix_spawnp searches. No I/O and no task state, so
 * tests/host compiles the shipped source; the supervisor does the opens, the
 * launch and the waits.
 */

/* ----- the status word waitpid reports ------------------------------------ */

/* The signal a kernel's end of an app stands for: 130 SIGINT, 143 SIGTERM, 137
 * SIGKILL, 125 (the app watchdog) SIGKILL, 126 (stack overflow) and 127 (CPU
 * exception) SIGSEGV. Any other value SIGKILL. */
int duneos_exit_signal(int code);

/* The status in the encoding of PicoLibc's <sys/wait.h>: an app's own exit
 * code is (code & 0xff) << 8 (WIFEXITED, WEXITSTATUS), a kernel's end carries
 * the signal in the low bits (WIFSIGNALED, WTERMSIG). The call decides from
 * `forced`, never from the value: exit(127) is not a crash. */
int duneos_wait_status(int code, bool forced);

/* The errno of staging a child's args file in /tmp: a full /tmp (16 files) or
 * fd table is a limit that lifts when something ends, which posix_spawn says
 * EAGAIN, never ENOSPC. */
int duneos_spawn_stage_errno(int rc);

/* The exit an app posts after its own CPU exception (slot marked crashed, code
 * 127) is the kernel's end, not the app's: a status reports it as SIGSEGV. An
 * app that merely calls exit(127) is not. */
bool duneos_exit_is_kernel_end(int code, bool crashed);

/* ----- the argument block ------------------------------------------------- */

#define DUNEOS_SPAWN_CWD "/sd"   /* the working directory line, as duneos_bin_args_raw's fallback */

/* Most the child reads: its buffer is DUNEOS_EXEC_ARGS_BUF_SIZE, one byte kept
 * for the terminator. */
#define DUNEOS_SPAWN_ARGS_MAX 511

/* `argv` (a NULL-terminated array with at least argv[0]) in the format
 * duneos_bin_args_raw reads: cwd, argc, one entry per line. 0 and *len;
 * -EINVAL for a NULL or empty argv, a NULL entry before the end, or a line
 * break inside the cwd or an entry; -E2BIG when the block would pass
 * DUNEOS_SPAWN_ARGS_MAX or `cap`. */
int duneos_spawn_args_encode(const char *cwd, char *const *argv, char *out, size_t cap,
                             size_t *len);

/* ----- the standard streams of a child ------------------------------------ */

/* Only fds 0, 1 and 2 can be a target: the fd table is global (ADR 062), so a
 * per-child route is the one thing a file action can set. */
#define DUNEOS_SPAWN_FDS      3
#define DUNEOS_SPAWN_PATH_MAX 128

#define DUNEOS_SPAWN_ACT_OPEN  1
#define DUNEOS_SPAWN_ACT_DUP2  2
#define DUNEOS_SPAWN_ACT_CLOSE 3

/* One file action, as libdune hands them to the kernel. */
typedef struct {
    int         kind;    /* DUNEOS_SPAWN_ACT_* */
    int         fd;      /* the target */
    int         src;     /* DUP2: the fd to copy */
    int         oflag;   /* OPEN */
    int         mode;    /* OPEN */
    const char *path;    /* OPEN: NUL-terminated, in the app */
} duneos_spawn_action_t;

/* 0, -EBADF for a target other than 0 to 2 (or a negative source), -EINVAL for
 * an unknown kind or an OPEN with no path, -ENAMETOOLONG for a path of
 * DUNEOS_SPAWN_PATH_MAX or more. Inline: libdune checks a target when the
 * action is added, the kernel again when it is applied. */
static inline int duneos_spawn_action_check(const duneos_spawn_action_t *a)
{
    if (!a) return -EINVAL;
    switch (a->kind) {
    case DUNEOS_SPAWN_ACT_OPEN:
        if (a->fd < 0 || a->fd >= DUNEOS_SPAWN_FDS) return -EBADF;
        if (!a->path || !a->path[0]) return -EINVAL;
        if (strnlen(a->path, DUNEOS_SPAWN_PATH_MAX) >= DUNEOS_SPAWN_PATH_MAX)
            return -ENAMETOOLONG;
        return 0;
    case DUNEOS_SPAWN_ACT_DUP2:
        if (a->fd < 0 || a->fd >= DUNEOS_SPAWN_FDS || a->src < 0) return -EBADF;
        return 0;
    case DUNEOS_SPAWN_ACT_CLOSE:
        if (a->fd < 0 || a->fd >= DUNEOS_SPAWN_FDS) return -EBADF;
        return 0;
    default:
        return -EINVAL;
    }
}

#define DUNEOS_STDIO_DEFAULT (-1)   /* what the child reads or writes today */
#define DUNEOS_STDIO_CLOSED  (-2)   /* reads 0, writes -1/EBADF */
#define DUNEOS_STDIO_STDOUT  (-3)   /* fd 2 only: follows the child's default fd 1 */

typedef struct {
    int  kind;                       /* 0 unused, DUNEOS_SPAWN_ACT_OPEN or _DUP2 */
    int  src;                        /* DUP2: the parent's fd to copy */
    int  oflag;
    int  mode;
    char path[DUNEOS_SPAWN_PATH_MAX];
} duneos_stdio_file_t;

/* Where each of fds 0 to 2 goes: map[fd] is a DUNEOS_STDIO_* value or the index
 * of a file[] entry. Two fds can name one entry (adddup2(1, 2)): the child
 * opens it once and the two share the offset. */
typedef struct {
    int8_t              map[DUNEOS_SPAWN_FDS];
    duneos_stdio_file_t file[DUNEOS_SPAWN_FDS];
} duneos_stdio_plan_t;

void duneos_stdio_plan_init(duneos_stdio_plan_t *p);

/* Applies one action. `holds(fd, ctx)` says whether the caller holds the fd a
 * DUP2 copies (an fd above 2); false is -EBADF. The errors of
 * duneos_spawn_action_check, and nothing is changed when one is returned. */
int duneos_stdio_plan_apply(duneos_stdio_plan_t *p, const duneos_spawn_action_t *a,
                            bool (*holds)(int fd, void *ctx), void *ctx);

/* The actions in order, from a fresh plan. */
int duneos_stdio_plan_build(duneos_stdio_plan_t *p, const duneos_spawn_action_t *acts, int n,
                            bool (*holds)(int fd, void *ctx), void *ctx);

/* 0, or -EACCES when `perms` (the child's manifest) do not allow an OPEN of the
 * plan, decided as an open by the child would be (ADR 046, 047). */
int duneos_stdio_plan_check(const duneos_stdio_plan_t *p, uint32_t perms);

/* True when the plan changes nothing. */
bool duneos_stdio_plan_is_default(const duneos_stdio_plan_t *p);

/* What libdune hands the kernel for one posix_spawn call. */
typedef struct {
    uint32_t                     flags;       /* DUNEOS_SPAWN_SEARCH */
    int                          attr_flags;  /* the attribute's flags: only 0 is accepted */
    char *const                 *argv;
    char *const                 *envp;        /* NULL: the parent's environment is inherited */
    const duneos_spawn_action_t *actions;
    int                          n_actions;
} duneos_spawn_req_t;

/* ----- posix_spawnp ------------------------------------------------------- */

#define DUNEOS_SPAWN_SEARCH 0x1u   /* the request's `file` is a name to search for */

/* What a bare name is searched in when the caller's environment has no PATH: the
 * loader's scan order, and the shell's default $PATH. */
#define DUNEOS_SPAWN_DEFAULT_PATH "/bin:/sd/bin:/sd/apps"

/* The value of PATH in one environment entry ("PATH=...") or in a NULL-terminated
 * environment; NULL when there is none. */
const char *duneos_spawn_path_entry(const char *entry);
const char *duneos_spawn_path_of(char *const *env);

/* A name without '/' is looked for in the directories of `path` (the caller's
 * PATH; NULL or empty is DUNEOS_SPAWN_DEFAULT_PATH), in order, with the .dap
 * suffix unless it has one (.dap or .elf). `exists(path, ctx)` says whether a
 * candidate is a file. A name with '/' is the path itself. 0 and `out`, -ENOENT
 * when no candidate exists, -ENAMETOOLONG, -EINVAL for an empty name. */
int duneos_spawn_resolve(const char *file, bool search, const char *path,
                         bool (*exists)(const char *path, void *ctx), void *ctx, char *out,
                         size_t cap);

/* ----- refusals ----------------------------------------------------------- */

/* The first reason posix_spawn refuses before looking at the program, as an
 * errno (positive, POSIX): EPERM for a caller that is not an app's main task or
 * runs captured, EINVAL for attribute flags other than 0. 0 when none. */
int duneos_spawn_admit(bool is_app_task, bool captured, int attr_flags);

/* A kernel -errno of the spawn as the -errno posix_spawn returns: -EBUSY and
 * -EMFILE (the caller's six, or the table's eight) are -EAGAIN. */
int duneos_spawn_errno(int kernel_rc);
