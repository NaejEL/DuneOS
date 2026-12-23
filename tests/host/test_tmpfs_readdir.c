/*
 * test_tmpfs_readdir.c — TMPFS-03: `ls /tmp` lists every file.
 *
 * Compiles the SHIPPED kernel/duneos_kernel/src/vfs_tmp.c (the file is
 * #included) against host stand-ins for dirent.h and duneos/vfs.h, and drives
 * the native backend it exports. Since S2 the directory stream is opaque to the
 * VFS (the dispatch registers the pointer and never writes into it), so two
 * streams over one directory must not share a position.
 */
#include <stddef.h>
#include <stdio.h>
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

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    (void)level; (void)tag; (void)fmt;
}

duneos_vfs_t *duneos_vfs_get(void)
{
    static duneos_vfs_t v;
    return &v;
}

int duneos_vfs_waits_init(duneos_vfs_t *v) { (void)v; return 0; }

static void *s_run_ctx;

int duneos_vfs_mount_native(const char *path, const duneos_vfs_backend_t *be, void *ctx)
{
    CHECK(be == &duneos_tmpfs_backend);
    if (strcmp(path, "/run") == 0) {
        s_run_ctx = ctx;
        CHECK(ctx != NULL);
        return 0;
    }
    CHECK_STR(path, "/tmp");
    CHECK(ctx == NULL);
    return 0;
}

static const duneos_vfs_backend_t *be = &duneos_tmpfs_backend;

static void create(const char *path)
{
    int h = be->open(NULL, path, O_CREAT | O_WRONLY, 0644);
    CHECK(h >= 0);
    be->close(NULL, h);
}

static void unlink_all(void)
{
    char p[16];
    for (int i = 0; i < TMPFS_MAX_FILES; i++) {
        snprintf(p, sizeof p, "/f%d", i);
        be->unlink(NULL, p);
    }
}

static int list(char names[][TMPFS_NAME_MAX], int max)
{
    int err = 0;
    void *d = be->opendir(NULL, "/", &err);
    CHECK(d != NULL);
    if (!d) return -1;

    int n = 0;
    struct dirent *e;
    while ((e = be->readdir(NULL, d)) != NULL) {
        if (n < max) strlcpy(names[n], e->d_name, TMPFS_NAME_MAX);
        n++;
        if (n > TMPFS_MAX_FILES) break;
    }
    be->closedir(NULL, d);
    return n;
}

static void test_every_file_listed_once(void)
{
    unlink_all();
    char name[8];
    for (int i = 0; i < 8; i++) {
        snprintf(name, sizeof name, "/f%d", i);
        create(name);
    }

    char got[TMPFS_MAX_FILES + 1][TMPFS_NAME_MAX];
    CHECK_INT(list(got, TMPFS_MAX_FILES), 8);
    for (int i = 0; i < 8; i++) {
        snprintf(name, sizeof name, "f%d", i);
        CHECK_STR(got[i], name);
    }
}

static void test_two_streams_keep_their_own_position(void)
{
    int err = 0;
    void *a = be->opendir(NULL, "/", &err);
    void *b = be->opendir(NULL, "/", &err);
    CHECK(a != NULL && b != NULL && a != b);

    CHECK_STR(be->readdir(NULL, a)->d_name, "f0");
    CHECK_STR(be->readdir(NULL, a)->d_name, "f1");
    CHECK_STR(be->readdir(NULL, b)->d_name, "f0");
    CHECK_STR(be->readdir(NULL, a)->d_name, "f2");
    be->closedir(NULL, a);
    be->closedir(NULL, b);
}

static void test_holes_and_full_table(void)
{
    char got[TMPFS_MAX_FILES + 1][TMPFS_NAME_MAX];
    be->unlink(NULL, "/f2");
    be->unlink(NULL, "/f5");
    CHECK_INT(list(got, TMPFS_MAX_FILES), 6);

    char name[8];
    unlink_all();
    for (int i = 0; i < TMPFS_MAX_FILES; i++) {
        snprintf(name, sizeof name, "/f%d", i);
        create(name);
    }
    CHECK_INT(list(got, TMPFS_MAX_FILES), TMPFS_MAX_FILES);
}

static void test_empty_directory(void)
{
    char got[1][TMPFS_NAME_MAX];
    unlink_all();
    CHECK_INT(list(got, 1), 0);
}

static void test_run_is_the_same_store_under_its_own_names(void)
{
    unlink_all();
    int h = be->open(NULL, "/f0", O_CREAT | O_WRONLY, 0644);
    CHECK(h >= 0);
    be->close(NULL, h);
    h = be->open(s_run_ctx, "/f0", O_CREAT | O_WRONLY, 0644);
    CHECK(h >= 0);
    be->close(s_run_ctx, h);

    struct stat st;
    CHECK_INT(be->stat(NULL, "/f0", &st), 0);
    CHECK_INT(be->stat(s_run_ctx, "/f0", &st), 0);
    CHECK_INT(be->stat(s_run_ctx, "/f1", &st), -ENOENT);

    int err = 0;
    void *d = be->opendir(s_run_ctx, "/", &err);
    CHECK(d != NULL);
    struct dirent *e = be->readdir(s_run_ctx, d);
    CHECK(e != NULL);
    if (e) CHECK_STR(e->d_name, "f0");
    CHECK(be->readdir(s_run_ctx, d) == NULL);
    be->closedir(s_run_ctx, d);

    char got[TMPFS_MAX_FILES + 1][TMPFS_NAME_MAX];
    CHECK_INT(list(got, TMPFS_MAX_FILES), 1);

    CHECK_INT(be->unlink(s_run_ctx, "/f0"), 0);
    CHECK_INT(be->stat(s_run_ctx, "/f0", &st), -ENOENT);
    CHECK_INT(be->stat(NULL, "/f0", &st), 0);
    be->unlink(NULL, "/f0");
}

static void test_run_names_are_never_cut_and_tmp_holds_no_run_name(void)
{
    char longname[TMPFS_NAME_MAX + 8];
    memset(longname, 'a', sizeof longname);
    longname[0] = '/';
    longname[sizeof longname - 1] = '\0';
    CHECK_INT(be->open(s_run_ctx, longname, O_CREAT | O_WRONLY, 0644), -ENAMETOOLONG);

    char edge[TMPFS_NAME_MAX];
    memset(edge, 'b', sizeof edge);
    edge[0] = '/';
    edge[sizeof edge - sizeof(TMPFS_RUN_PREFIX)] = '\0';
    int h = be->open(s_run_ctx, edge, O_CREAT | O_WRONLY, 0644);
    CHECK(h >= 0);
    if (h >= 0) be->close(s_run_ctx, h);
    be->unlink(s_run_ctx, edge);

    CHECK_INT(be->open(NULL, "/run/x", O_CREAT | O_WRONLY, 0644), -EACCES);
    struct stat st;
    CHECK_INT(be->stat(NULL, "/run/x", &st), -ENOENT);
}

int main(void)
{
    CHECK_INT(duneos_vfs_mount_tmp(), 0);
    test_run_is_the_same_store_under_its_own_names();
    test_every_file_listed_once();
    test_two_streams_keep_their_own_position();
    test_holes_and_full_table();
    test_empty_directory();
    test_run_names_are_never_cut_and_tmp_holds_no_run_name();
    return t_report("test_tmpfs_readdir");
}
