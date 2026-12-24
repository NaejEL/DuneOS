/*
 * test_vfs_dispatch.c — the native VFS dispatch (VFS-NATIVE-01 S1) from the
 * shipped source, with fake backends: the mount lookup and the path a backend
 * sees, one fd table across backends, the table-owned F_DUPFD, -ENOSYS for a
 * missing member, EXDEV, the directory-stream registry and the fd <-> handle
 * translation of select().
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <string.h>
#include <unistd.h>

#include "duneos/vfs_dispatch.h"
#include "tassert.h"

typedef struct {
    char    last_path[64];
    char    last_to[64];
    int     next_handle;
    int     closes[16];
    int     last_handle;
    int     last_cmd;
    int     last_arg;
    int     dir_closes;
    int     select_nfds;
    fd_set  select_ready;
    int     select_ret;
} fake_t;

static fake_t a_ctx, b_ctx;

static int fk_open(void *ctx, const char *path, int flags, int mode)
{
    fake_t *f = ctx;
    (void)flags; (void)mode;
    strncpy(f->last_path, path, sizeof(f->last_path) - 1);
    if (strcmp(path, "/missing") == 0) return -ENOENT;
    return f->next_handle++;
}

static int fk_close(void *ctx, int handle)
{
    fake_t *f = ctx;
    f->closes[handle]++;
    return 0;
}

static int fk_close_eio(void *ctx, int handle)
{
    ((fake_t *)ctx)->closes[handle]++;
    return -EIO;
}

static ssize_t fk_read(void *ctx, int handle, void *buf, size_t n)
{
    fake_t *f = ctx;
    f->last_handle = handle;
    memset(buf, 'a' + handle, n);
    return (ssize_t)n;
}

static ssize_t fk_write(void *ctx, int handle, const void *buf, size_t n)
{
    fake_t *f = ctx;
    (void)buf;
    f->last_handle = handle;
    return (ssize_t)n;
}

static off_t fk_lseek(void *ctx, int handle, off_t off, int whence)
{
    fake_t *f = ctx;
    f->last_handle = handle;
    return off + whence;
}

static int fk_fstat(void *ctx, int handle, struct stat *st)
{
    fake_t *f = ctx;
    f->last_handle = handle;
    st->st_size = 1000 + handle;
    return 0;
}

static int fk_fcntl(void *ctx, int handle, int cmd, int arg)
{
    fake_t *f = ctx;
    f->last_handle = handle;
    f->last_cmd = cmd;
    f->last_arg = arg;
    return 7;
}

static int fk_ioctl(void *ctx, int handle, int cmd, void *arg)
{
    fake_t *f = ctx;
    f->last_handle = handle;
    f->last_cmd = cmd;
    *(int *)arg = 42;
    return 0;
}

static int fk_stat(void *ctx, const char *path, struct stat *st)
{
    fake_t *f = ctx;
    strncpy(f->last_path, path, sizeof(f->last_path) - 1);
    st->st_size = 5;
    return 0;
}

static int fk_unlink(void *ctx, const char *path)
{
    fake_t *f = ctx;
    strncpy(f->last_path, path, sizeof(f->last_path) - 1);
    return -EACCES;
}

static int fk_rename(void *ctx, const char *from, const char *to)
{
    fake_t *f = ctx;
    strncpy(f->last_path, from, sizeof(f->last_path) - 1);
    strncpy(f->last_to, to, sizeof(f->last_to) - 1);
    return 0;
}

static int fk_mkdir(void *ctx, const char *path, int mode)
{
    fake_t *f = ctx;
    strncpy(f->last_path, path, sizeof(f->last_path) - 1);
    f->last_arg = mode;
    return 0;
}

static char dir_token[DUNEOS_VFS_DIR_MAX + 2];
static int  dir_next;

static void *fk_opendir(void *ctx, const char *path, int *err)
{
    (void)ctx;
    if (strcmp(path, "/nodir") == 0) { *err = ENOTDIR; return NULL; }
    if (dir_next >= (int)sizeof(dir_token)) { *err = ENOMEM; return NULL; }
    return &dir_token[dir_next++];
}

static struct dirent entry;

static struct dirent *fk_readdir(void *ctx, void *dir)
{
    (void)ctx; (void)dir;
    strcpy(entry.d_name, "one");
    return &entry;
}

static int fk_closedir(void *ctx, void *dir)
{
    (void)dir;
    ((fake_t *)ctx)->dir_closes++;
    return 0;
}

static int fk_select(void *ctx, int nfds, fd_set *r, fd_set *w, fd_set *e, struct timeval *tv)
{
    fake_t *f = ctx;
    (void)tv;
    f->select_nfds = nfds;
    fd_set *sets[3] = { r, w, e };
    for (int i = 0; i < 3; i++) {
        if (!sets[i]) continue;
        for (int h = 0; h < DUNEOS_VFS_FD_MAX; h++)
            if (FD_ISSET(h, sets[i]) && !FD_ISSET(h, &f->select_ready)) FD_CLR(h, sets[i]);
    }
    return f->select_ret;
}

static const duneos_vfs_backend_t full = {
    .name = "full", .open = fk_open, .close = fk_close, .read = fk_read, .write = fk_write,
    .lseek = fk_lseek, .fstat = fk_fstat, .fcntl = fk_fcntl, .ioctl = fk_ioctl,
    .select = fk_select, .stat = fk_stat, .unlink = fk_unlink, .rename = fk_rename,
    .mkdir = fk_mkdir, .opendir = fk_opendir, .readdir = fk_readdir, .closedir = fk_closedir,
};
static const duneos_vfs_backend_t bare = { .name = "bare", .open = fk_open };

static duneos_vfs_t v;
static duneos_vfs_backend_t dev_be;

static void reset(void)
{
    memset(&a_ctx, 0, sizeof(a_ctx));
    memset(&b_ctx, 0, sizeof(b_ctx));
    memset(dir_token, 0, sizeof(dir_token));
    dir_next = 0;
    FD_ZERO(&a_ctx.select_ready);
    FD_ZERO(&b_ctx.select_ready);
    a_ctx.next_handle = 4;
    b_ctx.next_handle = 9;
    dev_be = full;
    duneos_vfs_core_init(&v);
    CHECK_INT(duneos_vfs_mount(&v.mounts, "/", &full, &a_ctx), 0);
    CHECK_INT(duneos_vfs_mount(&v.mounts, "/dev", &dev_be, &b_ctx), 0);
}

static void test_open_routes_and_strips_the_mount(void)
{
    reset();
    CHECK_INT(duneos_vfs_open(&v, "/etc/x", O_RDONLY, 0), 0);
    CHECK_STR(a_ctx.last_path, "/etc/x");
    CHECK_INT(duneos_vfs_open(&v, "/dev/input/event0", O_RDONLY, 0), 1);
    CHECK_STR(b_ctx.last_path, "/input/event0");
    CHECK_INT(duneos_vfs_open(&v, "/dev", O_RDONLY, 0), 2);
    CHECK_STR(b_ctx.last_path, "/");
    CHECK_INT(duneos_vfs_open(&v, "/devx", O_RDONLY, 0), 3);
    CHECK_STR(a_ctx.last_path, "/devx");
}

static void test_open_errors(void)
{
    reset();
    CHECK_INT(duneos_vfs_open(&v, "relative", O_RDONLY, 0), -ENOENT);
    CHECK_INT(duneos_vfs_open(&v, NULL, O_RDONLY, 0), -EFAULT);
    CHECK_INT(duneos_vfs_open(&v, "/missing", O_RDONLY, 0), -ENOENT);
    CHECK_INT(duneos_vfs_fd_count(&v.fds), 0);

    duneos_vfs_t empty;
    duneos_vfs_core_init(&empty);
    CHECK_INT(duneos_vfs_open(&empty, "/x", O_RDONLY, 0), -ENOENT);

    CHECK_INT(duneos_vfs_mount(&empty.mounts, "/", &bare, &a_ctx), 0);
    int fd = duneos_vfs_open(&empty, "/x", O_RDONLY, 0);
    CHECK_INT(fd, 0);
    char c;
    CHECK_INT(duneos_vfs_read(&empty, fd, &c, 1), -ENOSYS);
    CHECK_INT(duneos_vfs_write(&empty, fd, &c, 1), -ENOSYS);
    CHECK_INT(duneos_vfs_lseek(&empty, fd, 0, 0), -ENOSYS);
    CHECK_INT(duneos_vfs_fcntl(&empty, fd, F_GETFL, 0), -ENOSYS);
    CHECK_INT(duneos_vfs_fcntl(&empty, fd, F_GETFD, 0), 0);
    CHECK_INT(duneos_vfs_fcntl(&empty, fd, F_SETFD, FD_CLOEXEC), 0);
    CHECK_INT(duneos_vfs_fcntl(&empty, fd, F_GETFD, 0), FD_CLOEXEC);
    CHECK_INT(duneos_vfs_fcntl(&empty, fd, F_SETFD, 0), 0);
    CHECK_INT(duneos_vfs_fcntl(&empty, fd, F_GETFD, 0), 0);
    CHECK_INT(duneos_vfs_fcntl(&empty, 40, F_GETFD, 0), -EBADF);
    int cdup = duneos_vfs_fcntl(&empty, fd, F_DUPFD_CLOEXEC, 5);
    CHECK_INT(cdup, 5);
    CHECK_INT(duneos_vfs_fcntl(&empty, cdup, F_GETFD, 0), FD_CLOEXEC);
    CHECK_INT(duneos_vfs_close(&empty, cdup), 0);
    CHECK_INT(duneos_vfs_ioctl(&empty, fd, 1, NULL), -ENOSYS);
    CHECK_INT(duneos_vfs_fsync(&empty, fd), -ENOSYS);
    CHECK_INT(duneos_vfs_unlink(&empty, "/x"), -ENOSYS);
    void *d;
    CHECK_INT(duneos_vfs_opendir(&empty, "/x", &d), -ENOSYS);
    /* No fd named: a native wait, which needs the waiters (made at boot). */
    CHECK_INT(duneos_vfs_select(&empty, 0, NULL, NULL, NULL, NULL), -ENOMEM);
}

static void test_fd_calls_reach_the_owning_backend_with_its_handle(void)
{
    reset();
    int fa = duneos_vfs_open(&v, "/f", O_RDONLY, 0);
    int fb = duneos_vfs_open(&v, "/dev/g", O_RDONLY, 0);
    CHECK_INT(fa, 0);
    CHECK_INT(fb, 1);

    char buf[2];
    CHECK_INT(duneos_vfs_read(&v, fa, buf, 2), 2);
    CHECK_INT(a_ctx.last_handle, 4);
    CHECK_INT(buf[0], (char)('a' + 4));
    CHECK_INT(duneos_vfs_write(&v, fb, buf, 2), 2);
    CHECK_INT(b_ctx.last_handle, 9);
    CHECK_INT(duneos_vfs_lseek(&v, fb, 10, 2), 12);

    struct stat st;
    CHECK_INT(duneos_vfs_fstat(&v, fa, &st), 0);
    CHECK_INT(st.st_size, 1004);

    int out = 0;
    CHECK_INT(duneos_vfs_ioctl(&v, fb, 77, &out), 0);
    CHECK_INT(out, 42);
    CHECK_INT(b_ctx.last_cmd, 77);

    CHECK_INT(duneos_vfs_fcntl(&v, fa, F_SETFL, 5), 7);
    CHECK_INT(a_ctx.last_cmd, F_SETFL);
    CHECK_INT(a_ctx.last_arg, 5);

    CHECK_INT(duneos_vfs_read(&v, 5, buf, 1), -EBADF);
    CHECK_INT(duneos_vfs_read(&v, -1, buf, 1), -EBADF);
    CHECK_INT(duneos_vfs_read(&v, 64, buf, 1), -EBADF);
    CHECK_INT(duneos_vfs_close(&v, fa), 0);
    CHECK_INT(a_ctx.closes[4], 1);
    CHECK_INT(duneos_vfs_read(&v, fa, buf, 1), -EBADF);
    CHECK_INT(duneos_vfs_close(&v, fa), -EBADF);
}

static void test_a_failing_backend_close_is_returned_and_frees_the_fd(void)
{
    reset();
    dev_be.close = fk_close_eio;
    int fd = duneos_vfs_open(&v, "/dev/g", O_WRONLY, 0);
    CHECK_INT(fd, 0);
    CHECK_INT(duneos_vfs_close(&v, fd), -EIO);
    CHECK_INT(b_ctx.closes[9], 1);
    CHECK_INT(duneos_vfs_close(&v, fd), -EBADF);
    CHECK_INT(duneos_vfs_fd_count(&v.fds), 0);
}

static void test_dup_is_the_tables_and_closes_once(void)
{
    reset();
    int fd = duneos_vfs_open(&v, "/f", O_RDONLY, 0);
    int dup = duneos_vfs_fcntl(&v, fd, F_DUPFD, 10);
    CHECK_INT(dup, 10);
    CHECK_INT(a_ctx.last_cmd, 0);              /* the backend never saw it */
    char c;
    CHECK_INT(duneos_vfs_read(&v, dup, &c, 1), 1);
    CHECK_INT(a_ctx.last_handle, 4);

    CHECK_INT(duneos_vfs_close(&v, fd), 0);
    CHECK_INT(a_ctx.closes[4], 0);
    CHECK_INT(duneos_vfs_read(&v, dup, &c, 1), 1);
    CHECK_INT(duneos_vfs_close(&v, dup), 0);
    CHECK_INT(a_ctx.closes[4], 1);
    CHECK_INT(duneos_vfs_fcntl(&v, 3, F_DUPFD, 0), -EBADF);
}

static void test_a_full_table_closes_what_the_backend_opened(void)
{
    reset();
    for (int i = 0; i < DUNEOS_VFS_FD_MAX; i++) {
        a_ctx.next_handle = i % 8;
        CHECK_INT(duneos_vfs_open(&v, "/f", O_RDONLY, 0), i);
    }
    memset(a_ctx.closes, 0, sizeof(a_ctx.closes));
    a_ctx.next_handle = 3;
    CHECK_INT(duneos_vfs_open(&v, "/f", O_RDONLY, 0), -EMFILE);
    CHECK_INT(a_ctx.closes[3], 1);
}

static void test_path_calls(void)
{
    reset();
    struct stat st;
    CHECK_INT(duneos_vfs_stat(&v, "/dev/x", &st), 0);
    CHECK_STR(b_ctx.last_path, "/x");
    CHECK_INT(st.st_size, 5);
    CHECK_INT(duneos_vfs_unlink(&v, "/a"), -EACCES);
    CHECK_INT(duneos_vfs_mkdir(&v, "/d", 0755), 0);
    CHECK_INT(a_ctx.last_arg, 0755);
    CHECK_INT(duneos_vfs_rmdir(&v, "/d"), -ENOSYS);

    CHECK_INT(duneos_vfs_rename(&v, "/a", "/b"), 0);
    CHECK_STR(a_ctx.last_path, "/a");
    CHECK_STR(a_ctx.last_to, "/b");
    CHECK_INT(duneos_vfs_rename(&v, "/a", "/dev/b"), -EXDEV);
    CHECK_INT(duneos_vfs_rename(&v, "a", "/b"), -ENOENT);
}

static void test_directory_streams(void)
{
    reset();
    void *d[DUNEOS_VFS_DIR_MAX];
    for (int i = 0; i < DUNEOS_VFS_DIR_MAX; i++)
        CHECK_INT(duneos_vfs_opendir(&v, "/d", &d[i]), 0);

    void *extra = NULL;
    CHECK_INT(duneos_vfs_opendir(&v, "/d", &extra), -EMFILE);
    CHECK_INT(a_ctx.dir_closes, 1);            /* the stream that found no slot */
    CHECK(extra == NULL);

    struct dirent *e = duneos_vfs_readdir(&v, d[3]);
    CHECK(e != NULL);
    CHECK_STR(e->d_name, "one");

    CHECK_INT(duneos_vfs_closedir(&v, d[3]), 0);
    CHECK_INT(a_ctx.dir_closes, 2);
    errno = 0;
    CHECK(duneos_vfs_readdir(&v, d[3]) == NULL);
    CHECK_INT(errno, EBADF);
    CHECK_INT(duneos_vfs_closedir(&v, d[3]), -EBADF);

    CHECK_INT(duneos_vfs_opendir(&v, "/d", &extra), 0);
    CHECK_INT(duneos_vfs_opendir(&v, "/nodir", &extra), -ENOTDIR);
    CHECK_INT(duneos_vfs_opendir(&v, "rel", &extra), -ENOENT);
    errno = 0;
    CHECK(duneos_vfs_readdir(&v, NULL) == NULL);
    CHECK_INT(errno, EBADF);
}

static const char *const k_root_names[] = { "bin", "sd", "etc" };
static int                k_root_pos;
static struct dirent      k_root_ent;
static int                k_root_closes;

static void *rk_opendir(void *ctx, const char *path, int *err)
{
    (void)ctx; (void)err; (void)path;
    k_root_pos = 0;
    return &k_root_pos;
}

static struct dirent *rk_readdir(void *ctx, void *dir)
{
    (void)ctx; (void)dir;
    if (k_root_pos >= 3) return NULL;
    memset(&k_root_ent, 0, sizeof(k_root_ent));
    strcpy(k_root_ent.d_name, k_root_names[k_root_pos++]);
    k_root_ent.d_type = DT_DIR;
    return &k_root_ent;
}

static int rk_closedir(void *ctx, void *dir)
{
    (void)ctx; (void)dir;
    k_root_closes++;
    return 0;
}

static void test_root_listing_names_every_mount_point(void)
{
    reset();
    duneos_vfs_backend_t root = { .name = "root", .opendir = rk_opendir, .readdir = rk_readdir,
                                  .closedir = rk_closedir };
    duneos_vfs_core_init(&v);
    CHECK_INT(duneos_vfs_mount(&v.mounts, "/", &root, NULL), 0);
    CHECK_INT(duneos_vfs_mount(&v.mounts, "/sd", &full, &a_ctx), 0);
    CHECK_INT(duneos_vfs_mount(&v.mounts, "/proc", &full, &a_ctx), 0);
    CHECK_INT(duneos_vfs_mount(&v.mounts, "/sys", &full, &a_ctx), 0);
    CHECK_INT(duneos_vfs_mount(&v.mounts, "/dev/console", &full, &a_ctx), 0);

    void *d = NULL;
    CHECK_INT(duneos_vfs_opendir(&v, "/", &d), 0);
    const char *want[] = { "bin", "sd", "etc", "proc", "sys" };
    for (int i = 0; i < 5; i++) {
        struct dirent *e = duneos_vfs_readdir(&v, d);
        CHECK(e != NULL);
        if (e) CHECK_STR(e->d_name, want[i]);
    }
    CHECK(duneos_vfs_readdir(&v, d) == NULL);
    CHECK_INT(duneos_vfs_closedir(&v, d), 0);
    CHECK_INT(k_root_closes, 1);

    /* Any other directory is the backend's stream, untouched. */
    CHECK_INT(duneos_vfs_opendir(&v, "/etc", &d), 0);
    CHECK_INT(duneos_vfs_closedir(&v, d), 0);
}

static void test_root_listing_survives_a_mount_change(void)
{
    reset();
    duneos_vfs_backend_t root = { .name = "root", .opendir = rk_opendir, .readdir = rk_readdir,
                                  .closedir = rk_closedir };
    duneos_vfs_core_init(&v);
    CHECK_INT(duneos_vfs_mount(&v.mounts, "/", &root, NULL), 0);
    CHECK_INT(duneos_vfs_mount(&v.mounts, "/sd", &full, &a_ctx), 0);
    CHECK_INT(duneos_vfs_mount(&v.mounts, "/proc", &full, &a_ctx), 0);
    CHECK_INT(duneos_vfs_mount(&v.mounts, "/sys", &full, &a_ctx), 0);

    void *d = NULL;
    CHECK_INT(duneos_vfs_opendir(&v, "/", &d), 0);
    struct dirent *e = duneos_vfs_readdir(&v, d);
    CHECK(e != NULL);
    if (e) CHECK_STR(e->d_name, "bin");

    /* an eject moves every later index; a late mount is not part of this listing */
    CHECK_INT(duneos_vfs_unmount(&v.mounts, "/sd"), 0);
    CHECK_INT(duneos_vfs_mount(&v.mounts, "/late", &full, &a_ctx), 0);

    const char *want[] = { "sd", "etc", "proc", "sys" };
    for (int i = 0; i < 4; i++) {
        e = duneos_vfs_readdir(&v, d);
        CHECK(e != NULL);
        if (e) CHECK_STR(e->d_name, want[i]);
    }
    CHECK(duneos_vfs_readdir(&v, d) == NULL);
    CHECK_INT(duneos_vfs_closedir(&v, d), 0);
}

static void test_select_translates_fds_to_handles_and_back(void)
{
    reset();
    int f0 = duneos_vfs_open(&v, "/a", O_RDONLY, 0);       /* handle 4 */
    int f1 = duneos_vfs_open(&v, "/b", O_RDONLY, 0);   /* handle 5 */
    int f2 = duneos_vfs_fcntl(&v, f0, F_DUPFD, 0);     /* handle 4 */

    fd_set r, w;
    FD_ZERO(&r);
    FD_ZERO(&w);
    FD_SET(f0, &r);
    FD_SET(f1, &r);
    FD_SET(f2, &w);
    FD_SET(5, &a_ctx.select_ready);
    a_ctx.select_ret = 1;

    int n = duneos_vfs_select(&v, 3, &r, &w, NULL, NULL);
    CHECK_INT(a_ctx.select_nfds, 6);               /* highest handle + 1 */
    CHECK(!FD_ISSET(f0, &r));
    CHECK(FD_ISSET(f1, &r));
    CHECK_INT(n, 1);

    /* A timeout leaves no bit set. */
    FD_ZERO(&a_ctx.select_ready);
    FD_ZERO(&r);
    FD_SET(f0, &r);
    a_ctx.select_ret = 0;
    CHECK_INT(duneos_vfs_select(&v, 3, &r, NULL, NULL, NULL), 0);
    CHECK(!FD_ISSET(f0, &r));

    /* Two fds on one handle both report it, and both count. */
    FD_SET(4, &a_ctx.select_ready);
    FD_ZERO(&r);
    FD_SET(f0, &r);
    FD_SET(f2, &r);
    a_ctx.select_ret = 1;
    CHECK_INT(duneos_vfs_select(&v, 3, &r, NULL, NULL, NULL), 2);
}

static void test_select_errors(void)
{
    reset();
    int fa = duneos_vfs_open(&v, "/a", O_RDONLY, 0);
    int fb = duneos_vfs_open(&v, "/dev/b", O_RDONLY, 0);

    fd_set r;
    FD_ZERO(&r);
    FD_SET(fa, &r);
    FD_SET(fb, &r);
    CHECK_INT(duneos_vfs_select(&v, 2, &r, NULL, NULL, NULL), -EINVAL);   /* two backends */

    FD_ZERO(&r);
    FD_SET(7, &r);
    CHECK_INT(duneos_vfs_select(&v, 8, &r, NULL, NULL, NULL), -EBADF);
    CHECK_INT(duneos_vfs_select(&v, DUNEOS_VFS_FD_MAX + 1, &r, NULL, NULL, NULL), -EINVAL);
    CHECK_INT(duneos_vfs_select(&v, -1, &r, NULL, NULL, NULL), -EINVAL);

    /* A pure wait names no fd: it sleeps on a native waiter, no backend runs. */
    CHECK_INT(duneos_vfs_waits_init(&v), 0);
    struct timeval nap = { .tv_sec = 0, .tv_usec = 2000 };
    a_ctx.select_nfds = -1;
    CHECK_INT(duneos_vfs_select(&v, 0, NULL, NULL, NULL, &nap), 0);
    CHECK_INT(a_ctx.select_nfds, -1);

    a_ctx.select_ret = -EINTR;
    FD_ZERO(&r);
    FD_SET(fa, &r);
    CHECK_INT(duneos_vfs_select(&v, 1, &r, NULL, NULL, NULL), -EINTR);
}

static void test_adopt_and_handle_of(void)
{
    reset();
    int fd = duneos_vfs_adopt(&v, &full, &a_ctx, 33);
    CHECK_INT(fd, 0);
    CHECK_INT(duneos_vfs_handle_of(&v, fd, &full), 33);
    CHECK_INT(duneos_vfs_handle_of(&v, fd, &bare), -EBADF);
    CHECK_INT(duneos_vfs_handle_of(&v, 9, &full), -EBADF);

    for (int i = 1; i < DUNEOS_VFS_FD_MAX; i++) duneos_vfs_adopt(&v, &full, &a_ctx, i % 8);
    memset(a_ctx.closes, 0, sizeof(a_ctx.closes));
    CHECK_INT(duneos_vfs_adopt(&v, &full, &a_ctx, 5), -EMFILE);
    CHECK_INT(a_ctx.closes[5], 1);
}

/* ---- native waits (S2): a backend with `poll` ------------------------------- */

static volatile uint32_t pk_ready;   /* the DUNEOS_VFS_WAIT_* kinds the fake is ready for */

static int pk_poll(void *ctx, int handle, uint32_t kinds)
{
    (void)ctx; (void)handle;
    return (int)(pk_ready & kinds);
}

static int pk_poll_fails(void *ctx, int handle, uint32_t kinds)
{
    (void)ctx; (void)handle; (void)kinds;
    return -EIO;
}

static const duneos_vfs_backend_t pollable = { .name = "pollable", .open = fk_open,
                                               .close = fk_close, .poll = pk_poll };
static const duneos_vfs_backend_t poll_err = { .name = "poll_err", .open = fk_open,
                                               .close = fk_close, .poll = pk_poll_fails };

static bool all_handles(int handle, void *ctx)
{
    (void)handle; (void)ctx;
    return true;
}

static void native_reset(void)
{
    reset();
    CHECK_INT(duneos_vfs_unmount(&v.mounts, "/dev"), 0);
    CHECK_INT(duneos_vfs_mount(&v.mounts, "/dev", &pollable, &b_ctx), 0);
    CHECK_INT(duneos_vfs_waits_init(&v), 0);
    pk_ready = 0;
}

static void *notifier(void *kind)
{
    usleep(30000);
    pk_ready = (uint32_t)(uintptr_t)kind;
    duneos_vfs_notify(&v, &pollable, all_handles, NULL, (uint32_t)(uintptr_t)kind);
    return NULL;
}

static void test_a_native_select_blocks_until_notified(void)
{
    native_reset();
    int fd = duneos_vfs_open(&v, "/dev/a", O_RDONLY, 0);
    fd_set r;
    FD_ZERO(&r);
    FD_SET(fd, &r);

    pthread_t th;
    pthread_create(&th, NULL, notifier, (void *)(uintptr_t)DUNEOS_VFS_WAIT_READ);
    CHECK_INT(duneos_vfs_select(&v, fd + 1, &r, NULL, NULL, NULL), 1);
    pthread_join(th, NULL);
    CHECK(FD_ISSET(fd, &r));
    CHECK_INT(duneos_vfs_wait_active(&v.waits), 0);
    CHECK_INT(a_ctx.select_nfds, 0);            /* the backend's own select never ran */
}

static void test_a_native_select_times_out_and_polls(void)
{
    native_reset();
    int fd = duneos_vfs_open(&v, "/dev/a", O_RDONLY, 0);
    fd_set r;
    struct timeval tv = { 0, 20000 };

    FD_ZERO(&r);
    FD_SET(fd, &r);
    CHECK_INT(duneos_vfs_select(&v, fd + 1, &r, NULL, NULL, &tv), 0);
    CHECK(!FD_ISSET(fd, &r));

    struct timeval zero = { 0, 0 };
    FD_SET(fd, &r);
    CHECK_INT(duneos_vfs_select(&v, fd + 1, &r, NULL, NULL, &zero), 0);

    pk_ready = DUNEOS_VFS_WAIT_READ;
    FD_SET(fd, &r);
    CHECK_INT(duneos_vfs_select(&v, fd + 1, &r, NULL, NULL, &zero), 1);
    CHECK(FD_ISSET(fd, &r));
    CHECK_INT(duneos_vfs_wait_active(&v.waits), 0);
}

static void test_a_native_select_reports_each_kind_and_only_the_asked_ones(void)
{
    native_reset();
    int fd = duneos_vfs_open(&v, "/dev/a", O_RDWR, 0);
    pk_ready = DUNEOS_VFS_WAIT_READ | DUNEOS_VFS_WAIT_WRITE;

    fd_set r, w, e;
    FD_ZERO(&r); FD_ZERO(&w); FD_ZERO(&e);
    FD_SET(fd, &w);
    FD_SET(fd, &e);
    CHECK_INT(duneos_vfs_select(&v, fd + 1, &r, &w, &e, NULL), 1);
    CHECK(!FD_ISSET(fd, &r) && FD_ISSET(fd, &w) && !FD_ISSET(fd, &e));

    FD_SET(fd, &r);
    FD_SET(fd, &w);
    CHECK_INT(duneos_vfs_select(&v, fd + 1, &r, &w, NULL, NULL), 2);
}

static void test_a_native_select_is_ebadf_for_a_closed_fd_and_passes_a_backend_error(void)
{
    native_reset();
    fd_set r;
    FD_ZERO(&r);
    FD_SET(9, &r);
    CHECK_INT(duneos_vfs_select(&v, 10, &r, NULL, NULL, NULL), -EBADF);

    CHECK_INT(duneos_vfs_unmount(&v.mounts, "/dev"), 0);
    CHECK_INT(duneos_vfs_mount(&v.mounts, "/dev", &poll_err, &b_ctx), 0);
    int fd = duneos_vfs_open(&v, "/dev/a", O_RDONLY, 0);
    FD_ZERO(&r);
    FD_SET(fd, &r);
    CHECK_INT(duneos_vfs_select(&v, fd + 1, &r, NULL, NULL, NULL), -EIO);
}

static void test_a_set_mixing_a_native_and_a_passthrough_fd_is_refused(void)
{
    native_reset();
    int nat = duneos_vfs_open(&v, "/dev/a", O_RDONLY, 0);
    int pass = duneos_vfs_open(&v, "/etc/x", O_RDONLY, 0);
    fd_set r;
    FD_ZERO(&r);
    FD_SET(nat, &r);
    FD_SET(pass, &r);
    int nfds = (nat > pass ? nat : pass) + 1;
    struct timeval tv = { 0, 1000 };
    CHECK_INT(duneos_vfs_select(&v, nfds, &r, NULL, NULL, &tv), -EINVAL);
    CHECK_INT(a_ctx.select_nfds, 0);
}

static void *waker(void *owner)
{
    usleep(30000);
    duneos_vfs_wake_task(&v, owner);
    return NULL;
}

static void test_a_stop_wake_ends_a_native_select_with_eintr(void)
{
    native_reset();
    int fd = duneos_vfs_open(&v, "/dev/a", O_RDONLY, 0);
    fd_set r;
    FD_ZERO(&r);
    FD_SET(fd, &r);

    pthread_t th;
    pthread_create(&th, NULL, waker, osal_task_current());
    CHECK_INT(duneos_vfs_select(&v, fd + 1, &r, NULL, NULL, NULL), -EINTR);
    pthread_join(th, NULL);
    CHECK_INT(duneos_vfs_wait_active(&v.waits), 0);
}

static void test_reaping_frees_the_waiters_of_a_task(void)
{
    native_reset();
    duneos_vfs_wait_set_t watch = { 0 };
    int dead;
    CHECK(duneos_vfs_wait_begin(&v.waits, &dead, &watch) >= 0);
    CHECK(duneos_vfs_wait_begin(&v.waits, &dead, &watch) >= 0);
    CHECK_INT(duneos_vfs_reap_task(&v, &dead), 2);
    CHECK_INT(duneos_vfs_wait_active(&v.waits), 0);
}

static void test_notify_reaches_only_the_backends_fds(void)
{
    native_reset();
    CHECK_INT(duneos_vfs_notify(&v, &pollable, all_handles, NULL, DUNEOS_VFS_WAIT_READ), 0);
    int fd = duneos_vfs_open(&v, "/dev/a", O_RDONLY, 0);
    duneos_vfs_wait_set_t watch = { 0 };
    watch.mask[0] = (uint64_t)1 << fd;
    int idx = duneos_vfs_wait_begin(&v.waits, &v, &watch);
    CHECK_INT(duneos_vfs_notify(&v, &full, all_handles, NULL, DUNEOS_VFS_WAIT_READ), 0);
    CHECK_INT(duneos_vfs_notify(&v, &pollable, all_handles, NULL, DUNEOS_VFS_WAIT_READ), 1);
    bool woken = false;
    CHECK_INT(duneos_vfs_notify_isr(&v, &pollable, all_handles, NULL, DUNEOS_VFS_WAIT_READ, &woken), 1);
    duneos_vfs_wait_end(&v.waits, idx);
}

static void test_a_native_select_before_the_queues_exist_is_enomem(void)
{
    reset();
    CHECK_INT(duneos_vfs_unmount(&v.mounts, "/dev"), 0);
    CHECK_INT(duneos_vfs_mount(&v.mounts, "/dev", &pollable, &b_ctx), 0);
    int fd = duneos_vfs_open(&v, "/dev/a", O_RDONLY, 0);
    fd_set r;
    FD_ZERO(&r);
    FD_SET(fd, &r);
    struct timeval tv = { 0, 1000 };
    CHECK_INT(duneos_vfs_select(&v, fd + 1, &r, NULL, NULL, &tv), -ENOMEM);
}

static int sec_depth, sec_enters, sec_max;

static void sec_enter(void)
{
    sec_depth++;
    sec_enters++;
    if (sec_depth > sec_max) sec_max = sec_depth;
}

static void sec_leave(void)
{
    sec_depth--;
}

static int  sec_inside_open, sec_inside_read, sec_inside_close;

static int sk_open(void *ctx, const char *path, int flags, int mode)
{
    (void)ctx; (void)path; (void)flags; (void)mode;
    sec_inside_open = sec_depth;
    return 1;
}

static ssize_t sk_read(void *ctx, int handle, void *buf, size_t n)
{
    (void)ctx; (void)handle; (void)buf;
    sec_inside_read = sec_depth;
    return (ssize_t)n;
}

static int sk_close(void *ctx, int handle)
{
    (void)ctx; (void)handle;
    sec_inside_close = sec_depth;
    return 0;
}

static void test_every_call_but_a_waiting_read_runs_in_a_kernel_section(void)
{
    duneos_vfs_backend_t plain  = { .name = "plain", .open = sk_open, .read = sk_read,
                                    .write = (ssize_t (*)(void *, int, const void *, size_t))sk_read,
                                    .close = sk_close, .ioctl = fk_ioctl, .stat = fk_stat };
    duneos_vfs_backend_t waiter = plain;
    waiter.name  = "waiter";
    waiter.waits = true;
    char buf[4];
    struct stat st;

    duneos_vfs_section_enter_hook = sec_enter;
    duneos_vfs_section_leave_hook = sec_leave;

    duneos_vfs_core_init(&v);
    CHECK_INT(duneos_vfs_mount(&v.mounts, "/", &plain, &a_ctx), 0);
    CHECK_INT(duneos_vfs_mount(&v.mounts, "/dev", &waiter, &b_ctx), 0);

    int fd = duneos_vfs_open(&v, "/f", O_RDWR, 0);
    CHECK(fd >= 0);
    CHECK_INT(sec_inside_open, 1);
    CHECK_INT(duneos_vfs_read(&v, fd, buf, sizeof(buf)), 4);
    CHECK_INT(sec_inside_read, 1);
    CHECK_INT(duneos_vfs_stat(&v, "/f", &st), 0);
    CHECK_INT(duneos_vfs_close(&v, fd), 0);
    CHECK_INT(sec_inside_close, 1);
    CHECK_INT(sec_depth, 0);

    int wd = duneos_vfs_open(&v, "/dev/x", O_RDWR, 0);
    CHECK(wd >= 0);
    CHECK_INT(sec_inside_open, 1);
    int before = sec_enters;
    CHECK_INT(duneos_vfs_read(&v, wd, buf, sizeof(buf)), 4);
    CHECK_INT(sec_inside_read, 0);
    CHECK_INT(duneos_vfs_write(&v, wd, buf, sizeof(buf)), 4);
    CHECK_INT(sec_enters, before);
    CHECK_INT(duneos_vfs_ioctl(&v, wd, 1, buf), 0);
    CHECK_INT(sec_enters, before + 1);
    CHECK_INT(duneos_vfs_close(&v, wd), 0);
    CHECK_INT(sec_inside_close, 1);
    CHECK_INT(sec_depth, 0);
    CHECK_INT(sec_max, 1);

    duneos_vfs_section_enter_hook = NULL;
    duneos_vfs_section_leave_hook = NULL;
    CHECK_INT(duneos_vfs_read(&v, duneos_vfs_open(&v, "/f", O_RDWR, 0), buf, 4), 4);
    CHECK_INT(sec_depth, 0);
}

static int open_fds_now(void)
{
    int n = 0;
    for (int fd = 0; fd < DUNEOS_VFS_FD_MAX; fd++) {
        duneos_vfs_target_t t;
        if (duneos_vfs_fd_get(&v.fds, fd, &t) == 0) n++;
    }
    return n;
}

static int fds_at_last_leave = -1;

static void sec_leave_probe(void)
{
    sec_depth--;
    fds_at_last_leave = open_fds_now();
}

/* The end of a section is a safe point: the descriptor of an open must already be
 * in the table when it comes, or a stop there leaks the backend's handle. */
static void test_an_open_ends_its_section_after_the_descriptor_is_adopted(void)
{
    duneos_vfs_backend_t plain = { .name = "plain", .open = sk_open, .read = sk_read,
                                   .close = sk_close };
    duneos_vfs_section_enter_hook = sec_enter;
    duneos_vfs_section_leave_hook = sec_leave_probe;
    sec_depth = 0;
    duneos_vfs_core_init(&v);
    CHECK_INT(duneos_vfs_mount(&v.mounts, "/", &plain, &a_ctx), 0);
    CHECK_INT(open_fds_now(), 0);

    int fd = duneos_vfs_open(&v, "/f", O_RDWR, 0);
    CHECK(fd >= 0);
    CHECK_INT(fds_at_last_leave, 1);
    CHECK_INT(sec_depth, 0);
    CHECK_INT(duneos_vfs_close(&v, fd), 0);

    duneos_vfs_section_enter_hook = NULL;
    duneos_vfs_section_leave_hook = NULL;
}

/* The console passthrough: its write is a kernel section, its read waits for data outside any
 * section, a slice at a time, and runs only the read itself inside one. */
static int  cons_selects, cons_ready_after, cons_reads, cons_writes;
static int  cons_select_depth_max, cons_read_depth, cons_write_depth, cons_select_rc;
static bool cons_stop;
static bool cons_stop_after_selects;

static bool cons_stop_hook(void)
{
    return cons_stop || (cons_stop_after_selects && cons_selects >= 2);
}

static int cons_select(void *ctx, int nfds, fd_set *r, fd_set *w, fd_set *e, struct timeval *tv)
{
    (void)ctx; (void)w; (void)e;
    cons_selects++;
    if (sec_depth > cons_select_depth_max) cons_select_depth_max = sec_depth;
    CHECK(nfds > 0 && FD_ISSET(nfds - 1, r));
    CHECK(tv && tv->tv_sec == 0 && tv->tv_usec > 0 && tv->tv_usec <= 100000);
    if (cons_select_rc < 0) return cons_select_rc;
    return cons_selects > cons_ready_after ? 1 : 0;
}

static ssize_t cons_read(void *ctx, int handle, void *buf, size_t n)
{
    (void)ctx; (void)handle; (void)buf;
    cons_reads++;
    cons_read_depth = sec_depth;
    return (ssize_t)n;
}

static ssize_t cons_write(void *ctx, int handle, const void *buf, size_t n)
{
    (void)ctx; (void)handle; (void)buf;
    cons_writes++;
    cons_write_depth = sec_depth;
    return (ssize_t)n;
}

static int cons_open(void *ctx, const char *path, int flags, int mode)
{
    (void)ctx; (void)path; (void)flags; (void)mode;
    return 3;
}

static void cons_reset(void)
{
    cons_selects = cons_reads = cons_writes = 0;
    cons_ready_after = 0;
    cons_select_depth_max = cons_read_depth = cons_write_depth = -1;
    cons_select_rc = 0;
    cons_stop = cons_stop_after_selects = false;
    sec_depth = sec_enters = sec_max = 0;
}

static int cons_fd(duneos_vfs_backend_t *be)
{
    duneos_vfs_core_init(&v);
    CHECK_INT(duneos_vfs_mount(&v.mounts, "/dev/console", be, NULL), 0);
    return duneos_vfs_open(&v, "/dev/console", O_RDWR, 0);
}

static void test_a_console_read_waits_outside_a_section_and_reads_inside_one(void)
{
    duneos_vfs_backend_t be = { .name = "console", .whole_path = true, .open = cons_open,
                                .read = cons_read, .write = cons_write, .select = cons_select };
    char buf[8];
    duneos_vfs_section_enter_hook = sec_enter;
    duneos_vfs_section_leave_hook = sec_leave;
    duneos_vfs_stop_hook = cons_stop_hook;

    cons_reset();
    int fd = cons_fd(&be);
    CHECK(fd >= 0);
    cons_reset();
    cons_ready_after = 3;                       /* three idle slices, then data */
    CHECK_INT(duneos_vfs_read(&v, fd, buf, sizeof(buf)), 8);
    CHECK_INT(cons_selects, 4);
    CHECK_INT(cons_select_depth_max, 0);        /* no section across the wait */
    CHECK_INT(cons_reads, 1);
    CHECK_INT(cons_read_depth, 1);              /* the read itself is in one */
    CHECK_INT(sec_depth, 0);

    cons_reset();
    cons_ready_after = 0;                       /* data already there: one select, no delay */
    CHECK_INT(duneos_vfs_read(&v, fd, buf, sizeof(buf)), 8);
    CHECK_INT(cons_selects, 1);

    duneos_vfs_section_enter_hook = NULL;
    duneos_vfs_section_leave_hook = NULL;
    duneos_vfs_stop_hook = NULL;
}

static void test_a_console_write_runs_in_a_section(void)
{
    duneos_vfs_backend_t be = { .name = "console", .whole_path = true, .open = cons_open,
                                .read = cons_read, .write = cons_write, .select = cons_select };
    char buf[8] = "hello";
    duneos_vfs_section_enter_hook = sec_enter;
    duneos_vfs_section_leave_hook = sec_leave;
    int fd = cons_fd(&be);
    cons_reset();
    CHECK_INT(duneos_vfs_write(&v, fd, buf, sizeof(buf)), 8);
    CHECK_INT(cons_writes, 1);
    CHECK_INT(cons_write_depth, 1);
    CHECK_INT(sec_depth, 0);
    duneos_vfs_section_enter_hook = NULL;
    duneos_vfs_section_leave_hook = NULL;
}

static void test_a_stop_ends_a_console_read_between_two_slices(void)
{
    duneos_vfs_backend_t be = { .name = "console", .whole_path = true, .open = cons_open,
                                .read = cons_read, .write = cons_write, .select = cons_select };
    char buf[8];
    duneos_vfs_section_enter_hook = sec_enter;
    duneos_vfs_section_leave_hook = sec_leave;
    duneos_vfs_stop_hook = cons_stop_hook;
    int fd = cons_fd(&be);

    cons_reset();
    cons_ready_after = 1000;
    cons_stop_after_selects = true;
    CHECK_INT(duneos_vfs_read(&v, fd, buf, sizeof(buf)), -EINTR);
    CHECK_INT(cons_selects, 2);
    CHECK_INT(cons_reads, 0);                   /* nothing was read, nothing is lost */
    CHECK_INT(sec_enters, 0);

    duneos_vfs_section_enter_hook = NULL;
    duneos_vfs_section_leave_hook = NULL;
    duneos_vfs_stop_hook = NULL;
}

static void test_a_console_select_that_cannot_be_used_leaves_the_read_as_it_was(void)
{
    duneos_vfs_backend_t be = { .name = "console", .whole_path = true, .open = cons_open,
                                .read = cons_read, .write = cons_write, .select = cons_select };
    char buf[8];
    duneos_vfs_section_enter_hook = sec_enter;
    duneos_vfs_section_leave_hook = sec_leave;
    duneos_vfs_stop_hook = cons_stop_hook;
    int fd = cons_fd(&be);

    cons_reset();
    cons_select_rc = -ENOTSUP;
    CHECK_INT(duneos_vfs_read(&v, fd, buf, sizeof(buf)), 8);
    CHECK_INT(cons_reads, 1);
    CHECK_INT(cons_read_depth, 0);              /* the plain blocking read: no section, as before */

    duneos_vfs_section_enter_hook = NULL;
    duneos_vfs_section_leave_hook = NULL;
    duneos_vfs_stop_hook = NULL;
}

int main(void)
{
    test_a_console_read_waits_outside_a_section_and_reads_inside_one();
    test_a_console_write_runs_in_a_section();
    test_a_stop_ends_a_console_read_between_two_slices();
    test_a_console_select_that_cannot_be_used_leaves_the_read_as_it_was();
    test_an_open_ends_its_section_after_the_descriptor_is_adopted();
    test_every_call_but_a_waiting_read_runs_in_a_kernel_section();
    test_a_native_select_blocks_until_notified();
    test_a_native_select_times_out_and_polls();
    test_a_native_select_reports_each_kind_and_only_the_asked_ones();
    test_a_native_select_is_ebadf_for_a_closed_fd_and_passes_a_backend_error();
    test_a_set_mixing_a_native_and_a_passthrough_fd_is_refused();
    test_a_stop_wake_ends_a_native_select_with_eintr();
    test_reaping_frees_the_waiters_of_a_task();
    test_notify_reaches_only_the_backends_fds();
    test_a_native_select_before_the_queues_exist_is_enomem();
    test_open_routes_and_strips_the_mount();
    test_open_errors();
    test_fd_calls_reach_the_owning_backend_with_its_handle();
    test_a_failing_backend_close_is_returned_and_frees_the_fd();
    test_dup_is_the_tables_and_closes_once();
    test_a_full_table_closes_what_the_backend_opened();
    test_path_calls();
    test_directory_streams();
    test_root_listing_names_every_mount_point();
    test_root_listing_survives_a_mount_change();
    test_select_translates_fds_to_handles_and_back();
    test_select_errors();
    test_adopt_and_handle_of();
    return t_report("test_vfs_dispatch");
}
