#include "duneos/vfs_dispatch.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>

/* resolve() answers -EINVAL for a relative path; esp_vfs said ENOENT. */
static int resolve(duneos_vfs_t *v, const char *path, duneos_vfs_match_t *m)
{
    if (!path) return -EFAULT;
    int rc = duneos_vfs_resolve(&v->mounts, path, m);
    return rc == -EINVAL ? -ENOENT : rc;
}

void duneos_vfs_core_init(duneos_vfs_t *v)
{
    memset(v, 0, sizeof(*v));
    duneos_vfs_mounts_init(&v->mounts);
    duneos_vfs_fdtable_init(&v->fds);
    v->dir_lock = (osal_spinlock_t)OSAL_SPINLOCK_INIT;
}

int duneos_vfs_open(duneos_vfs_t *v, const char *path, int flags, int mode)
{
    duneos_vfs_match_t m;
    int rc = resolve(v, path, &m);
    if (rc < 0) return rc;

    const duneos_vfs_backend_t *be = m.mount->backend;
    void *ctx = m.mount->ctx;
    if (!be->open) return -ENOSYS;

    int handle = be->open(ctx, m.rest, flags, mode);
    if (handle < 0) return handle;
    return duneos_vfs_adopt(v, be, ctx, handle);
}

int duneos_vfs_adopt(duneos_vfs_t *v, const duneos_vfs_backend_t *backend,
                     void *ctx, int handle)
{
    duneos_vfs_target_t t = { .backend = backend, .ctx = ctx, .handle = handle };
    int fd = duneos_vfs_fd_alloc(&v->fds, &t);
    if (fd < 0 && backend && backend->close) (void)backend->close(ctx, handle);
    return fd;
}

int duneos_vfs_handle_of(duneos_vfs_t *v, int fd, const duneos_vfs_backend_t *backend)
{
    duneos_vfs_target_t t;
    int rc = duneos_vfs_fd_get(&v->fds, fd, &t);
    if (rc < 0) return rc;
    return t.backend == backend ? t.handle : -EBADF;
}

int duneos_vfs_close(duneos_vfs_t *v, int fd)
{
    return duneos_vfs_fd_close(&v->fds, fd);
}

ssize_t duneos_vfs_read(duneos_vfs_t *v, int fd, void *buf, size_t n)
{
    duneos_vfs_target_t t;
    int rc = duneos_vfs_fd_get(&v->fds, fd, &t);
    if (rc < 0) return rc;
    if (!t.backend->read) return -ENOSYS;
    return t.backend->read(t.ctx, t.handle, buf, n);
}

ssize_t duneos_vfs_write(duneos_vfs_t *v, int fd, const void *buf, size_t n)
{
    duneos_vfs_target_t t;
    int rc = duneos_vfs_fd_get(&v->fds, fd, &t);
    if (rc < 0) return rc;
    if (!t.backend->write) return -ENOSYS;
    return t.backend->write(t.ctx, t.handle, buf, n);
}

off_t duneos_vfs_lseek(duneos_vfs_t *v, int fd, off_t off, int whence)
{
    duneos_vfs_target_t t;
    int rc = duneos_vfs_fd_get(&v->fds, fd, &t);
    if (rc < 0) return rc;
    if (!t.backend->lseek) return -ENOSYS;
    return t.backend->lseek(t.ctx, t.handle, off, whence);
}

int duneos_vfs_fstat(duneos_vfs_t *v, int fd, struct stat *st)
{
    duneos_vfs_target_t t;
    int rc = duneos_vfs_fd_get(&v->fds, fd, &t);
    if (rc < 0) return rc;
    if (!t.backend->fstat) return -ENOSYS;
    return t.backend->fstat(t.ctx, t.handle, st);
}

int duneos_vfs_fcntl(duneos_vfs_t *v, int fd, int cmd, int arg)
{
    if (cmd == F_DUPFD
#ifdef F_DUPFD_CLOEXEC
        || cmd == F_DUPFD_CLOEXEC
#endif
        )
        return duneos_vfs_fd_dup(&v->fds, fd, arg);

    duneos_vfs_target_t t;
    int rc = duneos_vfs_fd_get(&v->fds, fd, &t);
    if (rc < 0) return rc;
    if (!t.backend->fcntl) return -ENOSYS;
    return t.backend->fcntl(t.ctx, t.handle, cmd, arg);
}

int duneos_vfs_ioctl(duneos_vfs_t *v, int fd, int cmd, void *arg)
{
    duneos_vfs_target_t t;
    int rc = duneos_vfs_fd_get(&v->fds, fd, &t);
    if (rc < 0) return rc;
    if (!t.backend->ioctl) return -ENOSYS;
    return t.backend->ioctl(t.ctx, t.handle, cmd, arg);
}

int duneos_vfs_fsync(duneos_vfs_t *v, int fd)
{
    duneos_vfs_target_t t;
    int rc = duneos_vfs_fd_get(&v->fds, fd, &t);
    if (rc < 0) return rc;
    if (!t.backend->fsync) return -ENOSYS;
    return t.backend->fsync(t.ctx, t.handle);
}

int duneos_vfs_stat(duneos_vfs_t *v, const char *path, struct stat *st)
{
    duneos_vfs_match_t m;
    int rc = resolve(v, path, &m);
    if (rc < 0) return rc;
    if (!m.mount->backend->stat) return -ENOSYS;
    return m.mount->backend->stat(m.mount->ctx, m.rest, st);
}

int duneos_vfs_unlink(duneos_vfs_t *v, const char *path)
{
    duneos_vfs_match_t m;
    int rc = resolve(v, path, &m);
    if (rc < 0) return rc;
    if (!m.mount->backend->unlink) return -ENOSYS;
    return m.mount->backend->unlink(m.mount->ctx, m.rest);
}

int duneos_vfs_rename(duneos_vfs_t *v, const char *from, const char *to)
{
    duneos_vfs_match_t a, b;
    int rc = resolve(v, from, &a);
    if (rc < 0) return rc;
    rc = resolve(v, to, &b);
    if (rc < 0) return rc;
    if (a.mount != b.mount) return -EXDEV;
    if (!a.mount->backend->rename) return -ENOSYS;
    return a.mount->backend->rename(a.mount->ctx, a.rest, b.rest);
}

int duneos_vfs_mkdir(duneos_vfs_t *v, const char *path, int mode)
{
    duneos_vfs_match_t m;
    int rc = resolve(v, path, &m);
    if (rc < 0) return rc;
    if (!m.mount->backend->mkdir) return -ENOSYS;
    return m.mount->backend->mkdir(m.mount->ctx, m.rest, mode);
}

int duneos_vfs_rmdir(duneos_vfs_t *v, const char *path)
{
    duneos_vfs_match_t m;
    int rc = resolve(v, path, &m);
    if (rc < 0) return rc;
    if (!m.mount->backend->rmdir) return -ENOSYS;
    return m.mount->backend->rmdir(m.mount->ctx, m.rest);
}

/* ---- directory streams --------------------------------------------------- */

static bool dir_find(duneos_vfs_t *v, void *dir, duneos_vfs_dirslot_t *out, bool remove)
{
    bool found = false;
    osal_critical_enter(&v->dir_lock);
    for (int i = 0; i < DUNEOS_VFS_DIR_MAX; i++) {
        if (v->dirs[i].dir != dir) continue;
        *out = v->dirs[i];
        if (remove) memset(&v->dirs[i], 0, sizeof(v->dirs[i]));
        found = true;
        break;
    }
    osal_critical_exit(&v->dir_lock);
    return found;
}

static bool dir_add(duneos_vfs_t *v, const duneos_vfs_dirslot_t *s)
{
    bool added = false;
    osal_critical_enter(&v->dir_lock);
    for (int i = 0; i < DUNEOS_VFS_DIR_MAX; i++) {
        if (v->dirs[i].dir) continue;
        v->dirs[i] = *s;
        added = true;
        break;
    }
    osal_critical_exit(&v->dir_lock);
    return added;
}

int duneos_vfs_opendir(duneos_vfs_t *v, const char *path, void **out)
{
    duneos_vfs_match_t m;
    int rc = resolve(v, path, &m);
    if (rc < 0) return rc;

    const duneos_vfs_backend_t *be = m.mount->backend;
    if (!be->opendir) return -ENOSYS;

    int err = 0;
    void *dir = be->opendir(m.mount->ctx, m.rest, &err);
    if (!dir) return err > 0 ? -err : -EIO;

    duneos_vfs_dirslot_t s = { .dir = dir, .backend = be, .ctx = m.mount->ctx };
    if (!dir_add(v, &s)) {
        if (be->closedir) (void)be->closedir(s.ctx, dir);
        return -EMFILE;
    }
    *out = dir;
    return 0;
}

struct dirent *duneos_vfs_readdir(duneos_vfs_t *v, void *dir)
{
    duneos_vfs_dirslot_t s;
    if (!dir || !dir_find(v, dir, &s, false) || !s.backend->readdir) {
        errno = EBADF;
        return NULL;
    }
    return s.backend->readdir(s.ctx, dir);
}

int duneos_vfs_closedir(duneos_vfs_t *v, void *dir)
{
    duneos_vfs_dirslot_t s;
    if (!dir || !dir_find(v, dir, &s, true)) return -EBADF;
    if (!s.backend->closedir) return 0;
    return s.backend->closedir(s.ctx, dir);
}

/* ---- select -------------------------------------------------------------- */

static bool in_set(const fd_set *s, int fd)
{
    return s && FD_ISSET(fd, s);
}

/* Maps the caller's fds onto handles. Returns the highest handle + 1, or -errno. */
static int select_map(duneos_vfs_t *v, const duneos_vfs_backend_t *be, void *ctx, int nfds,
                      fd_set *r, fd_set *w, fd_set *e,
                      fd_set *hr, fd_set *hw, fd_set *he, int8_t *hnd)
{
    int hmax = 0;
    for (int fd = 0; fd < nfds; fd++) {
        bool rd = in_set(r, fd), wr = in_set(w, fd), er = in_set(e, fd);
        hnd[fd] = -1;
        if (!rd && !wr && !er) continue;

        duneos_vfs_target_t t;
        int rc = duneos_vfs_fd_get(&v->fds, fd, &t);
        if (rc < 0) return rc;
        if (t.backend != be || t.ctx != ctx) return -EINVAL;

        hnd[fd] = (int8_t)t.handle;
        if (rd) FD_SET(t.handle, hr);
        if (wr) FD_SET(t.handle, hw);
        if (er) FD_SET(t.handle, he);
        if (t.handle + 1 > hmax) hmax = t.handle + 1;
    }
    return hmax;
}

static int select_unmap(int nfds, fd_set *r, fd_set *w, fd_set *e,
                        const fd_set *hr, const fd_set *hw, const fd_set *he,
                        const int8_t *hnd)
{
    int ready = 0;
    for (int fd = 0; fd < nfds; fd++) {
        int h = hnd[fd];
        if (h < 0) continue;
        if (in_set(r, fd)) { if (FD_ISSET(h, hr)) ready++; else FD_CLR(fd, r); }
        if (in_set(w, fd)) { if (FD_ISSET(h, hw)) ready++; else FD_CLR(fd, w); }
        if (in_set(e, fd)) { if (FD_ISSET(h, he)) ready++; else FD_CLR(fd, e); }
    }
    return ready;
}

int duneos_vfs_select(duneos_vfs_t *v, int nfds, fd_set *r, fd_set *w, fd_set *e,
                      struct timeval *tv)
{
    if (nfds < 0 || nfds > DUNEOS_VFS_FD_MAX) return -EINVAL;

    duneos_vfs_match_t root;
    int rc = resolve(v, "/", &root);
    if (rc < 0) return rc;
    const duneos_vfs_backend_t *be = root.mount->backend;
    if (!be->select) return -ENOSYS;

    fd_set hr, hw, he;
    FD_ZERO(&hr);
    FD_ZERO(&hw);
    FD_ZERO(&he);
    int8_t hnd[DUNEOS_VFS_FD_MAX];

    int hmax = select_map(v, be, root.mount->ctx, nfds, r, w, e, &hr, &hw, &he, hnd);
    if (hmax < 0) return hmax;

    int n = be->select(root.mount->ctx, hmax, r ? &hr : NULL, w ? &hw : NULL,
                       e ? &he : NULL, tv);
    if (n < 0) return n;
    return select_unmap(nfds, r, w, e, &hr, &hw, &he, hnd);
}
