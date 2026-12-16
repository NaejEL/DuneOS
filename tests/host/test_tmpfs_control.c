/*
 * test_tmpfs_control.c — SHELL-ARGS-01: the exec-args file of the shell is
 * written below the /tmp reserve, a data file is not. Compiles the SHIPPED
 * kernel/duneos_kernel/src/vfs_tmp.c against host stand-ins (tests/host/stubs)
 * and a simulated free heap.
 */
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

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    (void)level; (void)tag; (void)fmt;
}

osal_mutex_t osal_mutex_create(void) { return (osal_mutex_t)&g_free; }
int  osal_mutex_lock(osal_mutex_t m) { (void)m; return 0; }
int  osal_mutex_unlock(osal_mutex_t m) { (void)m; return 0; }
void osal_mutex_destroy(osal_mutex_t m) { (void)m; }

void *osal_mem_alloc(size_t size, uint32_t flags)
{
    (void)flags;
    if (size > g_free) return NULL;
    g_free -= size;
    return malloc(size);
}

void osal_mem_free(void *p)
{
    if (p) g_free += sizeof(tmpfs_chunk_t);
    free(p);
}

void osal_mem_info(uint32_t flags, osal_mem_info_t *out)
{
    (void)flags;
    memset(out, 0, sizeof(*out));
    out->total_free = g_free;
}

static esp_vfs_t g_vfs;

int esp_vfs_register(const char *base, const esp_vfs_t *vfs, void *ctx)
{
    (void)base; (void)ctx;
    g_vfs = *vfs;
    return ESP_OK;
}

static void test_exec_args_below_the_reserve(void)
{
    /* the reserve is CONFIG_DUNEOS_TMPFS_RESERVE_KB (32 KiB): free sits between the floor and it */
    g_free = 20000;
    char blob[64];
    memset(blob, 'x', sizeof blob);

    int fd = g_vfs.open("/.exec_args", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(fd >= 0);
    CHECK_INT(g_vfs.write(fd, blob, sizeof blob), sizeof blob);
    g_vfs.close(fd);

    CHECK_INT(g_vfs.rename("/.exec_args", "/.exec_args.7"), 0);
    struct stat st;
    CHECK_INT(g_vfs.stat("/.exec_args.7", &st), 0);
    CHECK_INT(st.st_size, sizeof blob);
    fd = g_vfs.open("/.exec_args.7", O_RDONLY, 0);
    CHECK(fd >= 0);
    char back[64];
    CHECK_INT(g_vfs.read(fd, back, sizeof back), sizeof back);
    CHECK(memcmp(back, blob, sizeof blob) == 0);
    g_vfs.close(fd);

    fd = g_vfs.open("/data", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(fd >= 0);
    CHECK_INT(g_vfs.write(fd, blob, sizeof blob), -1);
    CHECK_INT(errno, ENOSPC);
    g_vfs.close(fd);

    g_vfs.unlink("/.exec_args.7");
    g_vfs.unlink("/data");
}

static void test_below_the_floor_is_refused(void)
{
    g_free = TMPFS_CHUNK_BYTES + TMPFS_CONTROL_FLOOR - 1;
    char blob[64] = { 0 };
    int fd = g_vfs.open("/.exec_args", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(fd >= 0);
    CHECK_INT(g_vfs.write(fd, blob, sizeof blob), -1);
    CHECK_INT(errno, ENOSPC);
    g_vfs.close(fd);
    g_vfs.unlink("/.exec_args");
}

int main(void)
{
    CHECK_INT(duneos_vfs_mount_tmp(), ESP_OK);
    test_exec_args_below_the_reserve();
    test_below_the_floor_is_refused();
    return t_report("test_tmpfs_control");
}
