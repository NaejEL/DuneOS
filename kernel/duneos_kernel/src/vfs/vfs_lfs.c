/*
 * The native LittleFS backend (ADR 062, stage S4). See duneos/vfs_lfs.h.
 *
 * Behaviour follows esp_littlefs 1.21.1, which it replaces, call for call: its
 * open flags, its modification time (stamped on every sync of a writable file,
 * read back as -1 when a file has none), its EBUSY for an unlink or rename of an
 * open file, and the sync it does right after opening for write (it frees the
 * blocks of an overwritten file at once).
 */

#include "duneos/vfs_lfs.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "duneos/osal.h"
#include "lfs.h"
#include "lfs_stat_attr.h"

typedef struct {
    lfs_file_t         file;
    struct lfs_file_config cfg;
    struct lfs_attr     attr;
    time_t              mtime;
    uint8_t             cache[DUNEOS_LFS_CACHE_SIZE];
    char                path[];
} lfs_slot_t;

typedef struct {
    lfs_dir_t     dir;
    struct dirent ent;
} lfs_dirh_t;

struct duneos_lfs {
    lfs_t            lfs;
    struct lfs_config cfg;
    const duneos_hal_flash_t *flash;
    osal_mutex_t     lock;
    bool             mounted;
    lfs_slot_t      *slots[DUNEOS_LFS_FILES_MAX];
};

static int to_errno(int lfs_err)
{
    switch (lfs_err) {
    case LFS_ERR_OK:          return 0;
    case LFS_ERR_IO:          return -EIO;
    case LFS_ERR_CORRUPT:     return -EBADMSG;
    case LFS_ERR_NOENT:       return -ENOENT;
    case LFS_ERR_EXIST:       return -EEXIST;
    case LFS_ERR_NOTDIR:      return -ENOTDIR;
    case LFS_ERR_ISDIR:       return -EISDIR;
    case LFS_ERR_NOTEMPTY:    return -ENOTEMPTY;
    case LFS_ERR_BADF:        return -EBADF;
    case LFS_ERR_FBIG:        return -EFBIG;
    case LFS_ERR_INVAL:       return -EINVAL;
    case LFS_ERR_NOSPC:       return -ENOSPC;
    case LFS_ERR_NOMEM:       return -ENOMEM;
    case LFS_ERR_NOATTR:      return -ENODATA;
    case LFS_ERR_NAMETOOLONG: return -ENAMETOOLONG;
    }
    return -EINVAL;
}

/* ---- the block device under lfs ------------------------------------------ */

static uint32_t abs_off(const struct lfs_config *c, lfs_block_t block, lfs_off_t off)
{
    return block * c->block_size + off;
}

static int dev_read(const struct lfs_config *c, lfs_block_t block, lfs_off_t off,
                    void *buf, lfs_size_t n)
{
    const duneos_lfs_t *fs = c->context;
    return duneos_hal_flash_read(fs->flash, abs_off(c, block, off), buf, n) == 0 ? 0 : LFS_ERR_IO;
}

void (*duneos_lfs_progress_hook)(void);

static int flash_done(int rc)
{
    if (rc != 0) return LFS_ERR_IO;
    void (*hook)(void) = duneos_lfs_progress_hook;
    if (hook) hook();
    return 0;
}

static int dev_prog(const struct lfs_config *c, lfs_block_t block, lfs_off_t off,
                    const void *buf, lfs_size_t n)
{
    const duneos_lfs_t *fs = c->context;
    return flash_done(duneos_hal_flash_write(fs->flash, abs_off(c, block, off), buf, n));
}

static int dev_erase(const struct lfs_config *c, lfs_block_t block)
{
    const duneos_lfs_t *fs = c->context;
    return flash_done(duneos_hal_flash_erase(fs->flash, abs_off(c, block, 0), c->block_size));
}

static int dev_sync(const struct lfs_config *c)
{
    (void)c;
    return 0;
}

/* ---- mount --------------------------------------------------------------- */

static void fill_cfg(duneos_lfs_t *fs)
{
    fs->cfg = (struct lfs_config){
        .context        = fs,
        .read           = dev_read,
        .prog           = dev_prog,
        .erase          = dev_erase,
        .sync           = dev_sync,
        .read_size      = DUNEOS_LFS_READ_SIZE,
        .prog_size      = DUNEOS_LFS_PROG_SIZE,
        .block_size     = DUNEOS_LFS_BLOCK_SIZE,
        .block_count    = 0,
        .block_cycles   = DUNEOS_LFS_BLOCK_CYCLES,
        .cache_size     = DUNEOS_LFS_CACHE_SIZE,
        .lookahead_size = DUNEOS_LFS_LOOKAHEAD,
    };
}

int duneos_lfs_mount(const duneos_hal_flash_t *flash, bool format_if_failed,
                     duneos_lfs_t **out)
{
    if (!flash || !out || duneos_hal_flash_size(flash) < DUNEOS_LFS_BLOCK_SIZE * 2u)
        return -EINVAL;

    duneos_lfs_t *fs = calloc(1, sizeof(*fs));
    if (!fs) return -ENOMEM;
    fs->lock = osal_mutex_create();
    if (!fs->lock) {
        free(fs);
        return -ENOMEM;
    }
    fs->flash = flash;
    fill_cfg(fs);

    int rc = lfs_mount(&fs->lfs, &fs->cfg);
    if (rc != LFS_ERR_OK && format_if_failed) {
        fs->cfg.block_count =
            (lfs_size_t)(duneos_hal_flash_size(flash) / DUNEOS_LFS_BLOCK_SIZE);
        rc = lfs_format(&fs->lfs, &fs->cfg);
        fs->cfg.block_count = 0;
        if (rc == LFS_ERR_OK) rc = lfs_mount(&fs->lfs, &fs->cfg);
    }
    if (rc != LFS_ERR_OK) {
        duneos_lfs_destroy(fs);
        return to_errno(rc);
    }

    fs->mounted = true;
    *out = fs;
    return 0;
}

void duneos_lfs_unmount(duneos_lfs_t *fs)
{
    osal_mutex_lock(fs->lock);
    if (fs->mounted) {
        lfs_unmount(&fs->lfs);
        for (int i = 0; i < DUNEOS_LFS_FILES_MAX; i++) {
            free(fs->slots[i]);
            fs->slots[i] = NULL;
        }
        fs->mounted = false;
    }
    osal_mutex_unlock(fs->lock);
}

void duneos_lfs_destroy(duneos_lfs_t *fs)
{
    if (!fs) return;
    duneos_lfs_unmount(fs);
    osal_mutex_destroy(fs->lock);
    free(fs);
}

int duneos_lfs_info(duneos_lfs_t *fs, uint64_t *total, uint64_t *used)
{
    osal_mutex_lock(fs->lock);
    int rc = -ENODEV;
    if (fs->mounted) {
        uint64_t t = (uint64_t)fs->cfg.block_size * fs->lfs.block_count;
        lfs_ssize_t blocks = lfs_fs_size(&fs->lfs);
        rc = blocks < 0 ? to_errno(blocks) : 0;
        if (rc == 0) {
            uint64_t u = (uint64_t)fs->cfg.block_size * (uint64_t)blocks;
            *total = t;
            *used  = u < t ? u : t;
        }
    }
    osal_mutex_unlock(fs->lock);
    return rc;
}

int duneos_lfs_disk_version(duneos_lfs_t *fs, uint32_t *version)
{
    struct lfs_fsinfo info;
    osal_mutex_lock(fs->lock);
    int rc = fs->mounted ? to_errno(lfs_fs_stat(&fs->lfs, &info)) : -ENODEV;
    osal_mutex_unlock(fs->lock);
    if (rc == 0) *version = info.disk_version;
    return rc;
}

/* ---- files --------------------------------------------------------------- */

static int lfs_flags_of(int m)
{
    int f = 0;
    m &= (O_APPEND | O_WRONLY | O_RDWR | O_EXCL | O_CREAT | O_TRUNC);
    if (m == O_RDONLY) f |= LFS_O_RDONLY;
    if (m & O_APPEND)  f |= LFS_O_APPEND;
    if (m & O_WRONLY)  f |= LFS_O_WRONLY;
    if (m & O_RDWR)    f |= LFS_O_RDWR;
    if (m & O_EXCL)    f |= LFS_O_EXCL;
    if (m & O_CREAT)   f |= LFS_O_CREAT;
    if (m & O_TRUNC)   f |= LFS_O_TRUNC;
    return f;
}

static bool writable(const lfs_slot_t *s)
{
    return (s->file.flags & 0x3) != LFS_O_RDONLY;
}

/* lfs asserts on a read of a write-only file or a write to a read-only one, which
 * aborts the board; POSIX says EBADF. */
static bool readable(const lfs_slot_t *s)
{
    return (s->file.flags & LFS_O_RDONLY) == LFS_O_RDONLY;
}

static lfs_slot_t *slot_at(duneos_lfs_t *fs, int h)
{
    return h >= 0 && h < DUNEOS_LFS_FILES_MAX ? fs->slots[h] : NULL;
}

static bool path_open(const duneos_lfs_t *fs, const char *path)
{
    for (int i = 0; i < DUNEOS_LFS_FILES_MAX; i++)
        if (fs->slots[i] && strcmp(fs->slots[i]->path, path) == 0) return true;
    return false;
}

static int slot_sync(duneos_lfs_t *fs, lfs_slot_t *s)
{
    if (writable(s)) s->mtime = time(NULL);
    return lfs_file_sync(&fs->lfs, &s->file);
}

static int fs_open(void *ctx, const char *path, int flags, int mode)
{
    (void)mode;
    duneos_lfs_t *fs = ctx;
    const int lflags = lfs_flags_of(flags);
    const size_t plen = strlen(path) + 1;

    osal_mutex_lock(fs->lock);
    if (!fs->mounted) {
        osal_mutex_unlock(fs->lock);
        return -ENOENT;
    }

    int h = 0;
    while (h < DUNEOS_LFS_FILES_MAX && fs->slots[h]) h++;
    lfs_slot_t *s = h < DUNEOS_LFS_FILES_MAX ? calloc(1, sizeof(*s) + plen) : NULL;
    if (!s) {
        osal_mutex_unlock(fs->lock);
        return h < DUNEOS_LFS_FILES_MAX ? -ENOMEM : -ENFILE;
    }
    memcpy(s->path, path, plen);
    s->cfg.buffer     = s->cache;
    s->cfg.attrs      = &s->attr;
    s->cfg.attr_count = 1;
    s->attr.type      = DUNEOS_LFS_ATTR_MTIME;
    s->attr.buffer    = &s->mtime;
    s->attr.size      = sizeof(s->mtime);

    int rc = lfs_file_opencfg(&fs->lfs, &s->file, path, lflags, &s->cfg);
    if (rc < 0) {
        free(s);
        osal_mutex_unlock(fs->lock);
        return to_errno(rc);
    }
    fs->slots[h] = s;
    if (lflags != LFS_O_RDONLY) (void)slot_sync(fs, s);
    osal_mutex_unlock(fs->lock);
    return h;
}

static int fs_close(void *ctx, int h)
{
    duneos_lfs_t *fs = ctx;
    osal_mutex_lock(fs->lock);
    lfs_slot_t *s = slot_at(fs, h);
    int rc = -EBADF;
    if (s) {
        s->mtime = time(NULL);
        rc = to_errno(lfs_file_close(&fs->lfs, &s->file));
        free(s);
        fs->slots[h] = NULL;
    }
    osal_mutex_unlock(fs->lock);
    return rc;
}

static ssize_t fs_read(void *ctx, int h, void *buf, size_t n)
{
    duneos_lfs_t *fs = ctx;
    osal_mutex_lock(fs->lock);
    lfs_slot_t *s = slot_at(fs, h);
    lfs_ssize_t rc = s && readable(s) ? lfs_file_read(&fs->lfs, &s->file, buf, n) : LFS_ERR_BADF;
    osal_mutex_unlock(fs->lock);
    return rc < 0 ? to_errno(rc) : rc;
}

static ssize_t fs_write(void *ctx, int h, const void *buf, size_t n)
{
    duneos_lfs_t *fs = ctx;
    osal_mutex_lock(fs->lock);
    lfs_slot_t *s = slot_at(fs, h);
    lfs_ssize_t rc = s && writable(s) ? lfs_file_write(&fs->lfs, &s->file, buf, n) : LFS_ERR_BADF;
    osal_mutex_unlock(fs->lock);
    return rc < 0 ? to_errno(rc) : rc;
}

static off_t fs_lseek(void *ctx, int h, off_t off, int whence)
{
    duneos_lfs_t *fs = ctx;
    int w;
    switch (whence) {
    case SEEK_SET: w = LFS_SEEK_SET; break;
    case SEEK_CUR: w = LFS_SEEK_CUR; break;
    case SEEK_END: w = LFS_SEEK_END; break;
    default:       return -EINVAL;
    }
    osal_mutex_lock(fs->lock);
    lfs_slot_t *s = slot_at(fs, h);
    lfs_soff_t rc = s ? lfs_file_seek(&fs->lfs, &s->file, (lfs_soff_t)off, w) : LFS_ERR_BADF;
    osal_mutex_unlock(fs->lock);
    return rc < 0 ? to_errno(rc) : rc;
}

static int fs_fsync(void *ctx, int h)
{
    duneos_lfs_t *fs = ctx;
    osal_mutex_lock(fs->lock);
    lfs_slot_t *s = slot_at(fs, h);
    int rc = s ? slot_sync(fs, s) : LFS_ERR_BADF;
    osal_mutex_unlock(fs->lock);
    return to_errno(rc);
}

static int fs_fcntl(void *ctx, int h, int cmd, int arg)
{
    (void)arg;
    duneos_lfs_t *fs = ctx;
    osal_mutex_lock(fs->lock);
    lfs_slot_t *s = slot_at(fs, h);
    int rc = -EBADF;
    if (s) {
        if (cmd == F_GETFL) {
            uint32_t acc = s->file.flags & (LFS_O_WRONLY | LFS_O_RDONLY | LFS_O_RDWR);
            rc = acc == LFS_O_WRONLY ? O_WRONLY : acc == LFS_O_RDWR ? O_RDWR : O_RDONLY;
        } else {
            rc = -ENOSYS;
        }
    }
    osal_mutex_unlock(fs->lock);
    return rc;
}

/* ---- stat ---------------------------------------------------------------- */

static void fill_stat(const duneos_lfs_t *fs, struct stat *st, const struct lfs_info *info,
                      time_t mtime)
{
    memset(st, 0, sizeof(*st));
    st->st_blksize = fs->cfg.block_size;
    st->st_mtime   = mtime;
    if (info->type == LFS_TYPE_REG) {
        st->st_mode = S_IFREG;
        st->st_size = info->size;
    } else {
        st->st_mode = S_IFDIR;
    }
}

static int fs_fstat(void *ctx, int h, struct stat *st)
{
    duneos_lfs_t *fs = ctx;
    struct lfs_info info;
    osal_mutex_lock(fs->lock);
    lfs_slot_t *s = slot_at(fs, h);
    int rc = s ? lfs_stat(&fs->lfs, s->path, &info) : LFS_ERR_BADF;
    if (rc >= 0) fill_stat(fs, st, &info, s->mtime);
    osal_mutex_unlock(fs->lock);
    return to_errno(rc);
}

static int fs_stat(void *ctx, const char *path, struct stat *st)
{
    duneos_lfs_t *fs = ctx;
    struct lfs_info info;
    osal_mutex_lock(fs->lock);
    time_t t;
    int rc = fs->mounted ? duneos_lfs_stat_mtime(&fs->lfs, path, &info, DUNEOS_LFS_ATTR_MTIME, &t)
                         : LFS_ERR_NOENT;
    if (rc >= 0) fill_stat(fs, st, &info, t);
    osal_mutex_unlock(fs->lock);
    return to_errno(rc);
}

/* ---- paths --------------------------------------------------------------- */

static int fs_unlink(void *ctx, const char *path)
{
    duneos_lfs_t *fs = ctx;
    struct lfs_info info;
    osal_mutex_lock(fs->lock);
    int rc = fs->mounted ? lfs_stat(&fs->lfs, path, &info) : LFS_ERR_NOENT;
    if (rc >= 0) {
        if (path_open(fs, path))                rc = -EBUSY;
        else if (info.type == LFS_TYPE_DIR)     rc = -EISDIR;
        else                                    rc = to_errno(lfs_remove(&fs->lfs, path));
    } else {
        rc = to_errno(rc);
    }
    osal_mutex_unlock(fs->lock);
    return rc;
}

static int fs_rename(void *ctx, const char *from, const char *to)
{
    duneos_lfs_t *fs = ctx;
    osal_mutex_lock(fs->lock);
    int rc;
    if (!fs->mounted)                                rc = -ENOENT;
    else if (path_open(fs, from) || path_open(fs, to)) rc = -EBUSY;
    else                                             rc = to_errno(lfs_rename(&fs->lfs, from, to));
    osal_mutex_unlock(fs->lock);
    return rc;
}

static int fs_mkdir(void *ctx, const char *path, int mode)
{
    (void)mode;
    duneos_lfs_t *fs = ctx;
    osal_mutex_lock(fs->lock);
    int rc = fs->mounted ? to_errno(lfs_mkdir(&fs->lfs, path)) : -ENOENT;
    osal_mutex_unlock(fs->lock);
    return rc;
}

static int fs_rmdir(void *ctx, const char *path)
{
    duneos_lfs_t *fs = ctx;
    struct lfs_info info;
    osal_mutex_lock(fs->lock);
    int rc = fs->mounted ? lfs_stat(&fs->lfs, path, &info) : LFS_ERR_NOENT;
    if (rc >= 0)
        rc = info.type != LFS_TYPE_DIR ? -ENOTDIR : to_errno(lfs_remove(&fs->lfs, path));
    else
        rc = to_errno(rc);
    osal_mutex_unlock(fs->lock);
    return rc;
}

/* ---- directories --------------------------------------------------------- */

static void *fs_opendir(void *ctx, const char *path, int *err)
{
    duneos_lfs_t *fs = ctx;
    osal_mutex_lock(fs->lock);
    lfs_dirh_t *d = fs->mounted ? calloc(1, sizeof(*d)) : NULL;
    int rc = fs->mounted ? (d ? lfs_dir_open(&fs->lfs, &d->dir, path) : LFS_ERR_NOMEM)
                         : LFS_ERR_NOENT;
    osal_mutex_unlock(fs->lock);
    if (rc < 0) {
        free(d);
        *err = -to_errno(rc);
        return NULL;
    }
    return d;
}

static struct dirent *fs_readdir(void *ctx, void *dir)
{
    duneos_lfs_t *fs = ctx;
    lfs_dirh_t *d = dir;
    struct lfs_info info;
    int rc;

    osal_mutex_lock(fs->lock);
    do {
        rc = lfs_dir_read(&fs->lfs, &d->dir, &info);
    } while (rc > 0 && (strcmp(info.name, ".") == 0 || strcmp(info.name, "..") == 0));
    osal_mutex_unlock(fs->lock);

    if (rc < 0) {
        errno = -to_errno(rc);
        return NULL;
    }
    if (rc == 0) return NULL;

    memset(&d->ent, 0, sizeof(d->ent));
    d->ent.d_type = info.type == LFS_TYPE_REG ? DT_REG : DT_DIR;
    memcpy(d->ent.d_name, info.name, strnlen(info.name, sizeof(d->ent.d_name) - 1));
    return &d->ent;
}

static int fs_closedir(void *ctx, void *dir)
{
    duneos_lfs_t *fs = ctx;
    lfs_dirh_t *d = dir;
    osal_mutex_lock(fs->lock);
    int rc = lfs_dir_close(&fs->lfs, &d->dir);
    osal_mutex_unlock(fs->lock);
    free(d);
    return to_errno(rc);
}

const duneos_vfs_backend_t duneos_lfs_backend = {
    .name     = "littlefs",
    .open     = fs_open,
    .close    = fs_close,
    .read     = fs_read,
    .write    = fs_write,
    .lseek    = fs_lseek,
    .fstat    = fs_fstat,
    .fcntl    = fs_fcntl,
    .fsync    = fs_fsync,
    .stat     = fs_stat,
    .unlink   = fs_unlink,
    .rename   = fs_rename,
    .mkdir    = fs_mkdir,
    .rmdir    = fs_rmdir,
    .opendir  = fs_opendir,
    .readdir  = fs_readdir,
    .closedir = fs_closedir,
};
