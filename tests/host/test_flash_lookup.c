/*
 * FLASH-LOOKUP-01 — finding a file in flash costs a fraction of the reads. The shipped
 * vfs_lfs.c and third_party/littlefs run over a RAM flash that counts reads, on an image
 * with 27 files of 600 B in /bin and a /board.info, and the shipped `ls` decision
 * (ls_needs_stat) says when a listing stats an entry. The ceilings are what a regression
 * to a 128-byte read, to two walks per stat, or to a stat on every entry would break.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "duneos/vfs_lfs.h"
#include "ls_fmt.h"
#include "tassert.h"

#define BLOCK  4096u
#define NBLOCK 96u
#define NFILES 27

#define CEIL_STAT 50ul
#define CEIL_LS   450ul
#define CEIL_SCAN 1400ul

struct duneos_hal_flash { size_t size; };

static uint8_t g_mem[NBLOCK * BLOCK];
static duneos_hal_flash_t g_flash = { sizeof g_mem };
static unsigned long g_reads;

int duneos_hal_flash_open(const char *label, duneos_hal_flash_t **out)
{
    (void)label; (void)out;
    return -ENOENT;
}

size_t duneos_hal_flash_size(const duneos_hal_flash_t *f) { return f->size; }

int duneos_hal_flash_read(const duneos_hal_flash_t *f, uint32_t off, void *buf, size_t n)
{
    (void)f;
    g_reads++;
    memcpy(buf, g_mem + off, n);
    return 0;
}

int duneos_hal_flash_write(const duneos_hal_flash_t *f, uint32_t off, const void *buf, size_t n)
{
    (void)f;
    for (size_t i = 0; i < n; i++) {
        if (((const uint8_t *)buf)[i] & ~g_mem[off + i]) return -EIO;
        g_mem[off + i] &= ((const uint8_t *)buf)[i];
    }
    return 0;
}

int duneos_hal_flash_erase(const duneos_hal_flash_t *f, uint32_t off, size_t n)
{
    (void)f;
    if (off % BLOCK || n % BLOCK) return -EINVAL;
    memset(g_mem + off, 0xff, n);
    return 0;
}

static const duneos_vfs_backend_t *be = &duneos_lfs_backend;
static duneos_lfs_t *g_fs;

static int put_file(const char *path, const void *data, size_t n)
{
    int h = be->open(g_fs, path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (h < 0) return h;
    ssize_t w = n ? be->write(g_fs, h, data, n) : 0;
    int rc = be->close(g_fs, h);
    return w == (ssize_t)n ? rc : -EIO;
}

static void make_image(void)
{
    memset(g_mem, 0xff, sizeof g_mem);
    CHECK_INT(duneos_lfs_mount(&g_flash, true, &g_fs), 0);
    CHECK_INT(be->mkdir(g_fs, "/bin", 0755), 0);
    char name[48], body[600];
    for (int i = 0; i < NFILES; i++) {
        snprintf(name, sizeof name, "/bin/app%02d.dap", i);
        memset(body, 'a' + i % 26, sizeof body);
        CHECK_INT(put_file(name, body, sizeof body), 0);
    }
    CHECK_INT(put_file("/board.info", "board: test\n", 12), 0);
    duneos_lfs_unmount(g_fs);
    CHECK_INT(duneos_lfs_mount(&g_flash, false, &g_fs), 0);
}

static unsigned long worst_stat(void)
{
    unsigned long worst = 0;
    char name[48];
    for (int i = 0; i < NFILES; i++) {
        struct stat st;
        snprintf(name, sizeof name, "/bin/app%02d.dap", i);
        unsigned long before = g_reads;
        CHECK_INT(be->stat(g_fs, name, &st), 0);
        CHECK_INT(st.st_size, 600);
        if (g_reads - before > worst) worst = g_reads - before;
    }
    return worst;
}

static unsigned long ls_reads(const char *flags, int *stats)
{
    char *argv[] = { "ls", (char *)flags };
    ls_opts_t o;
    int first;
    ls_parse(flags ? 2 : 1, argv, &o, &first);

    unsigned long before = g_reads;
    int err = 0, listed = 0;
    *stats = 0;
    void *d = be->opendir(g_fs, "/bin", &err);
    CHECK(d != NULL);
    struct dirent *e;
    while (d && (e = be->readdir(g_fs, d)) != NULL) {
        listed++;
        if (ls_needs_stat(&o, e->d_type)) {
            struct stat st;
            char path[300];
            snprintf(path, sizeof path, "/bin/%s", e->d_name);
            CHECK_INT(be->stat(g_fs, path, &st), 0);
            (*stats)++;
        }
    }
    if (d) be->closedir(g_fs, d);
    CHECK_INT(listed, NFILES);
    return g_reads - before;
}

static unsigned long scan_reads(void)
{
    unsigned long before = g_reads;
    char name[48], buf[256];
    for (int i = 0; i < NFILES; i++) {
        snprintf(name, sizeof name, "/bin/app%02d.dap", i);
        int h = be->open(g_fs, name, O_RDONLY, 0);
        CHECK(h >= 0);
        CHECK_INT(be->read(g_fs, h, buf, 52), 52);
        CHECK_INT(be->lseek(g_fs, h, 400, SEEK_SET), 400);
        CHECK_INT(be->read(g_fs, h, buf, 200), 200);
        CHECK_INT(be->close(g_fs, h), 0);
    }
    return g_reads - before;
}

static void test_ceilings(void)
{
    make_image();

    unsigned long stat_worst = worst_stat();
    int stats;
    unsigned long plain = ls_reads(NULL, &stats);
    CHECK_INT(stats, 0);
    unsigned long scan = scan_reads();

    printf("  worst stat: %lu reads (ceiling %lu)\n", stat_worst, CEIL_STAT);
    printf("  plain ls /bin: %lu reads (ceiling %lu)\n", plain, CEIL_LS);
    printf("  manifest scan: %lu reads (ceiling %lu)\n", scan, CEIL_SCAN);

    CHECK(stat_worst <= CEIL_STAT);
    CHECK(plain <= CEIL_LS);
    CHECK(scan <= CEIL_SCAN);

    unsigned long lng = ls_reads("-l", &stats);
    CHECK_INT(stats, NFILES);
    printf("  ls -l /bin: %lu reads\n", lng);
    CHECK(lng > plain);

    duneos_lfs_unmount(g_fs);
}

int main(void)
{
    test_ceilings();
    return t_report("test_flash_lookup");
}
