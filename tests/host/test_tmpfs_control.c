/*
 * test_tmpfs_control.c — SHELL-ARGS-01: the exec-args file of the shell is
 * written below the /tmp reserve, a data file is not. Compiles the SHIPPED
 * kernel/duneos_kernel/src/vfs_tmp.c against host stand-ins (tests/host/stubs)
 * and a simulated free heap.
 */
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static size_t strlcpy(char *dst, const char *src, size_t cap)
{
    size_t n = strlen(src);
    if (cap) {
        size_t c = n < cap - 1 ? n : cap - 1;
        memcpy(dst, src, c);
        dst[c] = '\0';
    }
    return n;
}

#include "../../kernel/duneos_kernel/src/vfs_tmp.c"
#include "tassert.h"

static size_t g_free;

static int      g_lines;
static char     g_line[200];
static uint32_t g_ms = 5;

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    (void)tag;
    if (level != 'W') return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_line, sizeof g_line, fmt, ap);
    va_end(ap);
    g_lines++;
}

uint32_t osal_uptime_ms(void) { return g_ms; }
const char *osal_task_name(osal_task_t t) { (void)t; return "sh"; }

osal_mutex_t osal_mutex_create(void) { return (osal_mutex_t)&g_free; }
int  osal_mutex_lock(osal_mutex_t m) { (void)m; return 0; }
int  osal_mutex_unlock(osal_mutex_t m) { (void)m; return 0; }
void osal_mutex_destroy(osal_mutex_t m) { (void)m; }

/* Each block remembers its size, so the free heap is exact. */
void *osal_mem_alloc(size_t size, uint32_t flags)
{
    (void)flags;
    if (size > g_free) return NULL;
    g_free -= size;
    size_t *p = malloc(16 + size);
    *p = size;
    return (char *)p + 16;
}

void osal_mem_free(void *p)
{
    if (!p) return;
    size_t *b = (size_t *)(void *)((char *)p - 16);
    g_free += *b;
    free(b);
}

void osal_mem_info(uint32_t flags, osal_mem_info_t *out)
{
    (void)flags;
    memset(out, 0, sizeof(*out));
    out->total_free = g_free;
}

duneos_vfs_t *duneos_vfs_get(void)
{
    static duneos_vfs_t v;
    return &v;
}

int duneos_vfs_waits_init(duneos_vfs_t *v) { (void)v; return 0; }

int duneos_vfs_mount_native(const char *path, const duneos_vfs_backend_t *be, void *ctx)
{
    (void)path; (void)be; (void)ctx;
    return 0;
}

static const duneos_vfs_backend_t *be = &duneos_tmpfs_backend;

static int make(const char *path, const char *text)
{
    int fd = be->open(NULL, path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return fd;
    int n = (int)be->write(NULL, fd, text, strlen(text));
    be->close(NULL, fd);
    return n;
}

static void test_exec_args_below_the_reserve(void)
{
    /* the reserve is CONFIG_DUNEOS_TMPFS_RESERVE_KB (32 KiB): free sits between the floor and it */
    g_free = 20000;
    char blob[64];
    memset(blob, 'x', sizeof blob);

    int fd = be->open(NULL, "/.exec_args", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(fd >= 0);
    CHECK_INT(be->write(NULL, fd, blob, sizeof blob), sizeof blob);
    be->close(NULL, fd);

    CHECK_INT(be->rename(NULL, "/.exec_args", "/.exec_args.7"), 0);
    struct stat st;
    CHECK_INT(be->stat(NULL, "/.exec_args.7", &st), 0);
    CHECK_INT(st.st_size, sizeof blob);
    fd = be->open(NULL, "/.exec_args.7", O_RDONLY, 0);
    CHECK(fd >= 0);
    char back[64];
    CHECK_INT(be->read(NULL, fd, back, sizeof back), sizeof back);
    CHECK(memcmp(back, blob, sizeof blob) == 0);
    be->close(NULL, fd);

    fd = be->open(NULL, "/data", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(fd >= 0);
    CHECK_INT(be->write(NULL, fd, blob, sizeof blob), -ENOSPC);
    be->close(NULL, fd);

    be->unlink(NULL, "/.exec_args.7");
    be->unlink(NULL, "/data");
}

static void test_below_the_floor_is_refused(void)
{
    g_free = TMPFS_CHUNK_BYTES + TMPFS_CONTROL_FLOOR - 1;
    char blob[64] = { 0 };
    int fd = be->open(NULL, "/.exec_args", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(fd >= 0);
    CHECK_INT(be->write(NULL, fd, blob, sizeof blob), -ENOSPC);
    be->close(NULL, fd);

    /* The log says it, once in ten seconds, and only for a command's arguments. */
    CHECK_INT(g_lines, 1);
    CHECK_STR(g_line, "command not run by 'sh': no room in /tmp for its arguments (full, 10239 B of heap free)");
    CHECK(make("/.exec_args", "x") < 1);
    CHECK_INT(g_lines, 1);
    g_ms += REFUSED_LOG_MS;
    CHECK(make("/.exec_args", "x") < 1);
    CHECK_INT(g_lines, 2);
    g_ms += REFUSED_LOG_MS;
    CHECK(make("/data", "x") < 1);
    CHECK_INT(g_lines, 2);
    be->unlink(NULL, "/data");
    be->unlink(NULL, "/.exec_args");
}

static int count(void)
{
    int   err = 0, n = 0;
    void *d = be->opendir(NULL, "/", &err);
    while (be->readdir(NULL, d)) n++;
    be->closedir(NULL, d);
    return n;
}

/* More files than the table holds: the others are the heap's, and all of it comes back. */
static void test_more_files_than_the_table(void)
{
    enum { N = TMPFS_MAX_FILES * 3 };
    const size_t start = g_free = 512 * 1024;
    char name[16];
    for (int i = 0; i < N; i++) {
        snprintf(name, sizeof name, "/f%d", i);
        CHECK_INT(make(name, "text"), 4);
    }
    CHECK_INT(count(), N);
    struct stat st;
    CHECK_INT(be->stat(NULL, "/f47", &st), 0);
    CHECK_INT(st.st_size, 4);
    CHECK_INT(be->rename(NULL, "/f47", "/f3"), 0);
    CHECK_INT(count(), N - 1);

    /* `rm -r`: what is removed while the directory is read hides nothing. */
    int   err = 0, seen = 0;
    void *d = be->opendir(NULL, "/", &err);
    struct dirent *e;
    while ((e = be->readdir(NULL, d)) != NULL) {
        snprintf(name, sizeof name, "/%.8s", e->d_name);
        CHECK_INT(be->unlink(NULL, name), 0);
        seen++;
    }
    be->closedir(NULL, d);
    CHECK_INT(seen, N - 1);
    CHECK_INT(count(), 0);
    CHECK_INT(g_free, start);
    CHECK(s_extra == NULL);

    /* No entry when the heap is at the reserve, but the arguments of a command still get one. */
    for (int i = 0; i < TMPFS_MAX_FILES; i++) {
        snprintf(name, sizeof name, "/d%d", i);
        CHECK_INT(be->mkdir(NULL, name, 0777), 0);
    }
    g_free = 20000;
    CHECK_INT(be->open(NULL, "/more", O_WRONLY | O_CREAT, 0644), -ENOSPC);
    CHECK_INT(make("/.exec_args.9", "x"), 1);
    CHECK_INT(be->unlink(NULL, "/.exec_args.9"), 0);
    CHECK_INT(g_free, 20000);
    for (int i = 0; i < TMPFS_MAX_FILES; i++) {
        snprintf(name, sizeof name, "/d%d", i);
        CHECK_INT(be->rmdir(NULL, name), 0);
    }
}

/* A file removed while it is open is the opener's until it closes it, in the table and beyond. */
static void test_removed_while_open(void)
{
    const size_t start = g_free = 512 * 1024;
    char name[16];
    for (int round = 0; round < 2; round++) {
        CHECK_INT(make("/a", "first"), 5);
        int fd = be->open(NULL, "/a", O_RDWR, 0);
        CHECK(fd >= 0);
        CHECK_INT(be->unlink(NULL, "/a"), 0);
        CHECK_INT(be->open(NULL, "/a", O_RDONLY, 0), -ENOENT);
        CHECK_INT(make("/a", "second!"), 7);
        char b[16] = { 0 };
        CHECK_INT(be->read(NULL, fd, b, sizeof b), 5);
        CHECK_STR(b, "first");
        CHECK_INT(be->write(NULL, fd, "+", 1), 1);
        struct stat st;
        CHECK_INT(be->stat(NULL, "/a", &st), 0);
        CHECK_INT(st.st_size, 7);
        be->close(NULL, fd);
        CHECK_INT(be->unlink(NULL, "/a"), 0);
        if (round) break;
        for (int i = 0; i < TMPFS_MAX_FILES; i++) {
            snprintf(name, sizeof name, "/d%d", i);
            CHECK_INT(be->mkdir(NULL, name, 0777), 0);
        }
    }
    for (int i = 0; i < TMPFS_MAX_FILES; i++) {
        snprintf(name, sizeof name, "/d%d", i);
        CHECK_INT(be->rmdir(NULL, name), 0);
    }
    CHECK_INT(g_free, start);

    /* No descriptor left: no empty file is made. */
    int fds[TMPFS_MAX_FDS];
    CHECK_INT(make("/a", "x"), 1);
    for (int i = 0; i < TMPFS_MAX_FDS; i++) fds[i] = be->open(NULL, "/a", O_RDONLY, 0);
    CHECK_INT(be->open(NULL, "/b", O_WRONLY | O_CREAT, 0644), -EMFILE);
    struct stat st;
    CHECK_INT(be->stat(NULL, "/b", &st), -ENOENT);
    for (int i = 0; i < TMPFS_MAX_FDS; i++) be->close(NULL, fds[i]);
    be->unlink(NULL, "/a");
}

int main(void)
{
    CHECK_INT(duneos_vfs_mount_tmp(), 0);
    test_more_files_than_the_table();
    test_removed_while_open();
    test_exec_args_below_the_reserve();
    test_below_the_floor_is_refused();
    return t_report("test_tmpfs_control");
}
