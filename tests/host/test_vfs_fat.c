/*
 * The FAT backend with the FatFs it ships, over a card in memory: format, files, long names,
 * directories, the write that fails, the card taken away, and the cards FatFs must refuse.
 * Built twice: as on a board with PSRAM (sector buffers on a cache line) and without.
 */
#define _GNU_SOURCE
#include "duneos/vfs_fat.h"

#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <stdlib.h>
#include <string.h>

#include "tassert.h"

void klog_write(char level, const char *tag, const char *fmt, ...) { (void)level; (void)tag; (void)fmt; }

#define SECTOR 512u
#if CONFIG_SPIRAM
#define LINE 128u
#else
#define LINE 4u
#endif

static struct {
    uint8_t *data;
    bool     gone, write_fails, only_whole_lines;
    int      reads, writes, crooked;
} c;

static int card_read(duneos_sd_medium_t *m, void *buf, uint64_t lba, uint32_t count)
{
    if (c.gone || lba + count > m->sectors) return -EIO;
    if (c.only_whole_lines && (uintptr_t)buf % LINE) c.crooked++;
    memcpy(buf, c.data + lba * SECTOR, count * SECTOR);
    c.reads++;
    return 0;
}

static int card_write(duneos_sd_medium_t *m, const void *buf, uint64_t lba, uint32_t count)
{
    if (c.gone || c.write_fails || lba + count > m->sectors) return -EIO;
    memcpy(c.data + lba * SECTOR, buf, count * SECTOR);
    c.writes++;
    return 0;
}

static int card_status(duneos_sd_medium_t *m) { (void)m; return c.gone ? -EIO : 0; }

static duneos_sd_medium_t card(uint32_t sectors)
{
    free(c.data);
    memset(&c, 0, sizeof c);
    c.data = calloc(sectors, SECTOR);
    return (duneos_sd_medium_t){ .sectors = sectors, .sector_size = SECTOR, .read = card_read,
                                 .write = card_write, .status = card_status };
}

#define FS duneos_fat_backend

static int put(duneos_fat_t *f, const char *path, int flags, const void *p, size_t n)
{
    int h = FS.open(f, path, flags, 0644);
    if (h < 0) return h;
    ssize_t rc = FS.write(f, h, p, n);
    int closed = FS.close(f, h);
    return rc < 0 ? (int)rc : closed < 0 ? closed : (int)rc;
}

static int get(duneos_fat_t *f, const char *path, void *p, size_t n)
{
    int h = FS.open(f, path, O_RDONLY, 0);
    if (h < 0) return h;
    ssize_t rc = FS.read(f, h, p, n);
    FS.close(f, h);
    return (int)rc;
}

static int count_entries(duneos_fat_t *f, const char *path, const char *look_for, bool *found)
{
    int err = 0, n = 0;
    void *d = FS.opendir(f, path, &err);
    if (!d) return -err;
    for (struct dirent *e; (e = FS.readdir(f, d));) {
        n++;
        if (look_for && !strcmp(e->d_name, look_for)) *found = true;
    }
    FS.closedir(f, d);
    return n;
}

static void test_a_blank_card_is_formatted(duneos_fat_t *f)
{
    duneos_sd_medium_t m = card(262144);   /* 128 MiB */
    CHECK_INT(duneos_fat_mount(f, &m), -ENODEV);
    CHECK(!duneos_fat_mounted(f));
    CHECK_INT(duneos_fat_mkfs_card(&m), 0);
    c.only_whole_lines = true;
    CHECK_INT(duneos_fat_mount(f, &m), 0);
    c.only_whole_lines = false;
    CHECK_INT(c.crooked, 0);
    CHECK_INT(duneos_fat_mount(f, &m), -EBUSY);
    duneos_fat_info_t i;
    CHECK_INT(duneos_fat_info(f, &i), 0);
    CHECK_INT(i.cluster_bytes, 16384);
    CHECK_INT(i.fat_type, 16);
    CHECK(i.free_bytes == i.total_bytes && i.total_bytes > 120u << 20);
    /* an MBR with one partition, as every other system expects of a card */
    CHECK(c.data[510] == 0x55 && c.data[511] == 0xAA && c.data[446 + 4] != 0);
    duneos_fat_unmount(f);
    CHECK_INT(duneos_fat_info(f, &i), -ENODEV);
}

static void test_files(duneos_fat_t *f)
{
    duneos_sd_medium_t m = card(262144);
    CHECK_INT(duneos_fat_mkfs_card(&m), 0);
    CHECK_INT(duneos_fat_mount(f, &m), 0);
    static uint8_t big[70000], back[70000];
    for (size_t i = 0; i < sizeof big; i++) big[i] = (uint8_t)(i * 31 + (i >> 9));

    const char *name = "/A long name, with spaces and Case.config.json";
    CHECK_INT(put(f, name, O_WRONLY | O_CREAT, big, sizeof big), sizeof big);
    CHECK_INT(get(f, name, back, sizeof back), sizeof back);
    CHECK(memcmp(big, back, sizeof big) == 0);
    CHECK_INT(get(f, "/a LONG name, with spaces and case.CONFIG.json", back, 1), 1);
    bool seen = false;
    CHECK_INT(count_entries(f, "/", name + 1, &seen), 1);
    CHECK(seen);

    CHECK_INT(put(f, "/log", O_WRONLY | O_CREAT, "one", 3), 3);
    CHECK_INT(put(f, "/log", O_WRONLY | O_APPEND, "two", 3), 3);
    CHECK_INT(get(f, "/log", back, 16), 6);
    CHECK(memcmp(back, "onetwo", 6) == 0);
    CHECK_INT(put(f, "/log", O_WRONLY | O_CREAT | O_TRUNC, "x", 1), 1);
    CHECK_INT(get(f, "/log", back, 16), 1);
    CHECK_INT(put(f, "/log", O_WRONLY | O_CREAT | O_EXCL, "x", 1), -EEXIST);

    struct stat st;
    CHECK_INT(FS.stat(f, name, &st), 0);
    CHECK_INT(st.st_size, sizeof big);
    CHECK(S_ISREG(st.st_mode) && st.st_mtime > 1000000000);
    CHECK_INT(FS.stat(f, "/nothing", &st), -ENOENT);

    int h = FS.open(f, name, O_RDWR, 0);
    CHECK_INT(FS.lseek(f, h, -10, SEEK_END), sizeof big - 10);
    CHECK_INT(FS.read(f, h, back, 100), 10);
    CHECK(memcmp(back, big + sizeof big - 10, 10) == 0);
    CHECK_INT(FS.lseek(f, h, 513, SEEK_SET), 513);
    CHECK_INT(FS.write(f, h, "ab", 2), 2);
    CHECK_INT(FS.fsync(f, h), 0);
    CHECK_INT(FS.fstat(f, h, &st), 0);
    CHECK_INT(st.st_size, sizeof big);
    CHECK_INT(FS.close(f, h), 0);
    CHECK_INT(FS.close(f, h), -EBADF);

    CHECK_INT(FS.mkdir(f, "/dir", 0755), 0);
    CHECK_INT(FS.mkdir(f, "/dir", 0755), -EEXIST);
    CHECK_INT(FS.rename(f, "/log", "/dir/moved"), 0);
    CHECK_INT(FS.rmdir(f, "/dir"), -EACCES);
    CHECK_INT(FS.unlink(f, "/dir/moved"), 0);
    CHECK_INT(FS.rmdir(f, "/dir"), 0);

    int open_files[DUNEOS_FAT_FILES_MAX];
    for (int i = 0; i < DUNEOS_FAT_FILES_MAX; i++) CHECK((open_files[i] = FS.open(f, name, O_RDONLY, 0)) >= 0);
    CHECK_INT(FS.open(f, name, O_RDONLY, 0), -ENFILE);
    for (int i = 0; i < DUNEOS_FAT_FILES_MAX; i++) CHECK_INT(FS.close(f, open_files[i]), 0);

    /* what was written is there for the next mount */
    duneos_fat_unmount(f);
    CHECK_INT(FS.open(f, name, O_RDONLY, 0), -ENOENT);
    CHECK_INT(duneos_fat_mount(f, &m), 0);
    CHECK_INT(get(f, name, back, sizeof back), sizeof back);
    CHECK(back[513] == 'a' && back[514] == 'b');
    CHECK_INT(duneos_fat_format(f), 0);
    CHECK_INT(count_entries(f, "/", NULL, NULL), 0);
    duneos_fat_unmount(f);
}

static void test_a_card_that_fails(duneos_fat_t *f)
{
    duneos_sd_medium_t m = card(262144);
    CHECK_INT(duneos_fat_mkfs_card(&m), 0);
    CHECK_INT(duneos_fat_mount(f, &m), 0);
    c.write_fails = true;
    CHECK(put(f, "/x", O_WRONLY | O_CREAT, "x", 1) < 0);
    c.write_fails = false;
    duneos_fat_unmount(f);

    CHECK_INT(duneos_fat_mount(f, &m), 0);
    CHECK_INT(put(f, "/kept", O_WRONLY | O_CREAT, "x", 1), 1);
    int h = FS.open(f, "/kept", O_RDONLY, 0);
    CHECK(h >= 0);
    c.gone = true;
    char b;
    CHECK_INT(FS.read(f, h, &b, 1), -EIO);
    duneos_fat_unmount(f);           /* with a file open */
    CHECK_INT(duneos_fat_mount(f, &m), -ENODEV);
    c.gone = false;

    m.read_only = true;
    CHECK_INT(duneos_fat_mount(f, &m), 0);
    CHECK_INT(get(f, "/kept", &b, 1), 1);
    CHECK_INT(put(f, "/new", O_WRONLY | O_CREAT, "x", 1), -EACCES);
    duneos_fat_unmount(f);

    m.sector_size = 4096;
    CHECK_INT(duneos_fat_mount(f, &m), -ENODEV);
}

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static void wr32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> 8 * i); }

/* CVE-2026-6682: a FAT32 volume whose FAT size overflows when doubled puts the data area over
 * the FAT itself. */
static void test_a_forged_volume_is_refused(duneos_fat_t *f)
{
    duneos_sd_medium_t m = card(2400000);    /* over 1 GiB of 16 KiB clusters: FAT32 */
    CHECK_INT(duneos_fat_mkfs_card(&m), 0);
    CHECK_INT(duneos_fat_mount(f, &m), 0);
    duneos_fat_info_t i;
    CHECK_INT(duneos_fat_info(f, &i), 0);
    CHECK_INT(i.fat_type, 32);
    duneos_fat_unmount(f);
    uint8_t *vbr = c.data + rd32(c.data + 446 + 8) * SECTOR;
    CHECK(memcmp(vbr + 82, "FAT32", 5) == 0);
    wr32(vbr + 36, 0x80000001u);
    CHECK_INT(duneos_fat_mount(f, &m), -ENODEV);
}

int main(void)
{
    duneos_fat_t *f = duneos_fat_create();
    CHECK(f != NULL);
    test_a_blank_card_is_formatted(f);
    test_files(f);
    test_a_card_that_fails(f);
    size_t used = mallinfo2().uordblks;
    test_a_card_that_fails(f);
    CHECK_INT(mallinfo2().uordblks, used);
    test_a_forged_volume_is_refused(f);
    free(c.data);
    return t_report("test_vfs_fat");
}
