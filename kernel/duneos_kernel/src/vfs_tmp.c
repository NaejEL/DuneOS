/*
 * DuneOS tmpfs — RAM-backed ephemeral filesystem, the native backend behind /tmp
 * (ADR 062, stage S2).
 *
 * An entry holds its whole path below the mount ("a/b"), so a directory costs one entry
 * and no more. Files are lists of fixed chunks (tmpfs_store.h) that grow on write without
 * ever copying. All state is protected by a single mutex — /tmp is shared across apps and
 * accessed from any task.
 *
 * Limits are intentionally small: MCU has no swap.
 */

#include "duneos/vfs.h"

#include "duneos/chunk_pool.h"
#include "duneos/hal_heap_map.h"
#include "duneos/vfs_backend.h"
#include "duneos/vfs_posix.h"
#include "duneos/vfs_wait.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "duneos/tmpfs_store.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <dirent.h>

#define TMPFS_MAX_FILES  16     /* entries with a place of their own; the others come from the heap */
#define TMPFS_MAX_FDS    16
#define TMPFS_NAME_MAX   64

static const char *TAG = "duneos/tmpfs";

/* ----- inode ------------------------------------------------------------- */

typedef struct {
    char     name[TMPFS_NAME_MAX];
    tmpfs_file_t file;
    bool     used;
    bool     dir;
    bool     gone;      /* removed while open: no name finds it, the last close frees it */
    uint8_t  refs;      /* open files and directory streams */
} tmpfs_inode_t;

/* An entry from the heap, in the order they were made; `no` goes on from the table's indices. */
typedef struct tmpfs_extra {
    tmpfs_inode_t       e;
    struct tmpfs_extra *next;
    int                 no;
} tmpfs_extra_t;

/* ----- open file descriptor ---------------------------------------------- */

typedef struct {
    tmpfs_inode_t *inode;
    size_t         pos;
    int            oflags;
    bool           open;
} tmpfs_fd_t;

static tmpfs_inode_t     s_inodes[TMPFS_MAX_FILES];
static tmpfs_extra_t    *s_extra;
static int               s_extra_no = TMPFS_MAX_FILES;
static tmpfs_fd_t        s_fds[TMPFS_MAX_FDS];
static osal_mutex_t      s_lock;

/* External RAM on PSRAM boards, internal RAM otherwise (the OSAL class falls
 * back): the class the chunks live in is the class the reserve is read from. */
static void *chunk_alloc(size_t size)
{
    return osal_mem_alloc(size, OSAL_MEM_EXTERNAL);
}

static size_t heap_free_bytes(void)
{
    osal_mem_info_t info;
    osal_mem_info(OSAL_MEM_EXTERNAL, &info);
    return info.total_free;
}

/* The RAM-05 pool lives outside the heap and is empty (count 0) where the chip has none, so the
 * ops are the same on every board. */
static chunk_pool_t s_pool;

static void *pool_alloc(void)
{
    return chunk_pool_alloc(&s_pool);
}

static int pool_release(void *p)
{
    if (!chunk_pool_owns(&s_pool, p)) return 0;
    chunk_pool_release(&s_pool, p);
    return 1;
}

static const tmpfs_store_ops_t s_ops = {
    .alloc        = chunk_alloc,
    .release      = osal_mem_free,
    .free_bytes   = heap_free_bytes,
    .reserve      = (size_t)CONFIG_DUNEOS_TMPFS_RESERVE_KB * 1024u,
    .pool_alloc   = pool_alloc,
    .pool_release = pool_release,
};

/* ----- internal helpers -------------------------------------------------- */

/* All under s_lock. */

static bool in_table(const tmpfs_inode_t *e)
{
    return e >= s_inodes && e < s_inodes + TMPFS_MAX_FILES;
}

/* The place after `e` (NULL: the first), used or not; NULL after the last. */
static tmpfs_inode_t *inode_next(tmpfs_inode_t *e)
{
    if (!e) return &s_inodes[0];
    tmpfs_extra_t *x = in_table(e) ? s_extra : ((tmpfs_extra_t *)e)->next;
    if (in_table(e) && e + 1 < s_inodes + TMPFS_MAX_FILES) return e + 1;
    return x ? &x->e : NULL;
}

#define REFUSED_LOG_MS 10000u

/* A command whose arguments found no room does not run; its shell says so on the terminal, and
 * this line, one in ten seconds at most, to whoever reads the log. Outside s_lock. */
static void args_refused(const char *why)
{
    static uint32_t s_last_ms;
    static bool     s_told;
    const uint32_t  now = osal_uptime_ms();
    if (s_told && now - s_last_ms < REFUSED_LOG_MS) return;
    s_told    = true;
    s_last_ms = now;
    const char *who = osal_task_name(NULL);
    klog_w(TAG, "command not run by '%s': no room in /tmp for its arguments (%s, %u B of heap free)",
           who ? who : "?", why, (unsigned)s_ops.free_bytes());
}

static bool inode_live(const tmpfs_inode_t *e)
{
    return e->used && !e->gone;
}

static tmpfs_inode_t *inode_find(const char *name)
{
    for (tmpfs_inode_t *e = inode_next(NULL); e; e = inode_next(e))
        if (inode_live(e) && strcmp(e->name, name) == 0) return e;
    return NULL;
}

/* The table first; then the heap, under the rule of a file's first chunk. */
static tmpfs_inode_t *inode_alloc(const char *name)
{
    const int      control = tmpfs_name_is_control(name);
    tmpfs_inode_t *e = NULL;
    for (int i = 0; i < TMPFS_MAX_FILES && !e; i++)
        if (!s_inodes[i].used) e = &s_inodes[i];
    if (!e) {
        size_t keep = control && s_ops.reserve > TMPFS_CONTROL_FLOOR ? TMPFS_CONTROL_FLOOR : s_ops.reserve;
        if (s_ops.free_bytes() < sizeof(tmpfs_extra_t) + keep) return NULL;
        tmpfs_extra_t *x = s_ops.alloc(sizeof(*x));
        if (!x) return NULL;
        x->next = NULL;
        x->no   = s_extra_no++;
        tmpfs_extra_t **at = &s_extra;
        while (*at) at = &(*at)->next;
        *at = x;
        e = &x->e;
    }
    memset(e, 0, sizeof(*e));
    strlcpy(e->name, name, TMPFS_NAME_MAX);
    e->used = true;
    e->file.control = control;
    return e;
}

/* Frees a removed entry that nothing has open. */
static void inode_settle(tmpfs_inode_t *e)
{
    if (!e->gone || e->refs) return;
    tmpfs_file_clear(&e->file, &s_ops);
    if (in_table(e)) {
        memset(e, 0, sizeof(*e));
        return;
    }
    tmpfs_extra_t *x = (tmpfs_extra_t *)e, **at = &s_extra;
    while (*at != x) at = &(*at)->next;
    *at = x->next;
    s_ops.release(x);
}

static void inode_remove(tmpfs_inode_t *e)
{
    e->gone = true;
    inode_settle(e);
}

static void inode_unref(tmpfs_inode_t *e)
{
    e->refs--;
    inode_settle(e);
}

static int fd_alloc(void)
{
    for (int i = 0; i < TMPFS_MAX_FDS; i++) {
        if (!s_fds[i].open) return i;
    }
    return -1;
}

/* Path convention: the dispatch strips the mount prefix, leaving "/dir/file". */

/* /run is a second mount of this one store, so it takes no RAM of its own: its entries
 * have a first component no path of /tmp can have, and /tmp does not list them. */
#define TMPFS_RUN_PREFIX "\001/"

/* The store's name for a path of this mount, "" for its root: 0, or -errno. A name that
 * would not fit is refused rather than cut: two long names would alias. */
static int tmpfs_name(const void *ctx, const char *path, char buf[TMPFS_NAME_MAX])
{
    while (*path == '/') path++;
    size_t len = strlen(path);
    while (len > 0 && path[len - 1] == '/') len--;
    if (path[0] == '\001') return -EINVAL;
    size_t pre = ctx && len ? sizeof(TMPFS_RUN_PREFIX) - 1 : 0;
    if (pre + len >= TMPFS_NAME_MAX) return -ENAMETOOLONG;
    memcpy(buf, TMPFS_RUN_PREFIX, pre);
    memcpy(buf + pre, path, len);
    buf[pre + len] = '\0';
    return 0;
}

/* The last component of an entry's name. */
static const char *base_of(const char *name)
{
    const char *slash = strrchr(name, '/');
    return slash ? slash + 1 : name;
}

/* The first entry inside directory `name`, at any depth. */
static tmpfs_inode_t *first_inside(const char *name)
{
    size_t len = strlen(name);
    for (tmpfs_inode_t *e = inode_next(NULL); e; e = inode_next(e))
        if (inode_live(e) && strncmp(e->name, name, len) == 0 && e->name[len] == '/') return e;
    return NULL;
}

/* 0 when the directory `name` would go in exists, or -errno. */
static int parent_check(const char *name)
{
    size_t len = (size_t)(base_of(name) - name);
    if (len == 0 || (len == sizeof(TMPFS_RUN_PREFIX) - 1 && name[0] == '\001')) return 0;
    char dir[TMPFS_NAME_MAX];
    memcpy(dir, name, len - 1);
    dir[len - 1] = '\0';
    const tmpfs_inode_t *d = inode_find(dir);
    return !d ? -ENOENT : d->dir ? 0 : -ENOTDIR;
}

/* ----- backend members --------------------------------------------------- */

static tmpfs_fd_t *fd_get(int fd)
{
    if (fd < 0 || fd >= TMPFS_MAX_FDS || !s_fds[fd].open) return NULL;
    return &s_fds[fd];
}

static int tmpfs_open(void *ctx, const char *path, int flags, int mode)
{
    (void)mode;
    char name[TMPFS_NAME_MAX];
    int nerr = tmpfs_name(ctx, path, name);
    if (nerr != 0) return nerr;
    if (!name[0]) return -EISDIR;

    osal_mutex_lock(s_lock);

    const bool args = (flags & O_CREAT) && !ctx && tmpfs_name_is_control(name);
    int fd = fd_alloc();
    if (fd < 0) {
        osal_mutex_unlock(s_lock);
        if (args) args_refused("too many open files");
        return -EMFILE;
    }
    tmpfs_inode_t *inode = inode_find(name);

    if (!inode) {
        if (!(flags & O_CREAT)) {
            osal_mutex_unlock(s_lock);
            return -ENOENT;
        }
        nerr = parent_check(name);
        if (nerr != 0) {
            osal_mutex_unlock(s_lock);
            return nerr;
        }
        inode = inode_alloc(name);
        if (!inode) {
            osal_mutex_unlock(s_lock);
            if (args) args_refused("no entry");
            return -ENOSPC;
        }
    } else if ((flags & O_CREAT) && (flags & O_EXCL)) {
        osal_mutex_unlock(s_lock);
        return -EEXIST;
    } else if (inode->dir) {
        osal_mutex_unlock(s_lock);
        return -EISDIR;
    }

    if (flags & O_TRUNC) {
        tmpfs_file_reset(&inode->file, &s_ops);
    }

    inode->refs++;
    s_fds[fd].inode  = inode;
    s_fds[fd].pos    = (flags & O_APPEND) ? inode->file.size : 0;
    s_fds[fd].oflags = flags;
    s_fds[fd].open   = true;

    osal_mutex_unlock(s_lock);
    return fd;
}

static int tmpfs_close(void *ctx, int fd)
{
    (void)ctx;
    tmpfs_fd_t *f = fd_get(fd);
    if (!f) return -EBADF;
    osal_mutex_lock(s_lock);
    inode_unref(f->inode);
    f->open  = false;
    f->inode = NULL;
    osal_mutex_unlock(s_lock);
    return 0;
}

static ssize_t tmpfs_read(void *ctx, int fd, void *buf, size_t len)
{
    (void)ctx;
    tmpfs_fd_t *f = fd_get(fd);
    if (!f) return -EBADF;
    tmpfs_inode_t *inode = f->inode;

    osal_mutex_lock(s_lock);

    len = tmpfs_file_read(&inode->file, f->pos, buf, len);
    f->pos += len;

    osal_mutex_unlock(s_lock);
    return (ssize_t)len;
}

static ssize_t tmpfs_write(void *ctx, int fd, const void *buf, size_t len)
{
    (void)ctx;
    tmpfs_fd_t *f = fd_get(fd);
    if (!f) return -EBADF;
    tmpfs_inode_t *inode = f->inode;

    osal_mutex_lock(s_lock);

    int err;
    size_t n = tmpfs_file_write(&inode->file, f->pos, buf, len, &s_ops, &err);
    f->pos += n;
    const bool args = inode->file.control;

    osal_mutex_unlock(s_lock);
    if (n < len && args) args_refused("full");
    if (n == 0 && len > 0) return -err;
    return (ssize_t)n;
}

static off_t tmpfs_lseek(void *ctx, int fd, off_t offset, int whence)
{
    (void)ctx;
    tmpfs_fd_t *f = fd_get(fd);
    if (!f) return -EBADF;
    tmpfs_inode_t *inode = f->inode;

    off_t newpos;
    switch (whence) {
    case SEEK_SET: newpos = offset;                       break;
    case SEEK_CUR: newpos = (off_t)f->pos + offset;      break;
    case SEEK_END: newpos = (off_t)inode->file.size + offset;  break;
    default:       return -EINVAL;
    }
    if (newpos < 0) return -EINVAL;
    f->pos = (size_t)newpos;
    return newpos;
}

static int tmpfs_fstat(void *ctx, int fd, struct stat *st)
{
    (void)ctx;
    tmpfs_fd_t *f = fd_get(fd);
    if (!f) return -EBADF;
    memset(st, 0, sizeof(*st));
    st->st_mode = S_IFREG | 0666;
    st->st_size = (off_t)f->inode->file.size;
    return 0;
}

static int tmpfs_fcntl(void *ctx, int fd, int cmd, int arg)
{
    (void)ctx;
    tmpfs_fd_t *f = fd_get(fd);
    if (!f) return -EBADF;
    switch (cmd) {
    case F_GETFL: return f->oflags;
    case F_SETFL:
        f->oflags = (f->oflags & ~O_NONBLOCK) | (arg & O_NONBLOCK);
        return 0;
    default: return -EINVAL;
    }
}

static int tmpfs_ioctl(void *ctx, int fd, int cmd, void *arg)
{
    (void)ctx;
    tmpfs_fd_t *f = fd_get(fd);
    if (!f) return -EBADF;
    if (cmd != TMPFS_IOC_TRUNCATE) return -ENOTTY;
    if ((f->oflags & O_ACCMODE) == O_RDONLY) return -EBADF;
    const size_t *size = arg;
    if (!size) return -EINVAL;

    tmpfs_inode_t *inode = f->inode;
    osal_mutex_lock(s_lock);
    tmpfs_file_truncate(&inode->file, *size, &s_ops);
    if (f->pos > inode->file.size) f->pos = inode->file.size;
    osal_mutex_unlock(s_lock);
    return 0;
}

/* A file never blocks: it is always ready to read (at the end it reads 0) and to
 * write. */
static int tmpfs_poll(void *ctx, int fd, uint32_t kinds)
{
    (void)ctx; (void)fd;
    return (int)(kinds & (DUNEOS_VFS_WAIT_READ | DUNEOS_VFS_WAIT_WRITE));
}

static int tmpfs_stat(void *ctx, const char *path, struct stat *st)
{
    char name[TMPFS_NAME_MAX];
    int nerr = tmpfs_name(ctx, path, name);
    if (nerr != 0) return nerr;
    memset(st, 0, sizeof(*st));
    st->st_mode = S_IFDIR | 0777;
    if (!name[0]) return 0;               /* the mount root itself */
    osal_mutex_lock(s_lock);
    const tmpfs_inode_t *inode = inode_find(name);
    if (inode && !inode->dir) {
        st->st_mode = S_IFREG | 0666;
        st->st_size = (off_t)inode->file.size;
    }
    osal_mutex_unlock(s_lock);
    return inode ? 0 : -ENOENT;
}

static int tmpfs_unlink(void *ctx, const char *path)
{
    char name[TMPFS_NAME_MAX];
    int rc = tmpfs_name(ctx, path, name);
    if (rc != 0) return rc;
    osal_mutex_lock(s_lock);
    tmpfs_inode_t *inode = inode_find(name);
    if (!name[0] || (inode && inode->dir)) {
        rc = -EISDIR;
    } else if (!inode) {
        rc = -ENOENT;
    } else {
        inode_remove(inode);
    }
    osal_mutex_unlock(s_lock);
    return rc;
}

/* Gives every entry inside directory `from` its name inside `to`: with `apply` false, only
 * says whether all of them fit. */
static bool rename_inside(const char *from, const char *to, bool apply)
{
    size_t flen = strlen(from), tlen = strlen(to);
    for (tmpfs_inode_t *e = inode_next(NULL); e; e = inode_next(e)) {
        char *n = e->name;
        if (!inode_live(e) || strncmp(n, from, flen) != 0 || n[flen] != '/') continue;
        size_t rest = strlen(n + flen) + 1;
        if (tlen + rest > TMPFS_NAME_MAX) return false;
        if (!apply) continue;
        memmove(n + tlen, n + flen, rest);
        memcpy(n, to, tlen);
    }
    return true;
}

/* As rename(2): onto a file it replaces it, onto a directory only another directory may go,
 * and only when it is empty. */
static int rename_locked(const char *sname, const char *dname)
{
    tmpfs_inode_t *inode = inode_find(sname);
    if (!inode) return -ENOENT;
    int rc = parent_check(dname);
    if (rc != 0) return rc;

    tmpfs_inode_t *victim = inode_find(dname);
    if (victim == inode) return 0;
    if (victim && victim->dir && !inode->dir) return -EISDIR;
    if (victim && !victim->dir && inode->dir) return -ENOTDIR;
    if (victim && victim->dir && first_inside(dname)) return -ENOTEMPTY;
    if (inode->dir) {
        size_t len = strlen(sname);
        if (strncmp(dname, sname, len) == 0 && dname[len] == '/') return -EINVAL;
        if (!rename_inside(sname, dname, false)) return -ENAMETOOLONG;
    }
    if (victim) inode_remove(victim);
    if (inode->dir) rename_inside(sname, dname, true);
    strlcpy(inode->name, dname, TMPFS_NAME_MAX);
    inode->file.control = tmpfs_name_is_control(inode->name);
    return 0;
}

static int tmpfs_rename(void *ctx, const char *src, const char *dst)
{
    char sname[TMPFS_NAME_MAX], dname[TMPFS_NAME_MAX];
    int rc = tmpfs_name(ctx, src, sname);
    if (rc == 0) rc = tmpfs_name(ctx, dst, dname);
    if (rc != 0) return rc;
    if (!sname[0] || !dname[0]) return -EBUSY;
    osal_mutex_lock(s_lock);
    rc = rename_locked(sname, dname);
    osal_mutex_unlock(s_lock);
    return rc;
}

static int tmpfs_mkdir(void *ctx, const char *path, int mode)
{
    (void)mode;
    char name[TMPFS_NAME_MAX];
    int rc = tmpfs_name(ctx, path, name);
    if (rc != 0) return rc;
    if (!name[0]) return -EEXIST;
    osal_mutex_lock(s_lock);
    rc = inode_find(name) ? -EEXIST : parent_check(name);
    if (rc == 0) {
        tmpfs_inode_t *d = inode_alloc(name);
        if (d) d->dir = true;
        else rc = -ENOSPC;
    }
    osal_mutex_unlock(s_lock);
    return rc;
}

static int tmpfs_rmdir(void *ctx, const char *path)
{
    char name[TMPFS_NAME_MAX];
    int rc = tmpfs_name(ctx, path, name);
    if (rc != 0) return rc;
    if (!name[0]) return -EBUSY;
    osal_mutex_lock(s_lock);
    tmpfs_inode_t *d = inode_find(name);
    if (!d) rc = -ENOENT;
    else if (!d->dir) rc = -ENOTDIR;
    else if (first_inside(name)) rc = -ENOTEMPTY;
    else inode_remove(d);
    osal_mutex_unlock(s_lock);
    return rc;
}

/* ----- directory iteration ----------------------------------------------- */

typedef struct {
    int            scan_idx;
    tmpfs_inode_t *dir;             /* NULL: the root of the mount */
} tmpfs_dir_ctx_t;

static void *tmpfs_opendir(void *ctx, const char *path, int *err)
{
    char name[TMPFS_NAME_MAX];
    int  rc = tmpfs_name(ctx, path, name);
    tmpfs_dir_ctx_t *dir = rc == 0 ? calloc(1, sizeof(tmpfs_dir_ctx_t)) : NULL;
    if (rc == 0 && !dir) rc = -ENOMEM;
    if (rc == 0 && name[0]) {
        osal_mutex_lock(s_lock);
        tmpfs_inode_t *d = inode_find(name);
        rc = !d ? -ENOENT : d->dir ? 0 : -ENOTDIR;
        if (rc == 0) {
            d->refs++;
            dir->dir = d;
        }
        osal_mutex_unlock(s_lock);
    }
    if (rc == 0) return dir;
    free(dir);
    *err = -rc;
    return NULL;
}

/* The place of an entry in the order of a listing. A removal moves no other entry. */
static int inode_no(const tmpfs_inode_t *e)
{
    return in_table(e) ? (int)(e - s_inodes) : ((const tmpfs_extra_t *)e)->no;
}

static struct dirent *tmpfs_readdir(void *ctx, void *pdir)
{
    tmpfs_dir_ctx_t *dir = pdir;
    static struct dirent ent;
    struct dirent *found = NULL;
    osal_mutex_lock(s_lock);
    const char *in   = dir->dir ? dir->dir->name : ctx ? "\001" : "";
    size_t      ilen = strlen(in);
    tmpfs_inode_t *e = dir->dir && dir->dir->gone ? NULL : inode_next(NULL);     /* removed meanwhile */

    for (; e && !found; e = inode_next(e)) {
        const int no = inode_no(e);
        if (no < dir->scan_idx || !inode_live(e)) continue;
        const char *base = base_of(e->name);
        /* An entry of this directory: its name up to its last component is `in` and a '/'. */
        size_t plen = (size_t)(base - e->name);
        if (plen != (ilen ? ilen + 1 : 0) || strncmp(e->name, in, ilen) != 0) continue;
        dir->scan_idx = no + 1;
        memset(&ent, 0, sizeof(ent));
        ent.d_ino  = (ino_t)(no + 1);
        ent.d_type = e->dir ? DT_DIR : DT_REG;
        strlcpy(ent.d_name, base, sizeof(ent.d_name));
        found = &ent;
    }
    osal_mutex_unlock(s_lock);
    return found;
}

static int tmpfs_closedir(void *ctx, void *pdir)
{
    (void)ctx;
    tmpfs_dir_ctx_t *dir = pdir;
    if (dir->dir) {
        osal_mutex_lock(s_lock);
        inode_unref(dir->dir);
        osal_mutex_unlock(s_lock);
    }
    free(dir);
    return 0;
}

const duneos_vfs_backend_t duneos_tmpfs_backend = {
    .name     = "tmpfs",
    .open     = tmpfs_open,
    .close    = tmpfs_close,
    .read     = tmpfs_read,
    .write    = tmpfs_write,
    .lseek    = tmpfs_lseek,
    .fstat    = tmpfs_fstat,
    .ioctl    = tmpfs_ioctl,
    .fcntl    = tmpfs_fcntl,
    .poll     = tmpfs_poll,
    .stat     = tmpfs_stat,
    .unlink   = tmpfs_unlink,
    .rename   = tmpfs_rename,
    .mkdir    = tmpfs_mkdir,
    .rmdir    = tmpfs_rmdir,
    .opendir  = tmpfs_opendir,
    .readdir  = tmpfs_readdir,
    .closedir = tmpfs_closedir,
};

/* ----- mount ------------------------------------------------------------- */

int duneos_vfs_mount_tmp(void)
{
    s_lock = osal_mutex_create();
    if (!s_lock) return -ENOMEM;

    void *pool_base;
    size_t pool_bytes;
    if (hal_heap_map_pool(&pool_base, &pool_bytes) == 0)
        chunk_pool_init(&s_pool, pool_base, pool_bytes, TMPFS_CHUNK_BYTES);

    int err = duneos_vfs_waits_init(duneos_vfs_get());
    if (err == 0) err = duneos_vfs_mount_native("/tmp", &duneos_tmpfs_backend, NULL);
    if (err < 0) {
        klog_e(TAG, "mount /tmp: %d", err);
        osal_mutex_destroy(s_lock);
        return err;
    }

    /* /tmp is mounted and uses the lock: a failed /run leaves it working. */
    int run_err = duneos_vfs_mount_native("/run", &duneos_tmpfs_backend, (void *)TMPFS_RUN_PREFIX);
    if (run_err < 0) klog_e(TAG, "mount /run: %d", run_err);

    klog_i(TAG, "/tmp and /run ready (%d file slots, %u pool chunks, then heap)",
           TMPFS_MAX_FILES, (unsigned)s_pool.count);
    return 0;
}
