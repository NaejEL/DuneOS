#include "duneos/vfs_dispatch.h"

#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdlib.h>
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
    v->waits.lock = (osal_spinlock_t)OSAL_SPINLOCK_INIT;
}

int duneos_vfs_open(duneos_vfs_t *v, const char *path, int flags, int mode)
{
    duneos_vfs_match_t m;
    int rc = resolve(v, path, &m);
    if (rc < 0) return rc;

    const duneos_vfs_backend_t *be = m.mount->backend;
    void *ctx = m.mount->ctx;
    if (!be->open) return -ENOSYS;

    bool sec = duneos_vfs_section_begin(be, false);
    int handle = be->open(ctx, m.rest, flags, mode);
    if (handle >= 0) handle = duneos_vfs_adopt(v, be, ctx, handle);
    duneos_vfs_section_end(sec);
    return handle;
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

int duneos_vfs_stat(duneos_vfs_t *v, const char *path, struct stat *st)
{
    duneos_vfs_match_t m;
    int rc = resolve(v, path, &m);
    if (rc < 0) return rc;
    if (!m.mount->backend->stat) return -ENOSYS;
    bool sec = duneos_vfs_section_begin(m.mount->backend, false);
    rc = m.mount->backend->stat(m.mount->ctx, m.rest, st);
    duneos_vfs_section_end(sec);
    return rc;
}

int duneos_vfs_unlink(duneos_vfs_t *v, const char *path)
{
    duneos_vfs_match_t m;
    int rc = resolve(v, path, &m);
    if (rc < 0) return rc;
    if (!m.mount->backend->unlink) return -ENOSYS;
    bool sec = duneos_vfs_section_begin(m.mount->backend, false);
    rc = m.mount->backend->unlink(m.mount->ctx, m.rest);
    duneos_vfs_section_end(sec);
    return rc;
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
    bool sec = duneos_vfs_section_begin(a.mount->backend, false);
    rc = a.mount->backend->rename(a.mount->ctx, a.rest, b.rest);
    duneos_vfs_section_end(sec);
    return rc;
}

int duneos_vfs_mkdir(duneos_vfs_t *v, const char *path, int mode)
{
    duneos_vfs_match_t m;
    int rc = resolve(v, path, &m);
    if (rc < 0) return rc;
    if (!m.mount->backend->mkdir) return -ENOSYS;
    bool sec = duneos_vfs_section_begin(m.mount->backend, false);
    rc = m.mount->backend->mkdir(m.mount->ctx, m.rest, mode);
    duneos_vfs_section_end(sec);
    return rc;
}

int duneos_vfs_rmdir(duneos_vfs_t *v, const char *path)
{
    duneos_vfs_match_t m;
    int rc = resolve(v, path, &m);
    if (rc < 0) return rc;
    if (!m.mount->backend->rmdir) return -ENOSYS;
    bool sec = duneos_vfs_section_begin(m.mount->backend, false);
    rc = m.mount->backend->rmdir(m.mount->ctx, m.rest);
    duneos_vfs_section_end(sec);
    return rc;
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

/* The root listing: what the root file system holds, then every mount point it does not
 * show, so `ls /` names /proc and /sys as it names /sd. The wrapper is the stream the
 * caller holds; the backend's own stream lives inside it. */
typedef struct {
    const duneos_vfs_backend_t *be;
    void                       *ctx;
    void                       *inner;
    /* The mount points under the root when the directory was opened, by name: a mount
     * made or removed while the listing is read moves the table's indices. */
    char                        names[DUNEOS_VFS_MOUNT_MAX][DUNEOS_VFS_MOUNT_PATH_MAX];
    uint8_t                     count;
    bool                        seen[DUNEOS_VFS_MOUNT_MAX];   /* the backend listed names[i] */
    uint8_t                     next;
    struct dirent               ent;
} rootdir_t;

/* The name of a mount made directly under the root ("/proc" -> "proc"), else NULL. */
static const char *root_child(const duneos_vfs_mount_t *m)
{
    if (m->path[0] != '/' || m->path[1] == '\0' || strchr(m->path + 1, '/')) return NULL;
    return m->path + 1;
}

static struct dirent *rootdir_readdir(void *ctx, void *dir)
{
    (void)ctx;
    rootdir_t *r = dir;
    if (r->be->readdir) {
        struct dirent *e = r->be->readdir(r->ctx, r->inner);
        if (e) {
            for (int i = 0; i < r->count; i++)
                if (strcmp(r->names[i], e->d_name) == 0) r->seen[i] = true;
            return e;
        }
    }
    while (r->next < r->count) {
        int i = r->next++;
        if (r->seen[i]) continue;
        memset(&r->ent, 0, sizeof(r->ent));
        r->ent.d_type = DT_DIR;
        memcpy(r->ent.d_name, r->names[i], sizeof(r->names[i]));
        return &r->ent;
    }
    return NULL;
}

static void rootdir_snapshot(rootdir_t *r, const duneos_vfs_mounts_t *mounts)
{
    int count = __atomic_load_n(&mounts->count, __ATOMIC_ACQUIRE);
    if (count > DUNEOS_VFS_MOUNT_MAX) count = DUNEOS_VFS_MOUNT_MAX;
    for (int i = 0; i < count; i++) {
        const char *name = root_child(&mounts->m[i]);
        if (!name || !duneos_vfs_mount_live(&mounts->m[i])) continue;
        bool dup = false;
        for (int j = 0; j < r->count; j++)
            if (strcmp(r->names[j], name) == 0) dup = true;
        if (dup) continue;
        strncpy(r->names[r->count++], name, sizeof(r->names[0]) - 1);
    }
}

static int rootdir_closedir(void *ctx, void *dir)
{
    (void)ctx;
    rootdir_t *r = dir;
    int rc = r->be->closedir ? r->be->closedir(r->ctx, r->inner) : 0;
    free(r);
    return rc;
}

static const duneos_vfs_backend_t s_rootdir_backend = {
    .name     = "rootdir",
    .readdir  = rootdir_readdir,
    .closedir = rootdir_closedir,
};

static bool is_root_dir(const duneos_vfs_match_t *m)
{
    if (strcmp(m->mount->path, "/") != 0) return false;
    for (const char *p = m->rest; *p; p++)
        if (*p != '/') return false;
    return true;
}

int duneos_vfs_opendir(duneos_vfs_t *v, const char *path, void **out)
{
    duneos_vfs_match_t m;
    int rc = resolve(v, path, &m);
    if (rc < 0) return rc;

    const duneos_vfs_backend_t *be = m.mount->backend;
    if (!be->opendir) return -ENOSYS;

    int err = 0;
    bool sec = duneos_vfs_section_begin(be, false);
    void *dir = be->opendir(m.mount->ctx, m.rest, &err);
    duneos_vfs_section_end(sec);
    if (!dir) return err > 0 ? -err : -EIO;

    duneos_vfs_dirslot_t s = { .dir = dir, .backend = be, .ctx = m.mount->ctx };
    if (is_root_dir(&m)) {
        rootdir_t *r = calloc(1, sizeof(*r));
        if (!r) {
            if (be->closedir) (void)be->closedir(s.ctx, dir);
            return -ENOMEM;
        }
        r->be     = be;
        r->ctx    = s.ctx;
        r->inner  = dir;
        rootdir_snapshot(r, &v->mounts);
        s = (duneos_vfs_dirslot_t){ .dir = r, .backend = &s_rootdir_backend, .ctx = NULL };
    }
    if (!dir_add(v, &s)) {
        if (s.backend->closedir) (void)s.backend->closedir(s.ctx, s.dir);
        return -EMFILE;
    }
    *out = s.dir;
    return 0;
}

struct dirent *duneos_vfs_readdir(duneos_vfs_t *v, void *dir)
{
    duneos_vfs_dirslot_t s;
    if (!dir || !dir_find(v, dir, &s, false) || !s.backend->readdir) {
        errno = EBADF;
        return NULL;
    }
    bool sec = duneos_vfs_section_begin(s.backend, false);
    struct dirent *e = s.backend->readdir(s.ctx, dir);
    duneos_vfs_section_end(sec);
    return e;
}

int duneos_vfs_closedir(duneos_vfs_t *v, void *dir)
{
    duneos_vfs_dirslot_t s;
    if (!dir || !dir_find(v, dir, &s, true)) return -EBADF;
    if (!s.backend->closedir) return 0;
    bool sec = duneos_vfs_section_begin(s.backend, false);
    int rc = s.backend->closedir(s.ctx, dir);
    duneos_vfs_section_end(sec);
    return rc;
}

int duneos_vfs_dir_set_owner(duneos_vfs_t *v, void *dir, uintptr_t owner)
{
    int rc = -EBADF;
    osal_critical_enter(&v->dir_lock);
    for (int i = 0; i < DUNEOS_VFS_DIR_MAX; i++) {
        if (v->dirs[i].dir != dir || !dir) continue;
        v->dirs[i].owner = owner;
        rc = 0;
        break;
    }
    osal_critical_exit(&v->dir_lock);
    return rc;
}

bool duneos_vfs_dir_is_open(duneos_vfs_t *v, const void *dir)
{
    bool open = false;
    if (!dir) return false;
    osal_critical_enter(&v->dir_lock);
    for (int i = 0; i < DUNEOS_VFS_DIR_MAX; i++)
        if (v->dirs[i].dir == dir) { open = true; break; }
    osal_critical_exit(&v->dir_lock);
    return open;
}

int duneos_vfs_dir_reap(duneos_vfs_t *v, uintptr_t owner, void (*closed)(void *dir))
{
    if (!owner) return 0;
    int n = 0;
    for (;;) {
        duneos_vfs_dirslot_t s = { 0 };
        osal_critical_enter(&v->dir_lock);
        for (int i = 0; i < DUNEOS_VFS_DIR_MAX; i++) {
            if (!v->dirs[i].dir || v->dirs[i].owner != owner) continue;
            s = v->dirs[i];
            memset(&v->dirs[i], 0, sizeof(v->dirs[i]));
            break;
        }
        osal_critical_exit(&v->dir_lock);
        if (!s.dir) return n;
        if (s.backend->closedir) {
            bool sec = duneos_vfs_section_begin(s.backend, false);
            (void)s.backend->closedir(s.ctx, s.dir);
            duneos_vfs_section_end(sec);
        }
        if (closed) closed(s.dir);
        n++;
    }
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

/* ---- native waits -------------------------------------------------------- */

static uint32_t kinds_at(int fd, const fd_set *r, const fd_set *w, const fd_set *e)
{
    return (in_set(r, fd) ? DUNEOS_VFS_WAIT_READ : 0u) |
           (in_set(w, fd) ? DUNEOS_VFS_WAIT_WRITE : 0u) |
           (in_set(e, fd) ? DUNEOS_VFS_WAIT_EXCEPT : 0u);
}

/* The bits of one fd set as a wait-set mask. */
static void watch_from(int nfds, const fd_set *r, const fd_set *w, const fd_set *e,
                       duneos_vfs_wait_set_t *out)
{
    memset(out, 0, sizeof(*out));
    for (int fd = 0; fd < nfds; fd++) {
        uint32_t k = kinds_at(fd, r, w, e);
        for (int i = 0; i < DUNEOS_VFS_WAIT_KINDS; i++)
            if (k & (1u << i)) out->mask[i] |= (uint64_t)1 << fd;
    }
}

/* Asks each backend what the watched fds are ready for now. The ready ones go
 * to rr/ww/ee; returns how many bits, or -errno. */
static int scan_ready(duneos_vfs_t *v, int nfds, const fd_set *r, const fd_set *w,
                      const fd_set *e, fd_set *rr, fd_set *ww, fd_set *ee)
{
    int ready = 0;
    FD_ZERO(rr);
    FD_ZERO(ww);
    FD_ZERO(ee);
    for (int fd = 0; fd < nfds; fd++) {
        uint32_t want = kinds_at(fd, r, w, e);
        if (!want) continue;

        duneos_vfs_target_t t;
        int rc = duneos_vfs_fd_get(&v->fds, fd, &t);
        if (rc < 0) return rc;
        rc = t.backend->poll(t.ctx, t.handle, want);
        if (rc < 0) return rc;

        uint32_t got = (uint32_t)rc & want;
        if (got & DUNEOS_VFS_WAIT_READ)   { FD_SET(fd, rr); ready++; }
        if (got & DUNEOS_VFS_WAIT_WRITE)  { FD_SET(fd, ww); ready++; }
        if (got & DUNEOS_VFS_WAIT_EXCEPT) { FD_SET(fd, ee); ready++; }
    }
    return ready;
}

static uint32_t timeout_ms(const struct timeval *tv)
{
    if (!tv) return OSAL_WAIT_FOREVER;
    if (tv->tv_sec < 0 || tv->tv_usec < 0) return 0;
    uint64_t ms = (uint64_t)tv->tv_sec * 1000u + ((uint64_t)tv->tv_usec + 999u) / 1000u;
    return ms < OSAL_WAIT_FOREVER ? (uint32_t)ms : OSAL_WAIT_FOREVER - 1u;
}

static int native_select(duneos_vfs_t *v, int nfds, fd_set *r, fd_set *w, fd_set *e,
                         struct timeval *tv)
{
    fd_set rr, ww, ee;
    const uint32_t total = timeout_ms(tv);
    int n;

    if (total == 0) {
        n = scan_ready(v, nfds, r, w, e, &rr, &ww, &ee);
    } else {
        if (!v->waits_ready) return -ENOMEM;

        duneos_vfs_wait_set_t watch, unused;
        watch_from(nfds, r, w, e, &watch);
        int idx = duneos_vfs_wait_begin(&v->waits, osal_task_current(), &watch);
        if (idx < 0) {
            /* No waiter to sleep on, but what is ready now is still an answer. */
            n = scan_ready(v, nfds, r, w, e, &rr, &ww, &ee);
            if (n == 0) return idx;
            goto done;
        }

        const uint32_t start = osal_uptime_ms();
        for (;;) {
            /* Cleared before the check, not after: a notify between the two is
             * kept, and the check cannot miss what it announced. */
            duneos_vfs_wait_rearm(&v->waits, idx);
            n = scan_ready(v, nfds, r, w, e, &rr, &ww, &ee);
            if (n != 0) break;

            uint32_t left = OSAL_WAIT_FOREVER;
            if (total != OSAL_WAIT_FOREVER) {
                /* Both ends are truncated: `total` counted milliseconds may be nearly one short. */
                uint32_t spent = osal_uptime_ms() - start;
                if (spent > total) break;
                left = spent < total ? total - spent : 1u;
            }
            int rc = duneos_vfs_wait_block(&v->waits, idx, left, &unused);
            if (rc < 0) {
                n = rc;
                break;
            }
        }
        duneos_vfs_wait_end(&v->waits, idx);
    }

done:
    if (n < 0) return n;
    if (r) *r = rr;
    if (w) *w = ww;
    if (e) *e = ee;
    return n;
}

/* The caller's fds name one kind of backend, or the call is refused. */
typedef enum { WAIT_NONE, WAIT_NATIVE, WAIT_PASSTHROUGH } wait_class_t;

/* `other` is the first backend without `poll` that the sets name: the one that
 * waits for them, since no mount owns a select any more. */
static int classify(duneos_vfs_t *v, int nfds, const fd_set *r, const fd_set *w,
                    const fd_set *e, wait_class_t *out, duneos_vfs_target_t *other)
{
    bool native = false, passthrough = false;
    for (int fd = 0; fd < nfds; fd++) {
        if (!kinds_at(fd, r, w, e)) continue;
        duneos_vfs_target_t t;
        int rc = duneos_vfs_fd_get(&v->fds, fd, &t);
        if (rc < 0) return rc;
        if (t.backend->poll) {
            native = true;
        } else if (!passthrough) {
            passthrough = true;
            *other = t;
        }
    }
    if (native && passthrough) return -EINVAL;
    *out = native ? WAIT_NATIVE : passthrough ? WAIT_PASSTHROUGH : WAIT_NONE;
    return 0;
}

int duneos_vfs_select(duneos_vfs_t *v, int nfds, fd_set *r, fd_set *w, fd_set *e,
                      struct timeval *tv)
{
    if (nfds < 0 || nfds > DUNEOS_VFS_FD_MAX) return -EINVAL;

    wait_class_t cls = WAIT_NONE;
    duneos_vfs_target_t other = { 0 };
    int rc = classify(v, nfds, r, w, e, &cls, &other);
    if (rc < 0) return rc;
    if (cls == WAIT_NATIVE) return native_select(v, nfds, r, w, e, tv);

    const duneos_vfs_backend_t *be = other.backend;
    if (!be) return native_select(v, nfds, r, w, e, tv);
    if (!be->select) return -ENOSYS;

    fd_set hr, hw, he;
    FD_ZERO(&hr);
    FD_ZERO(&hw);
    FD_ZERO(&he);
    int8_t hnd[DUNEOS_VFS_FD_MAX];

    int hmax = select_map(v, be, other.ctx, nfds, r, w, e, &hr, &hw, &he, hnd);
    if (hmax < 0) return hmax;

    int n = be->select(other.ctx, hmax, r ? &hr : NULL, w ? &hw : NULL,
                       e ? &he : NULL, tv);
    if (n < 0) return n;
    return select_unmap(nfds, r, w, e, &hr, &hw, &he, hnd);
}

int duneos_vfs_waits_init(duneos_vfs_t *v)
{
    if (v->waits_ready) return 0;
    int rc = duneos_vfs_wait_init(&v->waits);
    if (rc == 0) __atomic_store_n(&v->waits_ready, true, __ATOMIC_RELEASE);
    return rc;
}

int duneos_vfs_notify(duneos_vfs_t *v, const duneos_vfs_backend_t *backend,
                      bool (*match)(int handle, void *ctx), void *ctx, uint32_t kinds)
{
    uint64_t fds = duneos_vfs_fd_mask(&v->fds, backend, match, ctx, false);
    return duneos_vfs_wait_notify_mask(&v->waits, fds, kinds);
}

int duneos_vfs_notify_isr(duneos_vfs_t *v, const duneos_vfs_backend_t *backend,
                          bool (*match)(int handle, void *ctx), void *ctx, uint32_t kinds,
                          bool *higher_prio_task_woken)
{
    uint64_t fds = duneos_vfs_fd_mask(&v->fds, backend, match, ctx, true);
    return duneos_vfs_wait_notify_mask_isr(&v->waits, fds, kinds, higher_prio_task_woken);
}

int duneos_vfs_wake_task(duneos_vfs_t *v, const void *task)
{
    return duneos_vfs_wait_wake_task(&v->waits, task);
}

int duneos_vfs_reap_task(duneos_vfs_t *v, const void *task)
{
    return duneos_vfs_wait_reap(&v->waits, task);
}
