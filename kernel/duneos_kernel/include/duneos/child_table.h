#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * The foreground-child records of duneos_child_spawn/wait/stop (SHELL-SPAWN-01,
 * ADR 059): who the child is, who its parent is, how it ended. Pure, so
 * tests/host/test_child_wait.c compiles the shipped source; the supervisor takes
 * its lock around every call and owns the synchronisation objects `ext` points to.
 *
 * Every app launch takes its pid from the same counter (POSIX-05, ADR 066): a
 * foreground child's is its record's, any other launch asks for one. Pid 1 is
 * never given to an app: it names the boot context, the parent an orphan has.
 *
 * A parent has at most DUNEOS_CHILD_PER_PARENT children at a time, from reserve
 * until each code is taken: the stages of one streaming pipeline run together.
 * A child is named by its slot and the slot's generation: a relaunch reuses the
 * slot, so an exit report for an earlier instance finds nothing here.
 */

#define DUNEOS_CHILD_MAX          8
#define DUNEOS_CHILD_PER_PARENT   6
#define DUNEOS_CHILD_EXIT_INTR    130   /* duneos_child_stop: Ctrl-C */
#define DUNEOS_CHILD_EXIT_TERM    143   /* stop by name: kill, stop */
#define DUNEOS_CHILD_EXIT_KILL    137   /* kill(pid, SIGKILL) */

typedef enum {
    DUNEOS_CHILD_FREE,
    DUNEOS_CHILD_RESERVED,   /* reserved, not yet bound to a slot */
    DUNEOS_CHILD_RUNNING,
    DUNEOS_CHILD_EXITED,     /* reaped, code not yet taken */
} duneos_child_state_t;

typedef struct {
    duneos_child_state_t state;
    int                  pid;
    const void          *parent;
    const void          *slot;
    uint32_t             gen;
    int                  stop_code;   /* 0 until a stop is requested */
    bool                 orphan;      /* the parent is gone: nobody reads its output */
    int                  code;
    bool                 forced;      /* the code is a kernel's, not the app's own (POSIX-05) */
    bool                 background;  /* a shell job: it lives past the next command */
    bool                 nonblock0;   /* O_NONBLOCK on its fd 0, the terminal: ends with the child */
    int                  ppid;        /* the parent's pid when it was started */
    void                *ext;         /* the supervisor's, opaque here */
} duneos_child_t;

typedef struct {
    duneos_child_t e[DUNEOS_CHILD_MAX];
    int            next_pid;
    /* The owner's view of the pids its launches that are no child hold; NULL when none. */
    bool         (*pid_in_use)(int pid);
} duneos_child_table_t;

/* The `upstream` argument of duneos_child_spawn_piped that marks the child as a shell
 * job (`cmd &`): no stage feeds it, and it lives past the command that follows, so
 * it never borrows the captured pool (SHELL-RUN-01). Any other value <= 0 means
 * none. */
#define DUNEOS_CHILD_BACKGROUND (-1)

/* Whether a launched child of the table runs out of the captured pool: a
 * foreground child without a pool of its own does; a job does not, which would
 * hold the pool for as long as it lives and refuse every later command it. */
bool duneos_child_wants_cappool(const duneos_child_t *c, bool has_own_pool);

/* What a parent's exit leaves to do: stop the child (`stop`), or release `ext`. */
typedef struct {
    const void *slot;
    uint32_t    gen;
    void       *ext;
    bool        stop;
} duneos_child_gone_t;

void duneos_child_table_init(duneos_child_table_t *t);

/* Pid of the boot context: the parent of an app no app started, or whose parent is gone. */
#define DUNEOS_PID_BOOT 1

/* The next pid: one counter for every launch, never DUNEOS_PID_BOOT, never one a live
 * record or the table's pid_in_use hook still holds. */
int duneos_child_alloc_pid(duneos_child_table_t *t);

/* The pid getppid() answers for the instance whose record is `c` (NULL for an
 * app that is no foreground child): the parent's, or the boot context's once
 * the parent is gone. */
int duneos_child_getppid(const duneos_child_t *c);

/* A fresh record for `parent`: NULL with *err = -EBUSY when the parent already
 * has DUNEOS_CHILD_PER_PARENT, -EMFILE when the table is full. */
duneos_child_t *duneos_child_reserve(duneos_child_table_t *t, const void *parent, int *err);

/* RESERVED -> RUNNING, now naming its slot and generation. */
void duneos_child_bind(duneos_child_t *c, const void *slot, uint32_t gen);

/* A spawn that failed: the record is released. */
void duneos_child_abort(duneos_child_t *c);

/* The RUNNING record of this slot instance, or NULL (a stale generation too). */
duneos_child_t *duneos_child_by_slot(duneos_child_table_t *t, const void *slot, uint32_t gen);

/* Whether `target` is `start` or one of its ancestors: the slot of each running
 * record's parent, resolved by `slot_of_task`, up to the first app that is no
 * foreground child, or whose parent is gone. A `kill` run as a child asks this
 * about the shell that launched it. */
typedef const void *(*duneos_child_slot_of_task_fn)(const void *task, void *ctx);
bool duneos_child_chain_reaches(duneos_child_table_t *t, const void *start, const void *target,
                                duneos_child_slot_of_task_fn slot_of_task, void *ctx);

/* A signal from `caller` to `target`: 0, or -EBUSY when the target is the caller or one of
 * its ancestors, so a `kill` cannot take down the shell that is waiting for it. */
int duneos_child_signal_guard(duneos_child_table_t *t, const void *caller, const void *target,
                              duneos_child_slot_of_task_fn slot_of_task, void *ctx);

/* The parent's child `pid`: NULL when it is not the parent's. */
duneos_child_t *duneos_child_of(duneos_child_table_t *t, const void *parent, int pid);

/* Asks for a stop with `stop_code` (the first request wins). 0 and the child's
 * slot/generation to post the forced exit against, -ECHILD when `pid` is not the
 * parent's, -ESRCH when it is no longer running. */
int duneos_child_request_stop(duneos_child_table_t *t, const void *parent, int pid,
                              int stop_code, const void **slot, uint32_t *gen);

/* kill(): POSIX-04. -EINVAL for a signal other than 0, SIGINT, SIGTERM and
 * SIGKILL; -ESRCH for a pid that is not a running child of `parent` (0 and
 * negative pids included). Signal 0 probes: 0 with *slot NULL. Otherwise the
 * stop is requested with the code 128 + sig, as duneos_child_request_stop. */
int duneos_child_signal(duneos_child_table_t *t, const void *parent, int pid, int sig,
                        const void **slot, uint32_t *gen);

/* The same for a stop by name, which knows the slot but not the parent. True when
 * the slot instance is a foreground child (marked), false when it is a service. */
bool duneos_child_mark_stop_slot(duneos_child_table_t *t, const void *slot, uint32_t gen,
                                 int stop_code);

/* The supervisor reaped the slot instance with `code`. True when it was a
 * foreground child; *release is then set when the record is gone with no one
 * left to take the code (orphan) and `ext` must be released by the caller.
 * *final is the code a parent will see: the stop code if one was requested. */
bool duneos_child_finish(duneos_child_table_t *t, const void *slot, uint32_t gen, int code,
                         int *final, void **ext, bool *release);

/* The same, saying whether the end was the kernel's (`forced`: stack overflow,
 * CPU exception, app watchdog) and recording it with the code. A requested
 * stop is forced too. The shell's duneos_child_wait still reports the code only. */
bool duneos_child_finish_ex(duneos_child_table_t *t, const void *slot, uint32_t gen, int code,
                            bool forced, int *final, void **ext, bool *release);

/* 0 and the code once the child is reaped (the record is released, so the code is
 * delivered once), -EAGAIN while it runs, -ECHILD when it is not the parent's. */
int duneos_child_take(duneos_child_table_t *t, const void *parent, int pid, int *code,
                      void **ext);

/* The same, with how the child ended: *forced is true for a kernel's end (the
 * code is then 128 + a signal or one of DUNEOS_EXIT_*), false for the app's own. */
int duneos_child_take_ex(duneos_child_table_t *t, const void *parent, int pid, int *code,
                         bool *forced, void **ext);

#define DUNEOS_WNOHANG 1   /* the value of PicoLibc's WNOHANG, which the app side uses */

/* waitpid() over the parent's own children: `pid` > 0 names one, -1 any.
 * 0 with *reaped the pid (> 0) and its code/forced/ext (the record is
 * released, so the status is delivered once), or 0 with *reaped 0 when WNOHANG
 * found a child still running. -EAGAIN when it must wait for one (no WNOHANG),
 * -ECHILD when the parent has no such child, -EINVAL for pid 0 or < -1 or an
 * option other than DUNEOS_WNOHANG. */
int duneos_child_reap(duneos_child_table_t *t, const void *parent, int pid, int options,
                      int *reaped, int *code, bool *forced, void **ext);

/* The parent was reaped: its records are released or orphaned. Fills `out`
 * (at least DUNEOS_CHILD_MAX entries) and returns how many. */
int duneos_child_parent_gone(duneos_child_table_t *t, const void *parent,
                             duneos_child_gone_t *out);

/* Where a task stands against the terminal of `owner`, the shell that claimed it (ADR 087).
 * The foreground is the owner's running children that are not jobs, and their own non-job
 * children; a job and what it started are never in it. */
typedef enum {
    DUNEOS_CHILD_ROLE_NONE,      /* no child record: a service, the boot context */
    DUNEOS_CHILD_ROLE_OWNER,
    DUNEOS_CHILD_ROLE_FG,
    DUNEOS_CHILD_ROLE_JOB,
    DUNEOS_CHILD_ROLE_FOREIGN,   /* a child of another shell */
} duneos_child_role_t;

duneos_child_role_t duneos_child_role(duneos_child_table_t *t, const void *owner,
                                      const void *caller_task,
                                      duneos_child_slot_of_task_fn slot_of_task, void *ctx);

typedef struct {
    const void *slot;
    uint32_t    gen;
} duneos_child_ref_t;

/* The running records in the foreground of `owner`, at most DUNEOS_CHILD_MAX, into `out`. */
int duneos_child_foreground(duneos_child_table_t *t, const void *owner,
                            duneos_child_slot_of_task_fn slot_of_task, void *ctx,
                            duneos_child_ref_t *out);

/* The shell's args file and the name a child of pid `pid` is served for it.
 * Both opens an app can reach (libdune's through the API table and the symbol
 * table's) go through duneos_child_args_open_path. */
#define DUNEOS_CHILD_ARGS_BASE "/tmp/.exec_args"
void duneos_child_args_name(int pid, char *out, size_t n);
/* `path` as `pid` must open it: the per-child name for the args file, else
 * `path` itself (copied to nothing — the return is the pointer to use). */
const char *duneos_child_args_open_path(const char *path, int pid, int flags, char *out, size_t n);
