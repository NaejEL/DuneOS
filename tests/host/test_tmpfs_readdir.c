/*
 * test_tmpfs_readdir.c — TMPFS-03: `ls /tmp` lists every file.
 *
 * Compiles the SHIPPED kernel/duneos_kernel/src/vfs_tmp.c (the file is
 * #included) against host stand-ins for esp_vfs.h, dirent.h and duneos/vfs.h,
 * and drives it through the esp_vfs_t it registers. The stand-in DIR is the
 * ESP-IDF one, so the "VFS" can do what ESP-IDF does: write dd_vfs_idx and
 * dd_rsv over the start of the directory context after opendir returns.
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

static esp_vfs_t g_vfs;

int esp_vfs_register(const char *base, const esp_vfs_t *vfs, void *ctx)
{
    (void)base; (void)ctx;
    g_vfs = *vfs;
    return ESP_OK;
}

static void create(const char *path)
{
    int fd = g_vfs.open(path, O_CREAT | O_WRONLY, 0644);
    CHECK(fd >= 0);
    g_vfs.close(fd);
}

static void unlink_all(void)
{
    char p[16];
    for (int i = 0; i < TMPFS_MAX_FILES; i++) {
        snprintf(p, sizeof p, "/f%d", i);
        g_vfs.unlink(p);
    }
}

static int list(int scribble_each_call, char names[][TMPFS_NAME_MAX], int max)
{
    DIR *d = g_vfs.opendir("/");
    CHECK(d != NULL);
    if (!d) return -1;
    d->dd_vfs_idx = 5;
    d->dd_rsv     = 3;

    int n = 0;
    struct dirent *e;
    while ((e = g_vfs.readdir(d)) != NULL) {
        if (n < max) strlcpy(names[n], e->d_name, TMPFS_NAME_MAX);
        n++;
        if (scribble_each_call) {
            d->dd_vfs_idx = 7;
            d->dd_rsv     = 1;
        }
        if (n > TMPFS_MAX_FILES) break;
    }
    g_vfs.closedir(d);
    return n;
}

static void test_context_begins_with_dir(void)
{
    CHECK_INT(offsetof(tmpfs_dir_ctx_t, dir), 0);
    CHECK(sizeof(tmpfs_dir_ctx_t) > sizeof(DIR));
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
    CHECK_INT(list(0, got, TMPFS_MAX_FILES), 8);
    for (int i = 0; i < 8; i++) {
        snprintf(name, sizeof name, "f%d", i);
        CHECK_STR(got[i], name);
    }
}

static void test_header_rewrite_between_calls_changes_nothing(void)
{
    char got[TMPFS_MAX_FILES + 1][TMPFS_NAME_MAX];
    CHECK_INT(list(1, got, TMPFS_MAX_FILES), 8);
}

static void test_holes_and_full_table(void)
{
    char got[TMPFS_MAX_FILES + 1][TMPFS_NAME_MAX];
    g_vfs.unlink("/f2");
    g_vfs.unlink("/f5");
    CHECK_INT(list(0, got, TMPFS_MAX_FILES), 6);

    char name[8];
    unlink_all();
    for (int i = 0; i < TMPFS_MAX_FILES; i++) {
        snprintf(name, sizeof name, "/f%d", i);
        create(name);
    }
    CHECK_INT(list(0, got, TMPFS_MAX_FILES), TMPFS_MAX_FILES);
}

static void test_empty_directory(void)
{
    char got[1][TMPFS_NAME_MAX];
    unlink_all();
    CHECK_INT(list(0, got, 1), 0);
}

int main(void)
{
    CHECK_INT(duneos_vfs_mount_tmp(), ESP_OK);
    test_context_begins_with_dir();
    test_every_file_listed_once();
    test_header_rewrite_between_calls_changes_nothing();
    test_holes_and_full_table();
    test_empty_directory();
    return t_report("test_tmpfs_readdir");
}
