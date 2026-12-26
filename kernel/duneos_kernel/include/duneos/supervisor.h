#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <pthread.h>
#include <time.h>
#include <setjmp.h>
#include "duneos/abi.h"
#include "duneos/slot_info.h"
#include "duneos/spawn_core.h"
#include "duneos/fs_perm.h"
#include "duneos/supervisor_policy.h"
#include "duneos/shellpipe.h"

/*
 * DuneOS app supervisor.
 *
 * The supervisor manages the lifecycle of running apps:
 *   1. duneos_supervisor_init()    — create supervisor task and queues
 *   2. duneos_supervisor_launch()  — load + start an app as a FreeRTOS task
 *   3. duneos_supervisor_wait_all() — block until all apps have exited
 *
 * duneos_exit() calls duneos_supervisor_app_exited(), which suspends the app
 * task; the supervisor deletes it, then unloads the ELF sections.
 *
 * App-to-app messaging is a simple per-app mailbox queue:
 *   duneos_send(dest, data, len) — non-blocking; drops if mailbox full
 *   duneos_recv(msg, timeout_ms) — blocks up to timeout_ms
 *
 * All functions are safe to call from any task context after init.
 */

/* App slots are allocated dynamically (a grow-only pool) — the number of
 * concurrent apps is limited only by RAM, not by a fixed count. This value is a
 * soft hint used to size the exit queue/semaphore and the default `list_slots`
 * buffer; it is NOT a hard cap on running apps. */
#define DUNEOS_MAX_RUNNING_APPS  16
#define DUNEOS_MAILBOX_DEPTH     8
#define DUNEOS_MSG_DATA_MAX      64
#define DUNEOS_PATH_MAX          128     /* max length for stored service paths */

#define DUNEOS_APP_DEFAULT_STACK 8192   /* bytes — overridden by manifest stack_size */
#define DUNEOS_APP_TASK_PRIORITY 2      /* tskIDLE_PRIORITY + 2 */

/* Special exit codes set by the kernel when killing an app abnormally */
#define DUNEOS_EXIT_CRASHED    127  /* CPU exception (load/store prohibited, illegal, div/0) */
#define DUNEOS_EXIT_STACK_OVF  126  /* FreeRTOS stack overflow detection */
#define DUNEOS_EXIT_WDT        125  /* Software watchdog timeout */

typedef struct {
    char   data[DUNEOS_MSG_DATA_MAX];
    size_t len;
    char   sender[DUNEOS_APP_NAME_MAX];
} duneos_msg_t;

/*
 * Loader operations registered by duneos_loader at init time.
 * This breaks the circular dependency: duneos_kernel does not include
 * duneos/loader.h, but the supervisor still calls loader functions at runtime.
 */
typedef int (*duneos_load_fn_t)(const char *path, duneos_app_t **out);
typedef int (*duneos_run_fn_t)(duneos_app_t *app);
typedef void      (*duneos_unload_fn_t)(duneos_app_t *app);
typedef const duneos_app_manifest_t *(*duneos_get_manifest_fn_t)(const duneos_app_t *app);
typedef void (*duneos_get_data_pool_fn_t)(const duneos_app_t *app,
                                          uintptr_t *base, size_t *size);
/* Exec-pool diagnostics (ADR 008): report the app exec pool's used/size so the
 * kernel can surface it without including loader.h. With iram set, only the IRAM-only
 * part of the pool (the plain ESP32; zero elsewhere), the part that holds no 8-bit RAM. */
typedef void      (*duneos_exec_pool_stats_fn_t)(size_t *used, size_t *size, bool iram);

/* MEM-01: what one load took, for the supervisor's `launch mem:` line. The
 * transient peak is computed from the sizes the loader held at once, not read
 * from the allocator. */
typedef struct {
    size_t exec_bytes;
    size_t data_bytes;
    size_t transient_peak;
    bool   data_in_psram;
} duneos_load_stats_t;
typedef void (*duneos_get_load_stats_fn_t)(const duneos_app_t *app,
                                           duneos_load_stats_t *out);
/* POSIX-04: where the app keeps its `environ` pointer (a char ***), or NULL. */
typedef void *(*duneos_get_environ_fn_t)(const duneos_app_t *app);

typedef struct {
    duneos_load_fn_t             load;
    duneos_run_fn_t              run;
    duneos_unload_fn_t           unload;
    duneos_get_manifest_fn_t     get_manifest;
    duneos_get_data_pool_fn_t    get_data_pool;
    duneos_exec_pool_stats_fn_t  exec_pool_stats;   /* may be NULL */
    /* Binds fd 1 to /dev/shellpipe (SHELL-02 probe/heal/refuse). 0 or -errno. */
    int                        (*bind_stdout)(void);   /* may be NULL */
    duneos_get_load_stats_fn_t   get_load_stats;    /* may be NULL */
    duneos_get_environ_fn_t      get_environ;       /* may be NULL */
} duneos_loader_ops_t;

/* An architecture's fault handler asks where the faulting app's task goes on; NULL when no app is at fault. */
void (*duneos_supervisor_fault_exit(uint32_t cause, uint32_t pc))(void);

/* Called by duneos_loader_init() before any supervisor_launch() */
void duneos_supervisor_register_loader(const duneos_loader_ops_t *ops);

/*
 * App memory arena (ADR 008/025). The supervisor reserves one contiguous DRAM
 * block at boot and serves every per-app backing allocation from it — data
 * pool, task stack, per-app heap pool — so apps get contiguous memory isolated
 * from the WiFi/system heap churn. The loader uses these for the app data pool;
 * the supervisor uses them for stack and heap pool. Each falls back to the
 * general internal heap when the arena is absent (PSRAM boards / disabled) or
 * exhausted, so callers never need to special-case it.
 */
void *duneos_supervisor_arena_alloc(size_t size);
void *duneos_supervisor_arena_aligned_alloc(size_t align, size_t size);
void  duneos_supervisor_arena_free(void *ptr);

/* MEM-01: the figures an `alloc failed` line quotes. HEAP and PSRAM are the
 * kernel's internal and external heaps; ARENA is the app arena (0 when absent). */
typedef enum {
    DUNEOS_MEMSRC_HEAP,
    DUNEOS_MEMSRC_ARENA,
    DUNEOS_MEMSRC_PSRAM,
} duneos_memsrc_t;
size_t duneos_supervisor_mem_largest(duneos_memsrc_t src);
size_t duneos_supervisor_mem_free(duneos_memsrc_t src);

/* Start the supervisor (call once from app_main before any launch).
 * Returns 0 on success, -errno on failure (ADR 001). */
int duneos_supervisor_init(void);

/* Load path and start it as a new FreeRTOS task. Non-blocking.
 * Returns 0 on success, -errno on failure (ADR 001). */
int duneos_supervisor_launch(const char *path);

/* Like duneos_supervisor_launch() but attaches a restart policy to the slot.
 * Returns 0 on success, -errno on failure (ADR 001). */
int duneos_supervisor_launch_policy(const char *path,
                                     duneos_restart_policy_t policy);

/* Called by duneos_exit() from within an app task (and by the task wrapper) */
void duneos_supervisor_app_exited(int code);

/* Open-fd tracking — called by the open/close/dup/socket syscall wrappers
 * (symbols.c + api.c). The supervisor closes any fd still tracked when the
 * app's task ends, so a crashing app cannot exhaust the VFS/devfs fd pools.
 * No-ops for fds 0-2 and for callers that are not app tasks. */
void duneos_supervisor_track_fd(int fd);
void duneos_supervisor_untrack_fd(int fd);
/* Marks an open directory stream as the calling instance's, so it is closed when the
 * instance (or the captured run) ends. Call it inside the kernel I/O section of the opendir. */
void duneos_supervisor_track_dir(void *dir);

/*
 * ADR 016 — true if the calling task is currently inside a captured-mode app
 * run (a captured shell command and similar). When true, the calling app shares the
 * shell's task; spawning threads or calling pthread_create here would leave
 * the thread running in the shell's task after the captured app unwinds via
 * longjmp, corrupting it. Used by the kernel's pthread_create wrapper to
 * refuse the call cleanly in that context.
 *
 * Safe to call from any task. Another task's captured run does not make it
 * true (EXIT-01): the same decision is what lets duneos_exit() unwind.
 */
bool duneos_supervisor_captured_active(void);

/*
 * Filesystem permissions at call time (PERM-01 ADR 046, PERM-02 ADR 047):
 * duneos_fs_perm_needed() checked against the calling task's effective
 * permissions. Those are, in order: the captured app's manifest on the task
 * that runs it (the host's own permissions are not added in), the task's slot
 * manifest, then the manifest of the app that created the thread through
 * duneos_supervisor_pthread_create(). A task with none of these holds no
 * permission, so it can neither read nor write outside the exempt device
 * nodes. Returns 0, or -EACCES after one klog_w line naming the app, the
 * operation, the path and the missing bits, or "unmapped device" for a /dev
 * node ADR 047's table does not list (PERM-03). Never sets errno.
 */
int duneos_supervisor_fs_permit(duneos_fs_op_t op, const char *path, int flags);

/* The "spidev<B>.<C>" node libdisp draws through on a board whose display is driven from
 * userspace (drv_spi names it at registration); a slot holding an fd on it counts as the app
 * on screen, as one holding /dev/fb<N> does. */
void duneos_supervisor_set_display_node(const char *name);

/*
 * The same attribution for one call that needs `perm` bits at call time (the
 * interface-changing ioctls: DUNEOS_PERM_NET_ADMIN, ADR 079). 0, or -EPERM after
 * one klog_w line naming the app, `what` and the missing bits. Never sets errno.
 */
int duneos_supervisor_perm_permit(uint32_t perm, const char *what);

/*
 * Who the calling task acts for, the one rule behind fs_permit and perm_permit:
 * a captured run by its own manifest, an app's slot task by its manifest, a
 * thread by its creator's. Kernel-internal, not exported. 0 with `perms` and
 * `name` set, or -ESRCH for a task no app owns (perms 0, name the task's own).
 */
int duneos_supervisor_current_owner(uint32_t *perms, const char **name);

/*
 * The loader's captured run, on the task running it (ADR 016, EXIT-01):
 *
 *   acquire — 0 when the calling task now holds the one captured run,
 *             -EBUSY when another task holds it, -EDEADLK when the caller
 *             already does (nested runs are forbidden), -EPERM when the
 *             caller is not an active app slot's task (SUP-02: only a slot
 *             task's deletion reaps the run, so a thread must never hold it).
 *             Never blocks.
 *   enter / leave — bracket the app body. `m` and `checkpoint` must stay
 *             valid until leave; duneos_exit() on this task longjmps to
 *             `checkpoint` with value 1.
 *   release — gives the run up; call it once per successful acquire.
 *   exit_code — the calling task's last captured exit code (0 when the body
 *             returned without duneos_exit). Another task's run never
 *             changes it.
 *
 * When the supervisor deletes a host task mid-run, it drops that run itself.
 */
int  duneos_supervisor_captured_acquire(void);
void duneos_supervisor_captured_enter(const duneos_app_manifest_t *m,
                                      jmp_buf *checkpoint);
void duneos_supervisor_captured_leave(void);
void duneos_supervisor_captured_release(void);
int  duneos_supervisor_captured_exit_code(void);

/* pthread_create() whose thread inherits the caller's effective permissions.
 * Returns pthread_create()'s positive errno convention. */
int duneos_supervisor_pthread_create(pthread_t *t, const pthread_attr_t *attr,
                                     void *(*fn)(void *), void *arg);

/* POSIX-03: the thread calls of an app. A task a slot runs (an app's main
 * task, or the shell hosting a captured run) is not an ESP-IDF pthread, which
 * the raw calls assume; these answer for it. All but _self return the pthread
 * errno convention. */

/* True when the calling task is the one an app slot runs. */
bool duneos_supervisor_in_app_task(void);

/* pthread_self() that answers for an app's main task instead of asserting:
 * the task handle, never equal to a thread's id. */
pthread_t duneos_supervisor_pthread_self(void);

/* pthread_join(): the wait is a safe point for an app's main task, so a stop
 * completes while it waits for a thread that never ends. */
int duneos_supervisor_pthread_join(pthread_t t, void **ret);

int duneos_supervisor_pthread_detach(pthread_t t);

/* pthread_exit(): on an app's main task it ends the instance with code 0,
 * like a return from app_main; on a thread it ends the thread. */
void duneos_supervisor_pthread_exit(void *value) __attribute__((noreturn));

/* POSIX-03: semaphore waits that complete a pending stop. `sem` is a sem_t *
 * (api.h spells it void *). Defined in symbols.c, which exports them. */
int duneos_sem_wait(void *sem);
int duneos_sem_timedwait(void *sem, const struct timespec *abstime);

/* POSIX-04 (ADR 064): signals are stop requests delivered at safe points. */

typedef void (*duneos_signal_dispatch_t)(int sig);

/* The safe point. A pending stop either ends the app, or runs the handler the
 * app registered; true when a signal was delivered here, so the call the app is
 * in returns its EINTR form. Never runs a handler on any task but an app's own. */
bool duneos_supervisor_signal_point(void);

/* The same, from inside pthread_cond_wait / pthread_cond_timedwait: when the stop
 * ends the caller (the app, or a thread the reap asked to leave) `mutex`, which
 * the caller holds by contract, is unlocked first. A signal delivered here
 * returns with it still held, as POSIX requires. */
bool duneos_supervisor_signal_point_cond(pthread_mutex_t *mutex);

/* An app tells the kernel which signals its table catches and ignores, and the
 * one function that runs a handler. 0, -EPERM in a captured run or from a task
 * of no app, -EINVAL for a mask naming SIGKILL, SIGSTOP or no signal. */
int duneos_signal_register(duneos_signal_dispatch_t dispatch, uint32_t caught,
                           uint32_t ignored);

/* kill(): 0, or -1 with errno (ESRCH, EINVAL, EAGAIN). Children of the caller
 * only; 0, SIGINT, SIGTERM and SIGKILL. */
int duneos_kill(int pid, int sig);

/* pause(): -1/EINTR after the first signal delivered. */
int duneos_pause(void);

/*
 * Processes the nommu way (POSIX-05, ADR 066). Every launch has a pid from one
 * counter; pid 1 names the boot context and is never an app's.
 *
 * duneos_getpid: the calling app's pid (a thread of it answers the same).
 * duneos_getppid: its parent's pid, 1 when it has no spawning parent or the
 * parent is gone.
 */
int duneos_getpid(void);
int duneos_getppid(void);

/* waitpid(): the pid reaped, 0 when WNOHANG found its child still running, or
 * -1 with errno (ECHILD, EINVAL, EINTR, EFAULT). `pid` is a child of the caller
 * or -1 for any; `options` is 0 or WNOHANG. *status is PicoLibc's <sys/wait.h>
 * encoding; NULL is accepted. */
int duneos_waitpid(int pid, int *status, int options);

/* posix_spawn(): 0 with *pid, or -errno (EAGAIN, ENOENT, EPERM, EINVAL, E2BIG,
 * EACCES, EBADF, ENOMEM...). The child is a foreground child of the caller: its
 * own task, stack and manifest; its standard output goes where the caller's
 * goes unless the actions say otherwise. */
int duneos_spawn(int *pid, const char *file, const duneos_spawn_req_t *req);

/* The standard streams of a spawned child: before a read or write of fd 0, 1 or
 * 2 the calling task asks where it goes. 0 with *fd perhaps replaced, 1 for the
 * end of a closed stream (reads), -EBADF for a write to one. */
int duneos_supervisor_child_stdio(int *fd, bool is_write);

/* Block until every launched app has exited and no restart is pending */
void duneos_supervisor_wait_all(void);

/*
 * Foreground children (SHELL-SPAWN-01, ADR 059): a shell runs each command as
 * a child in its own task and waits for it.
 *
 * duneos_child_spawn starts `path` as the foreground child of the calling slot
 * task: its own task, its stack from its own manifest, its own permissions.
 * fd 1 is bound to /dev/shellpipe first. *pid names the child to the two calls
 * below. 0 or -errno: -EPERM when the caller is not a slot task, -EBUSY when it
 * already has DUNEOS_CHILD_PER_PARENT live children, -EMFILE when the table is full, the loader's
 * or the launch's error otherwise.
 */
int duneos_child_spawn(const char *path, int *pid);

/*
 * The stage of a streaming pipeline: like duneos_child_spawn, and
 *   pipe_out != 0  the child's stdout feeds a bounded buffer (512 B) instead of
 *                  the parent: nothing reaches duneos_child_wait's sink;
 *   upstream > 0   the child's /dev/shellpipe reads that buffer — the stdout of
 *                  `upstream`, an earlier child of the caller spawned with
 *                  pipe_out, still running or not — until its writer ends.
 * A writer blocks while the buffer is full and its reader runs; once the reader
 * has ended, its writes are dropped. -EINVAL when `upstream` has no pipe, -ECHILD
 * when it is not the caller's.
 *   upstream == -1  (DUNEOS_CHILD_BACKGROUND) the child is a shell job: nothing feeds
 *                  it, and with no heap_size it uses the kernel heap, never the
 *                  captured pool the foreground children share.
 */
int duneos_child_spawn_piped(const char *path, int *pid, int upstream, int pipe_out);

/* The exec-args file a foreground child opens under DUNEOS_EXEC_ARGS_PATH is its
 * own: the path to open in its place when the calling task is one (in `out`),
 * else `path` unchanged. */
const char *duneos_supervisor_child_args_open(const char *path, int flags, char *out, size_t n);

/* Passes the bytes the child wrote to fd 1 to `sink`, on the calling task, and
 * returns 0 with *code only once the child is fully reaped (task deleted, data
 * pool unloaded, heap or pool returned, fds closed). -ETIMEDOUT when
 * `timeout_ms` elapsed with the child still running (the output seen so far has
 * been delivered; call again), -ECHILD when `pid` is not the caller's child.
 * UINT32_MAX waits without a bound. Event driven: no polling of the running
 * count. */
int duneos_child_wait(int pid, int *code, duneos_shell_sink_fn sink, void *ctx,
                      uint32_t timeout_ms);

/* LINUX-01: duneos_child_wait with the child's fd 2 told apart. What it wrote to
 * fd 2 goes to `err_sink`; with a NULL `err_sink` it goes to `sink` with the rest,
 * which is what duneos_child_wait does. */
int duneos_child_wait_err(int pid, int *code, duneos_shell_sink_fn sink, void *ctx,
                          duneos_shell_sink_fn err_sink, void *err_ctx, uint32_t timeout_ms);

/* Forced stop of the caller's own child: its code is then 130. 0 once queued,
 * -ECHILD when `pid` is not the caller's child, -ESRCH when it already ended. */
int duneos_child_stop(int pid);

/* Current number of live app tasks */
int duneos_supervisor_running_count(void);

/* Block until s_active_count drops to <= target_count. Uses a counting
 * semaphore signalled once per processed exit — no busy-wait, no missed
 * events. Typical caller: a shell that just launched an app and wants
 * to wait until that app (and only that app) exits. Pass the pre-launch
 * running count as target_count.                                         */
void duneos_supervisor_wait_for_completion(int target_count);

/* Fill out[] with up to count slot snapshots; returns number of entries filled.
 * Running services come first, so a short buffer never loses one to a stopped
 * entry. */
int duneos_supervisor_list_slots(duneos_slot_info_t *out, int count);

/*
 * SVC-01. Stop the running service `name`: it is torn down like a forced exit
 * and not relaunched whatever its policy, and its path and policy are kept,
 * in RAM only, for duneos_supervisor_start_by_name(). Returns 0 once queued,
 * -EINVAL for a NULL or empty name, -ENOENT when no running slot has that
 * name, -EBUSY when that slot is the caller's own (a shell stopping itself),
 * -EAGAIN when that slot is still loading and has no task yet.
 */
int duneos_supervisor_stop_by_name(const char *name);

/*
 * kill(1): deliver `sig` (0, SIGINT, SIGTERM or SIGKILL) to the running app whose pid
 * is `pid`, whoever started it. The app ends at its next safe point and its restart
 * policy applies as for any exit; a foreground child's parent sees 128 + sig. Returns 0,
 * -EINVAL for another signal, -ESRCH when no running app has that pid, -EBUSY when the
 * target is the caller or one of its ancestors, -EAGAIN while it is still loading.
 */
int duneos_supervisor_signal_pid(int pid, int sig);

/*
 * Relaunch the service `name` stopped since boot, with the path and policy it
 * had. Returns 0, -EINVAL for a NULL or empty name, -EALREADY when it is
 * running, -ENOENT when it was never stopped, -ENOMEM or -EIO when the launch
 * fails (the stopped record is then kept).
 */
int duneos_supervisor_start_by_name(const char *name);

/*
 * Per-app memory snapshot for a `ps`-style view: what each running app *reserves*
 * vs what it *really uses*. stack_used is the peak (high-water) since the task
 * started; heap_used is what's currently allocated in the app's per-app heap
 * pool. The gap between reserved and used is wasted RAM to reclaim (right-size
 * the manifest stack_size / heap_size).
 */
typedef struct {
    char     name[DUNEOS_APP_NAME_MAX];
    uint32_t data_size;     /* data pool (.data/.bss/.rodata)          */
    uint32_t stack_size;    /* reserved task stack                      */
    uint32_t stack_used;    /* peak stack use (reserved − high-water)   */
    uint32_t heap_size;     /* reserved per-app heap pool (0 if none)   */
    uint32_t heap_used;     /* currently allocated in the heap pool     */
} duneos_proc_mem_t;

/* Fill out[] with up to count per-app memory snapshots; returns entries filled. */
int duneos_supervisor_list_mem(duneos_proc_mem_t *out, int count);

/* What /proc/<pid>/status reads. Kernel-only: no app array holds it, so it may grow. */
typedef struct {
    char                    name[DUNEOS_APP_NAME_MAX];
    bool                    active;
    duneos_restart_policy_t restart_policy;
    uint32_t                restart_count;
    int                     pid;
} duneos_proc_info_t;

/* /proc's walk, with no table to bound: the smallest pid above `after` that a running app
 * holds, or -1 when there is none; and the snapshot of the app holding `pid` (0, or -ESRCH).
 * Each call takes the slot lock for its own duration and keeps nothing between calls. */
int duneos_supervisor_next_pid(int after);
int duneos_supervisor_pid_info(int pid, duneos_proc_info_t *info, duneos_proc_mem_t *mem);

/*
 * Navigation-stack handoff (ADR 031). The calling app registers child_path as
 * its successor and then exits (duneos_exit): the supervisor frees the caller,
 * launches child_path in its place, and relaunches the caller when the child
 * exits. Lets a parent (launcher / shell) hand the device — and its RAM — to a
 * child without staying resident. Returns 0, or -1 if not called from an app
 * slot. The caller MUST exit shortly after for the handoff to take effect.
 */
int duneos_supervisor_chain(const char *child_path);

/*
 * Force-kill and relaunch the named slot regardless of its restart policy.
 * Returns 0 once the forced exit is queued, -EINVAL for a NULL or empty name,
 * -ENOENT when no running slot has that name (a stopped service included),
 * -EAGAIN when that slot is still loading and has no task yet. On refusal
 * nothing is queued or changed. The caller's own slot is accepted.
 */
int duneos_supervisor_restart_by_name(const char *name);

/*
 * Signal that this service has finished initialisation and is ready.
 * Logs the event; future phases will use this to unblock dependent services.
 * Safe to call from any app task after duneos_supervisor_init().
 */
void duneos_service_ready(void);

/*
 * Exit observer (Phase 25.4) — set a callback that fires whenever an app
 * exits. The init system uses this to release services that were waiting
 * for a predecessor via `after:` in init.yaml. Only one observer at a
 * time; calling with NULL clears it. Called from the supervisor task —
 * keep work short (no blocking primitives on s_lock).
 */
typedef void (*duneos_exit_observer_fn)(const char *name, int code);
void duneos_supervisor_set_exit_observer(duneos_exit_observer_fn fn);

/* Send a message to the named app's mailbox. 0=ok, -1=error/full/not found */
int duneos_send(const char *dest, const void *data, size_t len);

/* Receive a message from this app's mailbox. Returns bytes received or -1 */
int duneos_recv(duneos_msg_t *out, uint32_t timeout_ms);

/* -------------------------------------------------------------------------
 * Phase 20 — Memory hardening API
 * ---------------------------------------------------------------------- */

/*
 * Allocate/free from the calling app's per-app heap (manifest heap_size > 0).
 * Falls back to the global heap when no per-app heap is configured.
 * Safe to call from any app task context.
 */
void *duneos_supervisor_app_malloc(size_t size);
void *duneos_supervisor_app_realloc(void *ptr, size_t size);
void *duneos_supervisor_app_calloc(size_t n, size_t size);
void  duneos_supervisor_app_free(void *ptr);

/*
 * Permissive pointer validation — rejects NULL, peripheral range, and IRAM.
 * Used for read-source buffers (kernel reads FROM ptr) which may legitimately
 * point into kernel-returned data (e.g. strerror result).
 */
bool duneos_supervisor_check_user_ptr(const void *ptr, size_t len);

/*
 * Strict pointer validation — ptr must be within the calling app's own
 * allocated memory (data pool, per-app heap, or task stack).
 * Used for read-target buffers (kernel writes INTO ptr).
 * Falls back to check_user_ptr when called from a non-app context.
 */
bool duneos_supervisor_check_app_writable_ptr(const void *ptr, size_t len);

/*
 * Kick the software watchdog for the calling app task.
 * The app must call this at least once every wdt_timeout_ms (from manifest)
 * to avoid being killed by the supervisor.  No-op if WDT is disabled.
 */
void duneos_supervisor_wdt_reset(void);

/*
 * App-callable exit — notify the supervisor and delete the calling task.
 * Exported to apps via the symbol table and the API table.
 * Never returns.
 */
void duneos_exit(int code) __attribute__((noreturn));

/* TWDT-01: a safe point. Returns at once unless a stop is pending for the
 * calling app's task, which then leaves through duneos_exit(0): the stop's code
 * (130/143) is the child record's. Called by the kernel's select, sleep and
 * recv wrappers, never from a context holding a driver lock. */
void duneos_supervisor_stop_point(void);

/* A kernel section: a call that can take a kernel, file system, lwIP, radio or
 * driver lock, or hand its memory to another task. While the calling task or
 * thread is inside one, a stop that reached no safe point is never forced: the
 * delete would leave the lock owned by a task that is gone (ADR 060 addendum).
 * A section with no progress for DUNEOS_STOP_DEFER_MAX_MS while a stop is
 * pending reboots the board and names the app. Nestable; a no-op for a task that
 * is neither an app's task nor one of its threads. The leave is a safe point: a
 * pending stop completes there, after the section's locks are released. The enter
 * and the leave must run in the same task. */
void duneos_supervisor_io_enter(void);
void duneos_supervisor_io_leave(void);

/* The same end of a section, without the safe point: for a caller that still has
 * bookkeeping to finish (a slot to commit, a handle to record) and takes the stop
 * itself once it is done. */
void duneos_supervisor_io_leave_nostop(void);

/* The calling task's section advanced (an SD command or a flash operation
 * completed): the bound without progress restarts. */
void duneos_supervisor_io_progress(void);

/* True when a stop is pending for the calling task: a long kernel loop polls it
 * between units of work and returns early so its caller reaches a safe point. */
bool duneos_supervisor_stop_pending(void);

/* True once the grace period of a stop request is over, whether or not its signal was
 * delivered (a handler ran, or SIG_IGN). Waits inside a kernel section end on it. */
bool duneos_supervisor_stop_overdue(void);
