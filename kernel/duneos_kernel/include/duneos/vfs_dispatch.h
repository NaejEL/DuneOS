#pragma once

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>

#include "duneos/osal.h"
#include "duneos/vfs_backend.h"
#include "duneos/vfs_fdtable.h"
#include "duneos/vfs_mount.h"
#include "duneos/vfs_wait.h"

/*
 * The native VFS dispatch (ADR 062): one mount table, one fd table and one
 * directory-stream registry behind every file call. Pure: no ESP-IDF, no heap.
 * The libc boundary (errno, `struct _reent`) is vfs_posix.c's.
 *
 * Every function returns a count or 0 on success and -errno on failure, apart
 * from duneos_vfs_readdir (see vfs_backend.h). Permission checks are not here:
 * they run before dispatch, in the kernel wrappers (ADR 046, 047).
 *
 * A call looks the fd up, copies its target out under the table's short lock and
 * calls the backend with no lock held, so a backend that blocks never blocks the
 * table.
 */

/* Open directory streams at once. esp_vfs had no bound; sixteen is far above
 * what a task holds (ls, the loader scan and an MTP listing hold one each). */
#define DUNEOS_VFS_DIR_MAX 16

typedef struct {
    void                       *dir;      /* NULL = the slot is free */
    const duneos_vfs_backend_t *backend;
    void                       *ctx;
    uintptr_t                   owner;    /* 0 = the kernel's own: never reaped */
} duneos_vfs_dirslot_t;

typedef struct {
    duneos_vfs_mounts_t  mounts;
    duneos_vfs_fdtable_t fds;
    osal_spinlock_t      dir_lock;
    duneos_vfs_dirslot_t dirs[DUNEOS_VFS_DIR_MAX];
    duneos_vfs_waitq_t   waits;
    bool                 waits_ready;
} duneos_vfs_t;

void duneos_vfs_core_init(duneos_vfs_t *v);

int     duneos_vfs_open(duneos_vfs_t *v, const char *path, int flags, int mode);
/*
 * The per-fd calls are inline: each runs in its libc wrapper's own frame, so the
 * dispatch adds one stack frame under the backend call instead of two (LEG-37:
 * the boot path reads and opens through here on a 5 KiB main_task stack).
 * F_DUPFD, F_DUPFD_CLOEXEC, F_GETFD and F_SETFD are the table's; every other
 * fcntl command is the backend's.
 */
static inline int duneos_vfs_close(duneos_vfs_t *v, int fd)
{
    return duneos_vfs_fd_close(&v->fds, fd);
}

/* `newfd` names `oldfd`'s file, detached and replaced in one critical section: no
 * open() can take `newfd` in between. Returns `newfd` or -EBADF (nothing touched
 * when `oldfd` is not open). */
static inline int duneos_vfs_dup2(duneos_vfs_t *v, int oldfd, int newfd)
{
    return duneos_vfs_fd_dup2(&v->fds, oldfd, newfd);
}

static inline ssize_t duneos_vfs_read(duneos_vfs_t *v, int fd, void *buf, size_t n)
{
    duneos_vfs_target_t t;
    int rc = duneos_vfs_fd_get(&v->fds, fd, &t);
    if (rc < 0) return rc;
    if (!t.backend->read) return -ENOSYS;
    bool sec = duneos_vfs_section_begin(t.backend, true);
    __typeof__(t.backend->read(t.ctx, t.handle, buf, n)) r = t.backend->read(t.ctx, t.handle, buf, n);
    duneos_vfs_section_end(sec);
    return r;
}

static inline ssize_t duneos_vfs_write(duneos_vfs_t *v, int fd, const void *buf, size_t n)
{
    duneos_vfs_target_t t;
    int rc = duneos_vfs_fd_get(&v->fds, fd, &t);
    if (rc < 0) return rc;
    if (!t.backend->write) return -ENOSYS;
    /* The console passthrough's write runs in a section, as every other call does: the SDK
     * holds its own locks across it. Its read stays outside, exactly as the SDK serves it. */
    bool sec = duneos_vfs_section_begin(t.backend, !t.backend->whole_path);
    __typeof__(t.backend->write(t.ctx, t.handle, buf, n)) r = t.backend->write(t.ctx, t.handle, buf, n);
    duneos_vfs_section_end(sec);
    return r;
}

static inline off_t duneos_vfs_lseek(duneos_vfs_t *v, int fd, off_t off, int whence)
{
    duneos_vfs_target_t t;
    int rc = duneos_vfs_fd_get(&v->fds, fd, &t);
    if (rc < 0) return rc;
    if (!t.backend->lseek) return -ENOSYS;
    bool sec = duneos_vfs_section_begin(t.backend, false);
    __typeof__(t.backend->lseek(t.ctx, t.handle, off, whence)) r = t.backend->lseek(t.ctx, t.handle, off, whence);
    duneos_vfs_section_end(sec);
    return r;
}

static inline int duneos_vfs_fstat(duneos_vfs_t *v, int fd, struct stat *st)
{
    duneos_vfs_target_t t;
    int rc = duneos_vfs_fd_get(&v->fds, fd, &t);
    if (rc < 0) return rc;
    if (!t.backend->fstat) return -ENOSYS;
    bool sec = duneos_vfs_section_begin(t.backend, false);
    __typeof__(t.backend->fstat(t.ctx, t.handle, st)) r = t.backend->fstat(t.ctx, t.handle, st);
    duneos_vfs_section_end(sec);
    return r;
}

static inline int duneos_vfs_fcntl(duneos_vfs_t *v, int fd, int cmd, int arg)
{
    if (cmd == F_DUPFD)
        return duneos_vfs_fd_dup(&v->fds, fd, arg);
#ifdef F_DUPFD_CLOEXEC
    if (cmd == F_DUPFD_CLOEXEC) {
        int nfd = duneos_vfs_fd_dup(&v->fds, fd, arg);
        if (nfd >= 0) duneos_vfs_fd_set_cloexec(&v->fds, nfd, true);
        return nfd;
    }
#endif
    if (cmd == F_GETFD) {
        int on = duneos_vfs_fd_get_cloexec(&v->fds, fd);
        return on > 0 ? FD_CLOEXEC : on;
    }
    if (cmd == F_SETFD)
        return duneos_vfs_fd_set_cloexec(&v->fds, fd, (arg & FD_CLOEXEC) != 0);

    duneos_vfs_target_t t;
    int rc = duneos_vfs_fd_get(&v->fds, fd, &t);
    if (rc < 0) return rc;
    if (!t.backend->fcntl) return -ENOSYS;
    bool sec = duneos_vfs_section_begin(t.backend, false);
    __typeof__(t.backend->fcntl(t.ctx, t.handle, cmd, arg)) r = t.backend->fcntl(t.ctx, t.handle, cmd, arg);
    duneos_vfs_section_end(sec);
    return r;
}

static inline int duneos_vfs_ioctl(duneos_vfs_t *v, int fd, int cmd, void *arg)
{
    duneos_vfs_target_t t;
    int rc = duneos_vfs_fd_get(&v->fds, fd, &t);
    if (rc < 0) return rc;
    if (!t.backend->ioctl) return -ENOSYS;
    bool sec = duneos_vfs_section_begin(t.backend, false);
    __typeof__(t.backend->ioctl(t.ctx, t.handle, cmd, arg)) r = t.backend->ioctl(t.ctx, t.handle, cmd, arg);
    duneos_vfs_section_end(sec);
    return r;
}

static inline int duneos_vfs_fsync(duneos_vfs_t *v, int fd)
{
    duneos_vfs_target_t t;
    int rc = duneos_vfs_fd_get(&v->fds, fd, &t);
    if (rc < 0) return rc;
    if (!t.backend->fsync) return -ENOSYS;
    bool sec = duneos_vfs_section_begin(t.backend, false);
    __typeof__(t.backend->fsync(t.ctx, t.handle)) r = t.backend->fsync(t.ctx, t.handle);
    duneos_vfs_section_end(sec);
    return r;
}

int duneos_vfs_stat(duneos_vfs_t *v, const char *path, struct stat *st);
int duneos_vfs_unlink(duneos_vfs_t *v, const char *path);
/* -EXDEV when the two paths belong to different mounts. */
int duneos_vfs_rename(duneos_vfs_t *v, const char *from, const char *to);
int duneos_vfs_mkdir(duneos_vfs_t *v, const char *path, int mode);
int duneos_vfs_rmdir(duneos_vfs_t *v, const char *path);

/* 0 and *out set, or -errno; -EMFILE when DUNEOS_VFS_DIR_MAX streams are open. */
int            duneos_vfs_opendir(duneos_vfs_t *v, const char *path, void **out);
/* NULL with errno = EBADF for a stream that is not open. */
struct dirent *duneos_vfs_readdir(duneos_vfs_t *v, void *dir);
int            duneos_vfs_closedir(duneos_vfs_t *v, void *dir);
/* The owner tag of a directory stream: the instance's slot (word aligned, so bit 0 is free)
 * and whether it was opened during a captured run. Never 0 for a non-NULL slot. */
#define DUNEOS_VFS_DIR_OWNER_CAPTURED 1u
static inline uintptr_t duneos_vfs_dir_owner(const void *slot, bool captured)
{
    return (uintptr_t)slot | (captured ? DUNEOS_VFS_DIR_OWNER_CAPTURED : 0u);
}
/* True while `dir` is an open stream of the table. */
bool           duneos_vfs_dir_is_open(duneos_vfs_t *v, const void *dir);
/* Tags an open stream with the instance that holds it. 0 on success, -EBADF when `dir` is not open. */
int            duneos_vfs_dir_set_owner(duneos_vfs_t *v, void *dir, uintptr_t owner);
/* Closes every stream tagged `owner` (nonzero), each taken out of the table before its
 * backend close so a closedir racing the reap cannot close it twice. `closed` is called
 * with each handle after its close. Returns how many were closed. */
int            duneos_vfs_dir_reap(duneos_vfs_t *v, uintptr_t owner,
                                   void (*closed)(void *dir));

/*
 * select() over fds. The caller's sets name fds; the sets that come back hold
 * the ready ones, and the result is how many bits are set. A set is waited on
 * one of two ways:
 *  - every fd belongs to a backend with `poll`: the native wait queues. The task
 *    blocks on its own waiter (duneos_vfs_wait_*), woken by duneos_vfs_notify,
 *    a stop request (duneos_vfs_wake_task) or the timeout. Nothing is
 *    allocated. -ENOMEM when no waiter is free, -EINTR when stop-woken.
 *  - no fd does: the `select` of the backend of the fds named sees the handles
 *    (the esp_vfs console devices). Every fd named must belong to that backend
 *    (-EINVAL otherwise), and the result is recounted over the caller's fds, so
 *    two fds on one file count twice.
 * A set that mixes the two is -EINVAL; an fd that is not open is -EBADF.
 */
int duneos_vfs_select(duneos_vfs_t *v, int nfds, fd_set *r, fd_set *w, fd_set *e,
                      struct timeval *tv);

/* Makes the native wait queues usable: allocates the waiters' semaphores, once,
 * so it runs from task context at boot. Idempotent. -ENOMEM. */
int duneos_vfs_waits_init(duneos_vfs_t *v);

/*
 * A backend raises readiness: every fd whose file is `backend`'s and whose
 * handle `match` accepts has `kinds` (DUNEOS_VFS_WAIT_*) recorded in the
 * waiters that watch it, and those waiters wake. The _isr form is for interrupt
 * handlers: it allocates nothing and takes no lock a blocked task holds.
 */
int duneos_vfs_notify(duneos_vfs_t *v, const duneos_vfs_backend_t *backend,
                      bool (*match)(int handle, void *ctx), void *ctx, uint32_t kinds);
int duneos_vfs_notify_isr(duneos_vfs_t *v, const duneos_vfs_backend_t *backend,
                          bool (*match)(int handle, void *ctx), void *ctx, uint32_t kinds,
                          bool *higher_prio_task_woken);

/* ADR 060: a stop request wakes every wait `task` is in (-EINTR); a task the
 * supervisor deleted has its waiters freed, whichever fds they watched. */
int duneos_vfs_wake_task(duneos_vfs_t *v, const void *task);
int duneos_vfs_reap_task(duneos_vfs_t *v, const void *task);

/* The fd of a handle some other layer opened on `backend` (a socket made by
 * lwIP). The handle is closed through the backend when no fd can be had. */
int duneos_vfs_adopt(duneos_vfs_t *v, const duneos_vfs_backend_t *backend,
                     void *ctx, int handle);

/* The backend handle behind `fd`, or -EBADF when it is closed or belongs to
 * another backend. */
int duneos_vfs_handle_of(duneos_vfs_t *v, int fd, const duneos_vfs_backend_t *backend);
