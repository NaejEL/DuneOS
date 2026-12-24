#include "duneos/vfs_fdtable.h"

#include <errno.h>
#include <string.h>

#define FILE_NONE (-1)

static bool fd_in_range(int fd)
{
    return fd >= 0 && fd < DUNEOS_VFS_FD_MAX;
}

static int file_slot_free(const duneos_vfs_fdtable_t *t)
{
    for (int i = 0; i < DUNEOS_VFS_FD_MAX; i++)
        if (t->files[i].refs == 0) return i;
    return FILE_NONE;
}

static int fd_free_from(const duneos_vfs_fdtable_t *t, int from)
{
    for (int fd = from; fd < DUNEOS_VFS_FD_MAX; fd++)
        if (t->file_of[fd] == FILE_NONE) return fd;
    return FILE_NONE;
}

/* Table lock held. Returns true when this was the file's last fd, with its
 * target copied out for the caller to close once the lock is dropped. */
static bool detach(duneos_vfs_fdtable_t *t, int fd, duneos_vfs_target_t *last)
{
    duneos_vfs_file_t *f = &t->files[t->file_of[fd]];
    t->file_of[fd] = FILE_NONE;
    t->cloexec &= ~((uint64_t)1 << fd);
    if (--f->refs > 0) return false;

    *last = f->target;
    memset(f, 0, sizeof(*f));
    return true;
}

void (*duneos_vfs_section_enter_hook)(void);
void (*duneos_vfs_section_leave_hook)(void);
bool (*duneos_vfs_stop_hook)(void);

bool duneos_vfs_section_begin(const duneos_vfs_backend_t *be, bool wait_op)
{
    void (*enter)(void) = duneos_vfs_section_enter_hook;
    if (!enter || (wait_op && be->waits)) return false;
    enter();
    return true;
}

void duneos_vfs_section_end(bool opened)
{
    if (opened) duneos_vfs_section_leave_hook();
}

static inline __attribute__((always_inline)) int close_target(const duneos_vfs_target_t *target)
{
    if (!target->backend->close) return 0;
    bool sec = duneos_vfs_section_begin(target->backend, false);
    int rc = target->backend->close(target->ctx, target->handle);
    duneos_vfs_section_end(sec);
    return rc;
}

void duneos_vfs_fdtable_init(duneos_vfs_fdtable_t *t)
{
    memset(t, 0, sizeof(*t));
    t->lock = (osal_spinlock_t)OSAL_SPINLOCK_INIT;
    memset(t->file_of, FILE_NONE, sizeof(t->file_of));
}

int duneos_vfs_fd_alloc(duneos_vfs_fdtable_t *t, const duneos_vfs_target_t *target)
{
    if (!target || !target->backend) return -EINVAL;

    osal_critical_enter(&t->lock);
    int fd = fd_free_from(t, 0);
    int fi = file_slot_free(t);
    if (fd == FILE_NONE || fi == FILE_NONE) {
        osal_critical_exit(&t->lock);
        return -EMFILE;
    }
    t->files[fi].target = *target;
    t->files[fi].refs   = 1;
    t->file_of[fd]      = (int8_t)fi;
    t->cloexec         &= ~((uint64_t)1 << fd);
    osal_critical_exit(&t->lock);
    return fd;
}

int duneos_vfs_fd_get(duneos_vfs_fdtable_t *t, int fd, duneos_vfs_target_t *out)
{
    if (!fd_in_range(fd)) return -EBADF;

    osal_critical_enter(&t->lock);
    int fi = t->file_of[fd];
    if (fi != FILE_NONE) *out = t->files[fi].target;
    osal_critical_exit(&t->lock);
    return fi == FILE_NONE ? -EBADF : 0;
}

int duneos_vfs_fd_close(duneos_vfs_fdtable_t *t, int fd)
{
    if (!fd_in_range(fd)) return -EBADF;

    duneos_vfs_target_t last;
    osal_critical_enter(&t->lock);
    bool open = t->file_of[fd] != FILE_NONE;
    bool closing = open && detach(t, fd, &last);
    osal_critical_exit(&t->lock);

    if (!open) return -EBADF;
    return closing ? close_target(&last) : 0;
}

int duneos_vfs_fd_dup(duneos_vfs_fdtable_t *t, int fd, int min_fd)
{
    if (!fd_in_range(fd)) return -EBADF;
    if (!fd_in_range(min_fd)) return -EINVAL;

    osal_critical_enter(&t->lock);
    int fi = t->file_of[fd];
    int nfd = fi == FILE_NONE ? FILE_NONE : fd_free_from(t, min_fd);
    if (nfd != FILE_NONE) {
        t->file_of[nfd] = (int8_t)fi;
        t->cloexec &= ~((uint64_t)1 << nfd);
        t->files[fi].refs++;
    }
    osal_critical_exit(&t->lock);

    if (fi == FILE_NONE) return -EBADF;
    return nfd == FILE_NONE ? -EMFILE : nfd;
}

int duneos_vfs_fd_dup2(duneos_vfs_fdtable_t *t, int oldfd, int newfd)
{
    if (!fd_in_range(oldfd) || !fd_in_range(newfd)) return -EBADF;

    duneos_vfs_target_t last;
    bool closing = false;

    osal_critical_enter(&t->lock);
    int fi = t->file_of[oldfd];
    if (fi != FILE_NONE && oldfd != newfd) {
        if (t->file_of[newfd] != FILE_NONE) closing = detach(t, newfd, &last);
        t->file_of[newfd] = (int8_t)fi;
        t->cloexec &= ~((uint64_t)1 << newfd);
        t->files[fi].refs++;
    }
    osal_critical_exit(&t->lock);

    if (fi == FILE_NONE) return -EBADF;
    if (closing) (void)close_target(&last);
    return newfd;
}

int duneos_vfs_fd_get_cloexec(duneos_vfs_fdtable_t *t, int fd)
{
    if (!fd_in_range(fd)) return -EBADF;

    osal_critical_enter(&t->lock);
    int rc = t->file_of[fd] == FILE_NONE ? -EBADF : (int)((t->cloexec >> fd) & 1u);
    osal_critical_exit(&t->lock);
    return rc;
}

int duneos_vfs_fd_set_cloexec(duneos_vfs_fdtable_t *t, int fd, bool on)
{
    if (!fd_in_range(fd)) return -EBADF;

    osal_critical_enter(&t->lock);
    int rc = 0;
    if (t->file_of[fd] == FILE_NONE) rc = -EBADF;
    else if (on) t->cloexec |= (uint64_t)1 << fd;
    else t->cloexec &= ~((uint64_t)1 << fd);
    osal_critical_exit(&t->lock);
    return rc;
}

int duneos_vfs_fd_count(duneos_vfs_fdtable_t *t)
{
    int n = 0;
    osal_critical_enter(&t->lock);
    for (int fd = 0; fd < DUNEOS_VFS_FD_MAX; fd++)
        if (t->file_of[fd] != FILE_NONE) n++;
    osal_critical_exit(&t->lock);
    return n;
}

uint64_t duneos_vfs_fd_mask(duneos_vfs_fdtable_t *t, const duneos_vfs_backend_t *backend,
                            bool (*match)(int handle, void *ctx), void *ctx, bool isr)
{
    uint64_t mask = 0;

    if (isr) osal_critical_enter_isr(&t->lock);
    else     osal_critical_enter(&t->lock);
    for (int fd = 0; fd < DUNEOS_VFS_FD_MAX; fd++) {
        if (t->file_of[fd] == FILE_NONE) continue;
        const duneos_vfs_target_t *tg = &t->files[t->file_of[fd]].target;
        if (tg->backend == backend && match(tg->handle, ctx)) mask |= (uint64_t)1 << fd;
    }
    if (isr) osal_critical_exit_isr(&t->lock);
    else     osal_critical_exit(&t->lock);
    return mask;
}
