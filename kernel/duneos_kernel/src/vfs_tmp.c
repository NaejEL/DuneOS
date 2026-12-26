/*
 * DuneOS tmpfs — RAM-backed ephemeral filesystem, the native backend behind /tmp
 * (ADR 062, stage S2).
 *
 * Flat namespace (no subdirectories). Files are lists of fixed chunks
 * (tmpfs_store.h) that grow on write without ever copying. All state is protected by a single mutex — /tmp is
 * shared across apps and accessed from any task.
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

#define TMPFS_MAX_FILES  16
#define TMPFS_MAX_FDS    16
#define TMPFS_NAME_MAX   64

static const char *TAG = "duneos/tmpfs";

/* ----- inode ------------------------------------------------------------- */

typedef struct {
    char     name[TMPFS_NAME_MAX];
    tmpfs_file_t file;
    bool     used;
} tmpfs_inode_t;

/* ----- open file descriptor ---------------------------------------------- */

typedef struct {
    tmpfs_inode_t *inode;
    size_t         pos;
    int            oflags;
    bool           open;
} tmpfs_fd_t;

static tmpfs_inode_t     s_inodes[TMPFS_MAX_FILES];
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

static tmpfs_inode_t *inode_find(const char *name)
{
    for (int i = 0; i < TMPFS_MAX_FILES; i++) {
        if (s_inodes[i].used && strcmp(s_inodes[i].name, name) == 0)
            return &s_inodes[i];
    }
    return NULL;
}

static tmpfs_inode_t *inode_alloc(const char *name)
{
    for (int i = 0; i < TMPFS_MAX_FILES; i++) {
        if (!s_inodes[i].used) {
            memset(&s_inodes[i], 0, sizeof(s_inodes[i]));
            strlcpy(s_inodes[i].name, name, TMPFS_NAME_MAX);
            s_inodes[i].used = true;
            return &s_inodes[i];
        }
    }
    return NULL;
}

static int fd_alloc(void)
{
    for (int i = 0; i < TMPFS_MAX_FDS; i++) {
        if (!s_fds[i].open) return i;
    }
    return -1;
}

/* Path convention: the dispatch strips the mount prefix, leaving "/filename". */
static const char *strip_slash(const char *path)
{
    return (path[0] == '/') ? path + 1 : path;
}

/* /run is a second mount of this one store, so it takes no RAM of its own: its files
 * are the store's "run/<name>" entries, and /tmp does not list them. */
#define TMPFS_RUN_PREFIX "run/"

/* 0 and the store's name for a path of this mount, or -errno: a /run name that would not fit
 * with its prefix is refused rather than cut (two long names would alias), and /tmp holds no
 * "run/..." name, which would be a /run file. */
static int tmpfs_name(void *ctx, const char *path, char *buf, size_t bufsz, const char **out)
{
    const char *name = strip_slash(path);
    if (!ctx) {
        if (strncmp(name, TMPFS_RUN_PREFIX, sizeof(TMPFS_RUN_PREFIX) - 1) == 0) return -EACCES;
        *out = name;
        return 0;
    }
    int n = snprintf(buf, bufsz, TMPFS_RUN_PREFIX "%s", name);
    if (n < 0 || (size_t)n >= bufsz) return -ENAMETOOLONG;
    *out = buf;
    return 0;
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
    char nbuf[TMPFS_NAME_MAX];
    const char *name;
    int nerr = tmpfs_name(ctx, path, nbuf, sizeof(nbuf), &name);
    if (nerr != 0) return nerr;

    osal_mutex_lock(s_lock);

    tmpfs_inode_t *inode = inode_find(name);

    if (!inode) {
        if (!(flags & O_CREAT)) {
            osal_mutex_unlock(s_lock);
            return -ENOENT;
        }
        inode = inode_alloc(name);
        if (!inode) {
            osal_mutex_unlock(s_lock);
            return -ENOSPC;
        }
        inode->file.control = tmpfs_name_is_control(name);
    } else if ((flags & O_CREAT) && (flags & O_EXCL)) {
        osal_mutex_unlock(s_lock);
        return -EEXIST;
    }

    if (flags & O_TRUNC) {
        tmpfs_file_reset(&inode->file, &s_ops);
    }

    int fd = fd_alloc();
    if (fd < 0) {
        osal_mutex_unlock(s_lock);
        return -EMFILE;
    }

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
    f->open  = false;
    f->inode = NULL;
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

    osal_mutex_unlock(s_lock);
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
    char nbuf[TMPFS_NAME_MAX];
    memset(st, 0, sizeof(*st));
    if (strip_slash(path)[0] == '\0') {   /* the mount root itself */
        st->st_mode = S_IFDIR | 0777;
        return 0;
    }
    const char *name;
    int nerr = tmpfs_name(ctx, path, nbuf, sizeof(nbuf), &name);
    if (nerr != 0) return nerr == -EACCES ? -ENOENT : nerr;
    tmpfs_inode_t *inode = inode_find(name);
    if (!inode) return -ENOENT;
    st->st_mode = S_IFREG | 0666;
    st->st_size = (off_t)inode->file.size;
    return 0;
}

static int tmpfs_unlink(void *ctx, const char *path)
{
    char nbuf[TMPFS_NAME_MAX];
    const char *name;
    int nerr = tmpfs_name(ctx, path, nbuf, sizeof(nbuf), &name);
    if (nerr != 0) return nerr;
    osal_mutex_lock(s_lock);
    tmpfs_inode_t *inode = inode_find(name);
    if (!inode) {
        osal_mutex_unlock(s_lock);
        return -ENOENT;
    }
    tmpfs_file_clear(&inode->file, &s_ops);
    memset(inode, 0, sizeof(*inode));
    osal_mutex_unlock(s_lock);
    return 0;
}

static int tmpfs_rename(void *ctx, const char *src, const char *dst)
{
    char sbuf[TMPFS_NAME_MAX], dbuf[TMPFS_NAME_MAX];
    const char *sname, *dname;
    int nerr = tmpfs_name(ctx, src, sbuf, sizeof(sbuf), &sname);
    if (nerr == 0) nerr = tmpfs_name(ctx, dst, dbuf, sizeof(dbuf), &dname);
    if (nerr != 0) return nerr;
    osal_mutex_lock(s_lock);
    tmpfs_inode_t *inode = inode_find(sname);
    if (!inode) {
        osal_mutex_unlock(s_lock);
        return -ENOENT;
    }
    tmpfs_inode_t *victim = inode_find(dname);
    if (victim && victim != inode) {
        tmpfs_file_clear(&victim->file, &s_ops);
        memset(victim, 0, sizeof(*victim));
    }
    strlcpy(inode->name, dname, TMPFS_NAME_MAX);
    inode->file.control = tmpfs_name_is_control(inode->name);
    osal_mutex_unlock(s_lock);
    return 0;
}

/* /tmp is a flat namespace; mkdir/rmdir are no-ops (succeed silently) */
static int tmpfs_mkdir(void *ctx, const char *path, int mode)
{
    (void)ctx; (void)path; (void)mode;
    return 0;
}

static int tmpfs_rmdir(void *ctx, const char *path)
{
    (void)ctx; (void)path;
    return 0;
}

/* ----- directory iteration ----------------------------------------------- */

typedef struct {
    int scan_idx;
} tmpfs_dir_ctx_t;

static void *tmpfs_opendir(void *ctx, const char *path, int *err)
{
    (void)ctx; (void)path;
    tmpfs_dir_ctx_t *dir = calloc(1, sizeof(tmpfs_dir_ctx_t));
    if (!dir) *err = ENOMEM;
    return dir;
}

static struct dirent *tmpfs_readdir(void *ctx, void *pdir)
{
    tmpfs_dir_ctx_t *dir = pdir;
    static struct dirent ent;
    const size_t plen = sizeof(TMPFS_RUN_PREFIX) - 1;

    while (dir->scan_idx < TMPFS_MAX_FILES) {
        int i = dir->scan_idx++;
        if (!s_inodes[i].used) continue;
        const char *name = s_inodes[i].name;
        bool in_run = strncmp(name, TMPFS_RUN_PREFIX, plen) == 0;
        if (in_run != (ctx != NULL)) continue;
        memset(&ent, 0, sizeof(ent));
        ent.d_ino  = (ino_t)(i + 1);
        ent.d_type = DT_REG;
        strlcpy(ent.d_name, in_run ? name + plen : name, sizeof(ent.d_name));
        return &ent;
    }
    return NULL;
}

static int tmpfs_closedir(void *ctx, void *pdir)
{
    (void)ctx;
    free(pdir);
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
