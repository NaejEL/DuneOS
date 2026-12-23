#pragma once

/*
 * libdune — DuneOS userspace POSIX wrapper library (ABI v3).
 *
 * Apps built with libdune.a include this header to access the API table and
 * the DuneOS-specific functions that are not part of standard POSIX.
 *
 * Usage:
 *   - Link the app against libdune.a (dbt.py build does this automatically).
 *   - Include <duneos/libdune.h> only when you need the non-POSIX extensions
 *     (duneos_exit, duneos_send, duneos_recv, etc.).
 *   - Standard POSIX calls (open, read, malloc, pthread_create, ...) are
 *     provided by libdune.a transparently; no include is required for them.
 *
 * Internals:
 *   The loader writes the kernel's duneos_api_t pointer to __duneos_api_ptr
 *   before app_main is called.  All libdune.a wrapper functions dispatch
 *   through that pointer.  __duneos_api_ptr is NULL before loader injection;
 *   calling libdune functions before app_main is entered is undefined.
 */

#include <duneos/api.h>
#include <duneos/abi.h>       /* duneos_app_manifest_t, permission bits */
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Kernel API table pointer — written by the loader before app_main.
 * Always non-NULL during normal app execution.
 */
extern const duneos_api_t *__duneos_api_ptr;

/* -------------------------------------------------------------------------
 * Captured app contract (ADR 016) — callers of duneos_loader_run_captured*
 *
 * The in-tree shells no longer run commands this way: since SHELL-SPAWN-01
 * (ADR 059) every command is a child in its own task, with its own stack and
 * threads allowed. The block below holds for what still calls the captured API
 * (the QEMU payload qemu_captured does): the app body executes in the CALLER'S
 * task — not in a separate task. This is the "captured" mode, and it has three
 * contracts the app author MUST honour:
 *
 *   1. NO pthread_create. The kernel will refuse with EPERM. A thread
 *      spawned here would keep running in the shell's task after the
 *      captured app unwinds, corrupting it. If you need threads, declare
 *      `heap_size: <bytes>` in your duneos.yaml — the shell will detect
 *      that and dispatch the app to spawned mode (its own task) instead.
 *
 *   2. MALLOC IS BOUNDED AND DIES WITH THE RUN (TLSF-02). Every malloc,
 *      calloc and realloc is served from one fixed pool (DUNEOS_CAPTURED_POOL_KB:
 *      8 KiB by default, 32 KiB on a PSRAM board, where it is PSRAM and not
 *      DMA-capable; TLSF-03) the kernel lends the shell for the length of the run
 *      and resets when it ends, by return and by duneos_exit alike. Memory you
 *      don't free cannot leak into the shell or the kernel heap, and cannot
 *      outlive the run: keep no pointer past it. A request the pool cannot
 *      serve returns NULL with ENOMEM: free what you no longer need, and
 *      declare `heap_size: <bytes>` if you need more. Where the kernel could
 *      not carve the pool (an arena shrunk at boot, a failed carve) the run
 *      falls back to the kernel heap and leaks into it, so keep freeing.
 *      While the pool is lent, every allocation owned by the shell's slot is
 *      served from it, threads of the shell included, and dies with the run.
 *
 *   3. CLOSE WHAT YOU OPEN. Memory and file descriptors are reclaimed when
 *      the run ends (SHELL-02): an open() / socket() / dup() fd you leave open
 *      is closed by the kernel, with one klog warning. opendir() handles are
 *      not tracked and stay open in the shell's table: closedir() them.
 *      The same holds for the sync objects (pthread_cond_*, pthread_rwlock_*,
 *      sem_*): a captured run has one thread, so they are harmless in it, and
 *      it destroys what it initialises.
 *
 * `duneos_exit(code)` is safe — the kernel longjmps back to the loader's
 * setjmp checkpoint and unwinds cleanly; the shell survives and gets the
 * captured app's stdout. Spawned-mode apps (heap_size > 0) have no such
 * restrictions because they're real tasks.
 * ---------------------------------------------------------------------- */

/* -------------------------------------------------------------------------
 * DuneOS lifecycle
 * ---------------------------------------------------------------------- */

/*
 * Terminate the calling app with the given exit code.
 * Notifies the supervisor, which frees app resources and applies the restart
 * policy from init.yaml.  Never returns.
 *
 * Captured-mode safety (ADR 016): if this is called while running captured,
 * the kernel longjmps back to the loader instead of vTaskDelete-ing the
 * shell task. See the "Captured app contract" block above.
 */
void duneos_exit(int code) __attribute__((noreturn));

/* Signal that this service has finished initialisation. */
void duneos_service_ready(void);

/* Kick the software watchdog for this app task. */
void duneos_wdt_reset(void);

/* -------------------------------------------------------------------------
 * Inter-app messaging
 * ---------------------------------------------------------------------- */

/* IPC message — mirrors duneos_msg_t from supervisor.h */
typedef struct {
    char   data[64];   /* DUNEOS_MSG_DATA_MAX */
    size_t len;
    char   sender[64]; /* DUNEOS_APP_NAME_MAX */
} duneos_msg_t;

/* Send len bytes to the named app's mailbox (non-blocking, drops if full).
 * Returns 0 on success, -1 on error.                                        */
int duneos_send(const char *dest, const void *data, size_t len);

/* Receive a message into out_msg (blocks up to timeout_ms, 0 = no wait).
 * Returns bytes received, or -1 on timeout / error.                         */
int duneos_recv(duneos_msg_t *out_msg, uint32_t timeout_ms);

/* -------------------------------------------------------------------------
 * Supervisor control
 * ---------------------------------------------------------------------- */

/* Restart policy mirror — matches supervisor_policy.h's duneos_restart_policy_t.
 * Both must stay in sync; ABI v3 guarantees identical numeric values.     */
typedef enum {
    DUNEOS_RESTART_NO         = 0,
    DUNEOS_RESTART_ALWAYS     = 1,
    DUNEOS_RESTART_ON_FAILURE = 2,
} duneos_restart_policy_t;

/* Slot snapshot — matches supervisor.h's duneos_slot_info_t.              */
typedef struct {
    char                    name[64];   /* DUNEOS_APP_NAME_MAX */
    bool                    active;
    duneos_restart_policy_t restart_policy;
    uint32_t                restart_count;
    int                     pid;
} duneos_slot_info_t;

/* Per-app memory snapshot — matches supervisor.h's duneos_proc_mem_t.       */
typedef struct {
    char     name[64];      /* DUNEOS_APP_NAME_MAX */
    uint32_t data_size;     /* data pool (.data/.bss/.rodata)        */
    uint32_t stack_size;    /* reserved task stack                   */
    uint32_t stack_used;    /* peak stack use (reserved − high-water) */
    uint32_t heap_size;     /* reserved per-app heap pool (0 if none) */
    uint32_t heap_used;     /* currently allocated in the heap pool  */
} duneos_proc_mem_t;

int  duneos_supervisor_launch(const char *path);
int  duneos_supervisor_running_count(void);

/* Foreground child of the calling app (SHELL-SPAWN-01, ADR 059): start `path` in
 * its own task, collect what it writes to fd 1 on this task, wait for its exit
 * code. See <duneos/supervisor.h> for the exact contract. */
int  duneos_child_spawn(const char *path, int *pid);
int  duneos_child_spawn_piped(const char *path, int *pid, int upstream, int pipe_out);
int  duneos_child_wait(int pid, int *code,
                       void (*sink)(const char *data, int len, void *ctx),
                       void *ctx, uint32_t timeout_ms);
int  duneos_child_wait_err(int pid, int *code,
                           void (*sink)(const char *data, int len, void *ctx), void *ctx,
                           void (*err_sink)(const char *data, int len, void *ctx), void *err_ctx,
                           uint32_t timeout_ms);
int  duneos_child_stop(int pid);

/* POSIX-04 (ADR 064): signals. libdune's signal()/sigaction() keep the handler
 * table in the app and tell the kernel which signals are caught or ignored
 * (bit N = signal N) and the one function that runs a handler at a safe point.
 * 0 or -errno: -EPERM for a handler in a captured run. An app calls signal(),
 * not this. kill() and pause() are exported under their POSIX names. */
int  duneos_signal_register(void (*dispatch)(int sig), uint32_t caught, uint32_t ignored);
void duneos_supervisor_wait_for_completion(int target_count);
int  duneos_supervisor_list_slots(duneos_slot_info_t *out, int count);
/* The active slot of the app called `name`, whatever the number of running apps: 0 and the
 * slot in *out (may be NULL), -ENOENT when it is not running, -ENOMEM. An app that looks a
 * daemon up must use this, not a fixed-size duneos_supervisor_list_slots() array: the list
 * can be longer than the array and the daemon fall off its end. */
int  duneos_app_slot(const char *name, duneos_slot_info_t *out);
bool duneos_app_running(const char *name);
int  duneos_supervisor_list_mem(duneos_proc_mem_t *out, int count);
int  duneos_supervisor_restart_by_name(const char *name);
int  duneos_supervisor_signal_pid(int pid, int sig);
/* Hand off to child_path and exit; the supervisor relaunches us when it exits
 * (ADR 031). Call then duneos_exit(). Frees our RAM for the child. */
int  duneos_supervisor_chain(const char *child_path);

/* -------------------------------------------------------------------------
 * VFS queries
 * ---------------------------------------------------------------------- */

/* Fill out[] with up to max mount-point strings (each 32 bytes).
 * Returns number of mounts written.                                       */
int  duneos_vfs_list_mounts(char (*out)[32], int max);
bool duneos_vfs_flash_available(void);
bool duneos_vfs_sd_available(void);

/* -------------------------------------------------------------------------
 * Dynamic loader (used by the `run` shell command)
 * ---------------------------------------------------------------------- */

int  duneos_loader_load(const char *path, void **out_app);
int  duneos_loader_run(void *app);
int  duneos_loader_run_captured(void *app, char **out_buf, size_t *out_len);
void duneos_loader_unload(void *app);
const duneos_app_manifest_t *duneos_loader_get_manifest(const void *app);

/* -------------------------------------------------------------------------
 * Configuration paths
 *
 * A daemon that has a Linux counterpart reads that daemon's own file, at
 * that daemon's own path and in its format (/etc/syslog.conf, /etc/ntp.conf,
 * /etc/wpa_supplicant/wpa_supplicant.conf, ...), with a copy under
 * /data/<daemon>/ overriding it (ADR 083). duneos_conf_find() is that lookup.
 *
 * Only a DuneOS-own app with no Linux counterpart keeps
 *   /etc/<app_name>/config.yaml
 * overridden by /data/<app_name>/config.yaml (ADR 080); duneos_config_path()
 * builds the first. It does NOT open the file or check that it exists. The /etc
 * tree is staged into the LittleFS sysbin, which mounts at the root "/", and
 * `dbt system flash` provisions per-board defaults from `boards/<board>/etc/`.
 *
 * duneos_config_path returns 0 on success, -1 if outsz is too small.
 * duneos_conf_find writes /data/<daemon>/<file> when that regular file exists,
 * else etc_path when it exists, and returns 0; -ENOENT when neither does,
 * -EINVAL for a bad argument, -ENAMETOOLONG when out is too small. It creates
 * nothing and needs FS_READ.
 * ---------------------------------------------------------------------- */
int duneos_config_path(const char *app_name, char *out, size_t outsz);
int duneos_conf_find(const char *daemon, const char *file, const char *etc_path,
                     char *out, size_t outsz);

/* -------------------------------------------------------------------------
 * Writable state paths (DATA-01)
 *
 * Small state goes in /data/<app>/; bulk captures go on /sd. /data is a
 * small LittleFS partition that survives `dbt system flash`; logs, dumps and
 * recordings would exhaust it and wear its flash.
 *
 * duneos_data_path() writes "/data/<app_name>/<file>" into out, or
 * "/data/<app_name>" when file is NULL, and creates /data/<app_name>/ if it
 * does not exist yet. It does not open or create the file itself.
 *
 * app_name and file must each be a single path component: non-empty, no '/',
 * neither "." nor "..".
 *
 * Returns:
 *   0              path written, directory exists (an existing one is fine)
 *   -EINVAL        out NULL, outsz 0, or app_name/file not a valid component
 *   -ENAMETOOLONG  outsz too small for the whole path
 *   -ENODEV        /data is not mounted (old partition table); nothing is
 *                  created, because the path would land on the sysbin root
 *                  and be erased by the next reflash
 *   -ENOTDIR       /data/<app_name> exists but is not a directory
 *   -errno         duneos_fs_info("/data") failed otherwise (e.g. -EIO), or
 *                  mkdir() of the directory failed for another reason
 * On any non-zero return, out is the empty string (when outsz > 0).
 * ---------------------------------------------------------------------- */
int duneos_data_path(const char *app_name, const char *file, char *out, size_t outsz);

/*
 * duneos_data_path_lookup() is the read-side twin: same arguments, checks and
 * errors, but it creates nothing, so an app without FS_WRITE can call it
 * (PERM-01). Beyond duneos_data_path()'s returns:
 *   0         /data/<app_name> exists as a directory; the path is written
 *   -ENOENT   /data/<app_name> does not exist
 *   -ENOTDIR  something other than a directory is in its place
 *   -errno    stat() of the directory failed otherwise
 * It never calls mkdir(). On any non-zero return, out is the empty string.
 */
int duneos_data_path_lookup(const char *app_name, const char *file, char *out, size_t outsz);

/* -------------------------------------------------------------------------
 * Read-only app data, SD first then flash
 *
 * `data:` in duneos.yaml installs an app's files under share/<app>/: in the
 * sysbin as /share/<app>/ or on the SD as /sd/share/<app>/. A file on the SD
 * overrides the one in flash. Nothing is allocated and nothing is created.
 * An app that calls either function needs FS_READ.
 *
 * duneos_share_path() writes the first of /sd/share/<app>/<file> and
 * /share/<app>/<file> that exists as a regular file. file is relative, may
 * hold '/' separators, and no component may be empty, "." or "..".
 *   0              path written
 *   -ENOENT        neither exists
 *   -EINVAL        out NULL, outsz 0, app not a single component, bad file
 *   -ENAMETOOLONG  outsz too small for the longer of the two candidates
 * An SD that is absent or failing (ENODEV, EIO) falls through to flash.
 * On any non-zero return, out is the empty string.
 *
 * duneos_share_dir() writes the index-th of /sd/share/<app> and /share/<app>
 * that exists as a directory (0 is the first found); -ENOENT past the end.
 * An app lists both places and lets the SD name win.
 *
 * DUNEOS_SHARE_PATH() and DUNEOS_SHARE_DIR() pass the app's own name, which
 * `dbt build` defines as DUNEOS_APP_NAME (the manifest name) for the app's
 * sources. Without that define they expand to an undeclared identifier, so a
 * compile outside dbt fails and the macros are not usable there.
 * ---------------------------------------------------------------------- */
int duneos_share_path(const char *app, const char *file, char *out, size_t outsz);
int duneos_share_dir(const char *app, int index, char *out, size_t outsz);

#define DUNEOS_SHARE_PATH(file, out, outsz) \
    duneos_share_path(DUNEOS_APP_NAME, (file), (out), (outsz))
#define DUNEOS_SHARE_DIR(index, out, outsz) \
    duneos_share_dir(DUNEOS_APP_NAME, (index), (out), (outsz))

/* -------------------------------------------------------------------------
 * Persisted system preferences (SETTINGS-02, ADR 054)
 *
 * /data/settings/prefs: one "key: value" per line. A key is 1-31 characters of
 * [a-z0-9_.]; a value is at most 63 bytes with no newline; the file is at most
 * 1024 bytes. Both calls are built on duneos_data_path*(), so without /data
 * they return -ENODEV and touch nothing.
 *
 * duneos_pref_get() copies the value of key into out. Needs FS_READ.
 *   0                 found
 *   -ENOENT           no such key, or no prefs file yet
 *   -ENAMETOOLONG     out is too small (out is left empty)
 *   -EINVAL           invalid key or arguments
 *   -ENODEV           /data is not mounted
 *   -errno            any other failure
 *
 * duneos_pref_set() replaces the value of key, or appends the key, by writing
 * prefs.tmp and renaming it over prefs. Lines it does not understand are kept.
 * Needs FS_WRITE.
 *   0                 saved
 *   -EINVAL           invalid key or value
 *   -EFBIG            the result would exceed 1024 bytes
 *   -ENODEV           /data is not mounted
 *   -errno            any other failure; the previous file is intact
 * ---------------------------------------------------------------------- */
int duneos_pref_get(const char *key, char *out, size_t outsz);
int duneos_pref_set(const char *key, const char *value);

/* -------------------------------------------------------------------------
 * Low-level system
 * ---------------------------------------------------------------------- */

/* Reboot the device — equivalent to esp_restart(). */
void     duneos_sys_restart(void);
/* Total free heap in bytes across all regions. */
uint32_t duneos_sys_free_heap(void);

#ifdef __cplusplus
}
#endif
