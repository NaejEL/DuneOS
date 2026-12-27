/*
 * DuneOS kernel API table — ABI v3.
 *
 * This file owns the single static duneos_api_t instance and all the thin
 * wrapper functions it needs to bridge the typed API surface to the kernel's
 * internal implementations.
 *
 * Design notes:
 *   - read() wrapper uses check_app_writable_ptr (kernel writes to buffer).
 *   - write() wrapper uses check_user_ptr (kernel reads from buffer; the
 *     pointer may legitimately point into kernel-returned string data).
 *   - Directory handles are void* at the ABI boundary; wrappers cast.
 *   - Loader handles are void* at the ABI boundary; wrappers cast.
 *   - duneos_exit / duneos_supervisor_* come from supervisor.h.
 *   - Loader functions are forward-declared to avoid duneos_kernel →
 *     duneos_loader circular dependency (loader already requires kernel).
 */

/* Pull in semaphore.h before api.h so that __has_include sees it and the
 * real sem_t (ESP-IDF/FreeRTOS) takes precedence over our void* fallback. */
#include <semaphore.h>
#include <pthread.h>

#include "duneos/api.h"
#include "duneos/abi.h"
#include "duneos/supervisor.h"
#include "duneos/idle_guard.h"
#include "duneos/lazy_sync.h"
#include "duneos/vfs.h"
#include "duneos/vfs_posix.h"
#include "duneos/vfs_dispatch.h"
#include "duneos/sd_admin.h"
#include "duneos/tty_stdin.h"
#include "duneos/section.h"

#include "duneos/sys_backend.h"

#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <dirent.h>
#include <time.h>
#include <sys/time.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>

/* -------------------------------------------------------------------------
 * Forward declarations — loader functions live in duneos_loader component.
 * Including duneos/loader.h would create a kernel→loader dependency that
 * inverts the existing loader→kernel direction.  The types used here
 * (duneos_app_t, duneos_app_manifest_t) are defined in abi.h.
 * ---------------------------------------------------------------------- */
int       duneos_loader_load(const char *path, duneos_app_t **out_app);
int       duneos_loader_run(duneos_app_t *app);
esp_err_t duneos_loader_run_captured(duneos_app_t *app,
                                      char **out_buf, size_t *out_len);
void      duneos_loader_unload(duneos_app_t *app);
const duneos_app_manifest_t *duneos_loader_get_manifest(const duneos_app_t *app);

/* nanosleep bridge — defined in symbols.c; referenced here to avoid
 * duplicating the usleep-based implementation.                            */
int duneos_nanosleep(const struct timespec *req, struct timespec *rem);
int duneos_usleep(useconds_t us);
unsigned int duneos_sleep(unsigned int s);

/* Errno accessor from kernel's libc (PicoLibc) (per-task TLS pointer)              */
extern int *__errno(void);

/* -------------------------------------------------------------------------
 * File-system wrappers
 * ---------------------------------------------------------------------- */

ssize_t duneos_read_safe_point(int fd, void *buf, size_t len);
ssize_t duneos_read_term_point(ssize_t r);

static int api_read(int fd, void *buf, size_t n)
{
    duneos_idle_guard_point();
    /* Kernel writes INTO buf — validate that it is app-writable memory.   */
    if (!duneos_supervisor_check_app_writable_ptr(buf, n)) {
        errno = EFAULT;
        return -1;
    }
    int stdio = duneos_supervisor_child_stdio(&fd, false);
    if (stdio > 0) return 0;
    if (stdio < 0) { errno = -stdio; return -1; }
    ssize_t term;
    if (fd == 0 && duneos_tty_stdin_read(buf, n, &term)) return (int)duneos_read_term_point(term);
    if (!sd_admin_fd_on_sd(fd)) return (int)duneos_read_safe_point(fd, buf, n);
    duneos_supervisor_io_enter();
    int r = (int)read(fd, buf, n);
    int e = errno;
    duneos_supervisor_io_leave();
    errno = e;
    return r;
}

static int api_write(int fd, const void *buf, size_t n)
{
    duneos_idle_guard_point();
    /* Kernel reads FROM buf — basic validity (not NULL, not peripheral).
     * The pointer may legitimately point into kernel-returned string data
     * (e.g. strerror(errno)), so we do not require it to be in app bounds. */
    if (!duneos_supervisor_check_user_ptr(buf, n)) {
        errno = EFAULT;
        return -1;
    }
    int stdio = duneos_supervisor_child_stdio(&fd, true);
    if (stdio < 0) { errno = -stdio; return -1; }
    if (!sd_admin_fd_on_sd(fd)) return (int)write(fd, buf, n);
    duneos_supervisor_io_enter();
    int r = (int)write(fd, buf, n);
    int e = errno;
    duneos_supervisor_io_leave();
    errno = e;
    return r;
}

/* open() is variadic — wrap with a concrete (path, flags, mode) signature.
 * open/close/dup track fds per app slot so the supervisor can reclaim what
 * a dying app left open. */
static int api_open(const char *path, int flags, int mode)
{
    duneos_idle_guard_point();
    if (duneos_supervisor_fs_permit(DUNEOS_FS_OP_OPEN, path, flags) < 0) {
        errno = EACCES;
        return -1;
    }
    char child_args[sizeof("/tmp/.exec_args") + 12];
    path = duneos_supervisor_child_args_open(path, flags, child_args, sizeof(child_args));
    /* One section around the hold, the open and the bookkeeping: the open's own
     * section ends inside it, so no exit point falls between the open and the
     * binding of the fd. */
    duneos_supervisor_io_enter();
    int held = sd_admin_hold(path);
    if (held < 0) {
        duneos_supervisor_io_leave();
        errno = -held;
        return -1;
    }
    int fd = open(path, flags, mode);
    int oe = errno;
    int rc = sd_admin_fd_bind(held, fd);
    if (rc < 0) {
        close(fd);
        duneos_supervisor_io_leave();
        errno = -rc;
        return -1;
    }
    if (fd >= 0) duneos_supervisor_track_fd(fd);
    if (fd >= 0 && path == child_args) unlink(path);    /* read once: it goes with this fd */
    duneos_supervisor_io_leave();
    errno = oe;
    return fd;
}

static off_t duneos_api_lseek(int fd, off_t off, int whence)
{
    duneos_idle_guard_point();
    return duneos_lseek(fd, off, whence);
}

static int duneos_api_ioctl(int fd, unsigned long cmd, void *arg)
{
    duneos_idle_guard_point();
    return duneos_ioctl(fd, (int)cmd, arg);
}

static int api_close(int fd)
{
    duneos_idle_guard_point();
    duneos_supervisor_untrack_fd(fd);
    duneos_supervisor_io_enter();
    int counted = sd_admin_fd_unbind(fd);
    int r = close(fd);
    int e = errno;
    sd_admin_release(counted);
    duneos_supervisor_io_leave();
    errno = e;
    return r;
}

/* dup/dup2 cannot be taken by address (static inline in ESP-IDF's libc).
 * Idle guard: dup only copies an fd-table entry (no file or device access) and
 * closedir only frees a handle, so neither is asked; dup2 closes its target,
 * which flushes a file, so it is. */
static int api_dup(int fd)
{
    duneos_supervisor_io_enter();
    int nfd = fcntl(fd, F_DUPFD, 0);
    int e = errno;
    if (nfd >= 0) {
        if (sd_admin_fd_dup(fd, nfd) < 0) {
            close(nfd);
            duneos_supervisor_io_leave();
            errno = EMFILE;
            return -1;
        }
        duneos_supervisor_track_fd(nfd);
    }
    duneos_supervisor_io_leave();
    errno = e;
    return nfd;
}
static int api_dup2(int fd, int newfd)
{
    duneos_idle_guard_point();
    if (fcntl(fd, F_GETFD) < 0) return -1;
    if (newfd < 0 || newfd >= DUNEOS_VFS_FD_MAX) {
        errno = EBADF;
        return -1;
    }
    if (fd == newfd) return newfd;
    duneos_supervisor_io_enter();
    duneos_supervisor_untrack_fd(newfd);
    int counted = sd_admin_fd_unbind(newfd);
    int rc = duneos_vfs_dup2(duneos_vfs_get(), fd, newfd);
    if (rc < 0) {
        if (counted) sd_admin_fd_bind(counted, newfd);
        if (fcntl(newfd, F_GETFD) >= 0) duneos_supervisor_track_fd(newfd);
        duneos_supervisor_io_leave();
        errno = -rc;
        return -1;
    }
    sd_admin_release(counted);
    if (sd_admin_fd_dup(fd, newfd) < 0) {
        close(newfd);
        duneos_supervisor_io_leave();
        errno = EMFILE;
        return -1;
    }
    duneos_supervisor_track_fd(newfd);
    duneos_supervisor_io_leave();
    return newfd;
}

/* dprintf absent from PicoLibc — bridge via vsnprintf + write             */
static int api_dprintf(int fd, const char *fmt, ...)
{
    duneos_idle_guard_point();
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) write(fd, buf, (size_t)n);
    return n;
}

/* PERM-01/02 (ADR 046, 047): libdune defines these symbols inside the app, so
 * the loader's load-time permission check never sees them; this is where it
 * holds. */
static int api_denied(duneos_fs_op_t op, const char *path)
{
    if (duneos_supervisor_fs_permit(op, path, 0) == 0) return 0;
    errno = EACCES;
    return -1;
}

static int api_stat(const char *path, struct stat *st)
{
    duneos_idle_guard_point();
    if (api_denied(DUNEOS_FS_OP_STAT, path)) return -1;
    return stat(path, st);
}

/* Directory wrappers — cast to/from void* at the ABI boundary             */
static void *api_opendir(const char *path)
{
    duneos_idle_guard_point();
    if (api_denied(DUNEOS_FS_OP_OPENDIR, path)) return NULL;
    duneos_supervisor_io_enter();
    int held = sd_admin_hold(path);
    if (held < 0) {
        duneos_supervisor_io_leave();
        errno = -held;
        return NULL;
    }
    DIR *d = opendir(path);
    if (sd_admin_dir_bind(held, d) < 0) {
        closedir(d);
        duneos_supervisor_io_leave();
        errno = EMFILE;
        return NULL;
    }
    if (d) duneos_supervisor_track_dir(d);
    int oe = errno;
    duneos_supervisor_io_leave();
    errno = oe;
    return d;
}
static void *api_readdir (void *dir)
{
    duneos_idle_guard_point();
    return (void *)duneos_readdir((DIR *)dir);
}
static int duneos_api_fstat(int fd, struct stat *st)
{
    duneos_idle_guard_point();
    return duneos_fstat(fd, st);
}

static int api_closedir(void *dir)
{
    duneos_supervisor_io_enter();
    if (!duneos_vfs_dir_is_open(duneos_vfs_get(), dir)) {
        duneos_supervisor_io_leave();
        errno = EBADF;
        return -1;
    }
    int counted = sd_admin_dir_unbind(dir);
    int r = closedir((DIR *)dir);
    int e = errno;
    sd_admin_release(counted);
    duneos_supervisor_io_leave();
    errno = e;
    return r;
}

static int api_mkdir(const char *path, unsigned mode)
{
    duneos_idle_guard_point();
    if (api_denied(DUNEOS_FS_OP_MKDIR, path)) return -1;
    return duneos_mkdir(path, (mode_t)mode);
}

static int api_rmdir(const char *path)
{
    duneos_idle_guard_point();
    if (api_denied(DUNEOS_FS_OP_RMDIR, path)) return -1;
    return duneos_rmdir(path);
}

static int api_unlink(const char *path)
{
    duneos_idle_guard_point();
    if (api_denied(DUNEOS_FS_OP_UNLINK, path)) return -1;
    return duneos_unlink(path);
}

static int api_rename(const char *from, const char *to)
{
    duneos_idle_guard_point();
    if (api_denied(DUNEOS_FS_OP_RENAME, from)) return -1;
    return duneos_rename(from, to);
}

/* -------------------------------------------------------------------------
 * Loader wrappers — void* at ABI boundary, concrete types internally
 * ---------------------------------------------------------------------- */

static int api_loader_load(const char *path, void **out)
{
    return DUNEOS_SECTION(duneos_loader_load(path, (duneos_app_t **)out));
}

static int api_loader_run(void *app)
{
    return duneos_loader_run((duneos_app_t *)app);
}

static int api_loader_run_captured(void *app, char **buf, size_t *len)
{
    return (int)duneos_loader_run_captured((duneos_app_t *)app, buf, len);
}

static void api_loader_unload(void *app)
{
    duneos_supervisor_io_enter();
    duneos_loader_unload((duneos_app_t *)app);
    duneos_supervisor_io_leave();
}

static int api_vfs_list_mounts(char (*out)[32], int max)
{
    return DUNEOS_SECTION(duneos_vfs_list_mounts(out, max));
}

static bool api_vfs_flash_available(void)
{
    return DUNEOS_SECTION(duneos_vfs_flash_available());
}

static bool api_vfs_sd_available(void)
{
    return DUNEOS_SECTION(duneos_vfs_sd_available());
}

static const void *api_loader_get_manifest(const void *app)
{
    return duneos_loader_get_manifest((const duneos_app_t *)app);
}

/* -------------------------------------------------------------------------
 * IPC wrappers — duneos_msg_t is hidden behind void* for apps
 * ---------------------------------------------------------------------- */

static int api_recv(void *out, uint32_t timeout_ms)
{
    return duneos_recv((duneos_msg_t *)out, timeout_ms);
}

static int api_supervisor_list_slots(void *out, int count)
{
    return duneos_supervisor_list_slots((duneos_slot_info_t *)out, count);
}

/* ADR 016: captured apps share the shell's task, so spawning a thread
 * from within would leave it running in the shell after the captured app
 * unwinds via longjmp — corrupting the shell. Refuse cleanly with EPERM, to
 * that task only: a spawned app keeps its threads while a shell runs a bin.
 * Apps that need threads should declare heap_size > 0 in their manifest;
 * the shell auto-dispatches them to spawned mode. */
static int api_pthread_create(pthread_t *t, const pthread_attr_t *attr,
                              void *(*fn)(void *), void *arg)
{
    if (duneos_supervisor_captured_active()) {
        errno = EPERM;
        return EPERM;   /* pthread funcs return errno positive, not -1 */
    }
    return duneos_supervisor_pthread_create(t, attr, fn, arg);
}

/* sem_t is absent from the bare-metal PicoLibc toolchain, so the API table
 * uses void *.  Kernel-side we have the real type from <semaphore.h>.      */
static int api_sem_init   (void *s, int pshared, unsigned val) { return sem_init   ((sem_t *)s, pshared, val); }
static int api_sem_destroy(void *s)                            { return sem_destroy ((sem_t *)s); }
static int api_sem_wait   (void *s)                            { return duneos_sem_wait(s); }
static int api_sem_trywait(void *s)                            { return sem_trywait ((sem_t *)s); }
static int api_sem_post   (void *s)                            { return sem_post    ((sem_t *)s); }

/* -------------------------------------------------------------------------
 * Time wrappers
 * ---------------------------------------------------------------------- */

static int api_usleep(unsigned usec)  { return duneos_usleep((useconds_t)usec); }

/* -------------------------------------------------------------------------
 * Kernel API table — single static instance
 *
 * Field order MUST match duneos_api_t exactly.  Never reorder.
 * ---------------------------------------------------------------------- */

static const duneos_api_t s_api = {
    .version = DUNEOS_ABI_VERSION,

    .fs = {
        .open     = api_open,
        .close    = api_close,
        .read     = (ssize_t (*)(int, void *, size_t))    api_read,
        .write    = (ssize_t (*)(int, const void *, size_t)) api_write,
        .lseek    = duneos_api_lseek,
        .fstat    = duneos_api_fstat,
        .stat     = api_stat,
        .unlink   = api_unlink,
        .rename   = api_rename,
        .dup      = api_dup,
        .dup2     = api_dup2,
        .fcntl    = (int (*)(int, int, int)) duneos_fcntl,
        .ioctl    = duneos_api_ioctl,
        .dprintf  = api_dprintf,
        .opendir  = api_opendir,
        .readdir  = api_readdir,
        .closedir = api_closedir,
        .mkdir    = api_mkdir,
        .rmdir    = api_rmdir,
    },

    .mem = {
        .malloc  = duneos_supervisor_app_malloc,
        .free    = duneos_supervisor_app_free,
        .realloc = duneos_supervisor_app_realloc,
        .calloc  = duneos_supervisor_app_calloc,
    },

    .thread = {
        .pthread_create        = api_pthread_create,
        .pthread_join          = duneos_supervisor_pthread_join,
        .pthread_exit          = duneos_supervisor_pthread_exit,
        .pthread_self          = duneos_supervisor_pthread_self,
        .pthread_mutex_init    = duneos_pthread_mutex_init,
        .pthread_mutex_destroy = duneos_pthread_mutex_destroy,
        .pthread_mutex_lock    = duneos_pthread_mutex_lock,
        .pthread_mutex_trylock = duneos_pthread_mutex_trylock,
        .pthread_mutex_unlock  = pthread_mutex_unlock,
        .sem_init    = api_sem_init,
        .sem_destroy = api_sem_destroy,
        .sem_wait    = api_sem_wait,
        .sem_trywait = api_sem_trywait,
        .sem_post    = api_sem_post,
    },

    .time = {
        .clock_gettime = clock_gettime,
        .gettimeofday  = gettimeofday,
        .usleep        = api_usleep,
        .sleep         = duneos_sleep,
        .nanosleep     = duneos_nanosleep,
    },

    .sys = {
        .exit                       = duneos_exit,
        .service_ready              = duneos_service_ready,
        .wdt_reset                  = duneos_supervisor_wdt_reset,
        .send                       = duneos_send,
        .recv                       = api_recv,
        .supervisor_launch          = duneos_supervisor_launch,
        .supervisor_running_count   = duneos_supervisor_running_count,
        .supervisor_list_slots      = api_supervisor_list_slots,
        .supervisor_restart_by_name = duneos_supervisor_restart_by_name,
        .vfs_list_mounts            = api_vfs_list_mounts,
        .vfs_flash_available        = api_vfs_flash_available,
        .vfs_sd_available           = api_vfs_sd_available,
        .loader_load                = api_loader_load,
        .loader_run                 = api_loader_run,
        .loader_run_captured        = api_loader_run_captured,
        .loader_unload              = api_loader_unload,
        .loader_get_manifest        = api_loader_get_manifest,
        .esp_restart                = duneos_sys_restart,
        .esp_get_free_heap_size     = duneos_sys_free_heap,
        .errno_fn                   = __errno,
    },
};

const duneos_api_t *duneos_api_get(void)
{
    return &s_api;
}
