/*
 * The native LittleFS backend on real images (VFS-NATIVE-01 S4, AC22).
 *
 * Two images are mounted without being formatted: one packed by
 * tools/dbt/flashimg.py (block 4096, read 256, prog 256, no time attribute) and
 * one written with the esp_littlefs component's configuration (the /data
 * partition's history). Each is read in full, written to, remounted, and its
 * superblock is read raw: the disk version and the geometry must not move. A
 * mount alone must not change a byte.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "tassert.h"
#include "duneos/vfs_lfs.h"
#include "lfs.h"

#define BLOCK 4096u

/* ---- the HAL under the backend: a file ----------------------------------- */

struct duneos_hal_flash {
    int    fd;
    size_t size;
};

int duneos_hal_flash_open(const char *label, duneos_hal_flash_t **out)
{
    (void)label; (void)out;
    return -ENOENT;
}

size_t duneos_hal_flash_size(const duneos_hal_flash_t *f)
{
    return f->size;
}

int duneos_hal_flash_read(const duneos_hal_flash_t *f, uint32_t off, void *buf, size_t n)
{
    return pread(f->fd, buf, n, off) == (ssize_t)n ? 0 : -EIO;
}

int duneos_hal_flash_write(const duneos_hal_flash_t *f, uint32_t off, const void *buf, size_t n)
{
    uint8_t cur[BLOCK];
    for (size_t i = 0; i < n;) {
        size_t chunk = n - i < sizeof cur ? n - i : sizeof cur;
        if (pread(f->fd, cur, chunk, off + i) != (ssize_t)chunk) return -EIO;
        for (size_t j = 0; j < chunk; j++)
            if (((const uint8_t *)buf)[i + j] & ~cur[j]) return -EIO;   /* a 0 -> 1 needs an erase */
        i += chunk;
    }
    return pwrite(f->fd, buf, n, off) == (ssize_t)n ? 0 : -EIO;
}

int duneos_hal_flash_erase(const duneos_hal_flash_t *f, uint32_t off, size_t n)
{
    if (off % BLOCK || n % BLOCK) return -EINVAL;
    uint8_t ff[BLOCK];
    memset(ff, 0xff, sizeof ff);
    for (size_t i = 0; i < n; i += BLOCK)
        if (pwrite(f->fd, ff, BLOCK, off + i) != BLOCK) return -EIO;
    return 0;
}

/* ---- fixtures ------------------------------------------------------------ */

typedef struct {
    char            path[96];
    int             is_dir;
    unsigned        size;
    unsigned        seed;
} entry_t;

typedef struct {
    duneos_hal_flash_t flash;
    int                fd;
    char               file[64];
} medium_t;

static int load_manifest(const char *name, entry_t *out, int max)
{
    FILE *f = fopen(name, "r");
    if (!f) return -1;
    int n = 0;
    char line[160];
    while (fgets(line, sizeof line, f) && n < max) {
        if (line[0] == '#' || line[0] == '\n') continue;
        entry_t *e = &out[n];
        memset(e, 0, sizeof *e);
        char kind[8];
        if (sscanf(line, "%7s %95s %u %u", kind, e->path, &e->size, &e->seed) < 2) continue;
        e->is_dir = strcmp(kind, "dir") == 0;
        n++;
    }
    fclose(f);
    return n;
}

static uint8_t pat(unsigned i, unsigned seed)
{
    return (uint8_t)((i * 31 + seed) & 0xff);
}

/* Expands a sparse fixture into a fresh image file, erased where nothing is stored. */
static int open_medium(medium_t *m, const char *fixture)
{
    FILE *in = fopen(fixture, "rb");
    if (!in) return -1;
    char magic[4];
    uint32_t hdr[2];
    if (fread(magic, 1, 4, in) != 4 || memcmp(magic, "LFSI", 4) != 0 ||
        fread(hdr, sizeof hdr, 1, in) != 1 || hdr[0] != BLOCK) {
        fclose(in);
        return -1;
    }
    snprintf(m->file, sizeof m->file, "./lfs_test_%d.img", (int)getpid());
    m->fd = open(m->file, O_RDWR | O_CREAT | O_TRUNC, 0600);
    m->flash.fd = m->fd;
    m->flash.size = (size_t)hdr[1] * BLOCK;

    uint8_t blk[BLOCK];
    memset(blk, 0xff, sizeof blk);
    for (uint32_t i = 0; i < hdr[1]; i++)
        if (pwrite(m->fd, blk, BLOCK, (off_t)i * BLOCK) != BLOCK) return -1;
    uint32_t idx;
    while (fread(&idx, sizeof idx, 1, in) == 1) {
        if (fread(blk, 1, BLOCK, in) != BLOCK) return -1;
        if (pwrite(m->fd, blk, BLOCK, (off_t)idx * BLOCK) != BLOCK) return -1;
    }
    fclose(in);
    return 0;
}

static void close_medium(medium_t *m)
{
    close(m->fd);
    unlink(m->file);
}

static uint64_t image_hash(const medium_t *m)
{
    uint64_t h = 1469598103934665603ull;
    uint8_t blk[BLOCK];
    for (size_t off = 0; off < m->flash.size; off += BLOCK) {
        if (pread(m->fd, blk, BLOCK, (off_t)off) != BLOCK) return 0;
        for (size_t i = 0; i < BLOCK; i++) h = (h ^ blk[i]) * 1099511628211ull;
    }
    return h;
}

typedef struct {
    uint32_t version, block_size, block_count, name_max, file_max, attr_max;
} super_t;

/* The superblock entry of whichever metadata block of the root pair is newer: the
 * magic sits 8 bytes in, and its inline struct (tag, then six words) 12 after. */
static int read_super(const medium_t *m, super_t *out)
{
    uint8_t blk[2][BLOCK];
    int ok[2] = { 0, 0 };
    uint32_t rev[2] = { 0, 0 };
    for (int b = 0; b < 2; b++) {
        if (pread(m->fd, blk[b], BLOCK, (off_t)b * BLOCK) != BLOCK) return -1;
        ok[b] = memcmp(blk[b] + 8, "littlefs", 8) == 0;
        memcpy(&rev[b], blk[b], 4);
    }
    int pick = !ok[0] ? 1 : !ok[1] ? 0 : ((int32_t)(rev[1] - rev[0]) > 0 ? 1 : 0);
    if (!ok[pick]) return -1;
    memcpy(out, blk[pick] + 20, sizeof *out);
    return 0;
}

/* ---- backend helpers ----------------------------------------------------- */

static const duneos_vfs_backend_t *be = &duneos_lfs_backend;

static int read_file(duneos_lfs_t *fs, const char *path, uint8_t *buf, size_t cap)
{
    int h = be->open(fs, path, O_RDONLY, 0);
    if (h < 0) return h;
    size_t got = 0;
    for (;;) {
        ssize_t n = be->read(fs, h, buf + got, cap - got);
        if (n < 0) { be->close(fs, h); return (int)n; }
        if (n == 0) break;
        got += (size_t)n;
    }
    be->close(fs, h);
    return (int)got;
}

static int write_file(duneos_lfs_t *fs, const char *path, const void *data, size_t n, int flags)
{
    int h = be->open(fs, path, flags, 0644);
    if (h < 0) return h;
    ssize_t w = be->write(fs, h, data, n);
    int rc = be->close(fs, h);
    return w == (ssize_t)n ? rc : -EIO;
}

static int check_file(duneos_lfs_t *fs, const entry_t *e)
{
    static uint8_t buf[40000];
    int n = read_file(fs, e->path, buf, sizeof buf);
    if (n != (int)e->size) return 0;
    for (unsigned i = 0; i < e->size; i++)
        if (buf[i] != pat(i, e->seed)) return 0;
    return 1;
}

static int dir_has(duneos_lfs_t *fs, const char *dir, const char *name)
{
    int err = 0;
    void *d = be->opendir(fs, dir, &err);
    if (!d) return 0;
    int found = 0;
    struct dirent *ent;
    while ((ent = be->readdir(fs, d))) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) found = -1000;
        if (strcmp(ent->d_name, name) == 0) found++;
    }
    be->closedir(fs, d);
    return found;
}

static void check_tree(duneos_lfs_t *fs, const entry_t *es, int n)
{
    for (int i = 0; i < n; i++) {
        struct stat st;
        CHECK_INT(be->stat(fs, es[i].path, &st), 0);
        if (es[i].is_dir) {
            CHECK(S_ISDIR(st.st_mode));
        } else {
            CHECK(S_ISREG(st.st_mode));
            CHECK_INT(st.st_size, es[i].size);
            CHECK(check_file(fs, &es[i]));
        }
        const char *slash = strrchr(es[i].path, '/');
        char parent[96];
        size_t plen = (size_t)(slash - es[i].path);
        snprintf(parent, sizeof parent, "%.*s", (int)(plen ? plen : 1), es[i].path);
        CHECK_INT(dir_has(fs, parent, slash + 1), 1);
    }
}

/* ---- one image through the whole sequence -------------------------------- */

static void exercise(const char *fixture, const char *manifest, int has_mtime)
{
    entry_t es[16];
    int n = load_manifest(manifest, es, 16);
    CHECK(n > 0);

    medium_t m;
    CHECK_INT(open_medium(&m, fixture), 0);

    super_t before, after;
    CHECK_INT(read_super(&m, &before), 0);
    CHECK_INT(before.version, 0x00020001);
    CHECK_INT(before.block_size, BLOCK);
    CHECK_INT(before.block_count, m.flash.size / BLOCK);
    CHECK_INT(before.name_max, 255);
    CHECK_INT(before.attr_max, 1022);

    /* A mount, a full read and an unmount write nothing. */
    uint64_t h0 = image_hash(&m);
    duneos_lfs_t *fs = NULL;
    CHECK_INT(duneos_lfs_mount(&m.flash, false, &fs), 0);
    if (!fs) { close_medium(&m); return; }
    uint32_t ver = 0;
    CHECK_INT(duneos_lfs_disk_version(fs, &ver), 0);
    CHECK_INT(ver, 0x00020001);
    check_tree(fs, es, n);

    for (int i = 0; i < n; i++) {
        if (es[i].is_dir) continue;
        struct stat st;
        CHECK_INT(be->stat(fs, es[i].path, &st), 0);
        if (has_mtime) CHECK_INT(st.st_mtime, 1700000000 + (long)es[i].seed);
        else           CHECK_INT(st.st_mtime, -1);
    }
    duneos_lfs_unmount(fs);
    CHECK(image_hash(&m) == h0);
    CHECK_INT(read_super(&m, &after), 0);
    CHECK(memcmp(&before, &after, sizeof before) == 0);

    /* Writes: a new file, an overwrite, a directory, a rename, an unlink. */
    CHECK_INT(duneos_lfs_mount(&m.flash, false, &fs), 0);
    static uint8_t blob[7000];
    for (unsigned i = 0; i < sizeof blob; i++) blob[i] = pat(i, 77);
    CHECK_INT(write_file(fs, "/new.bin", blob, sizeof blob, O_WRONLY | O_CREAT | O_TRUNC), 0);
    CHECK_INT(write_file(fs, "/note.txt", "hello", 5, O_WRONLY | O_CREAT | O_TRUNC), 0);
    CHECK_INT(write_file(fs, "/note.txt", " world", 6, O_WRONLY | O_APPEND), 0);
    CHECK_INT(be->mkdir(fs, "/made", 0755), 0);
    CHECK_INT(be->rename(fs, "/new.bin", "/made/moved.bin"), 0);
    CHECK_INT(write_file(fs, "/made/tmp", "x", 1, O_WRONLY | O_CREAT | O_EXCL), 0);
    CHECK_INT(be->unlink(fs, "/made/tmp"), 0);
    if (!es[0].is_dir) {
        CHECK_INT(write_file(fs, es[0].path, "short", 5, O_WRONLY | O_TRUNC), 0);
    }
    duneos_lfs_unmount(fs);

    CHECK_INT(duneos_lfs_mount(&m.flash, false, &fs), 0);
    static uint8_t back[7000];
    CHECK_INT(read_file(fs, "/made/moved.bin", back, sizeof back), (int)sizeof blob);
    CHECK(memcmp(back, blob, sizeof blob) == 0);
    CHECK_INT(read_file(fs, "/note.txt", back, sizeof back), 11);
    CHECK(memcmp(back, "hello world", 11) == 0);
    CHECK_INT(dir_has(fs, "/made", "tmp"), 0);
    int first_file = 0;
    while (first_file < n && es[first_file].is_dir) first_file++;
    CHECK_INT(read_file(fs, es[first_file].path, back, sizeof back), es[first_file].size);
    for (int i = first_file + 1; i < n; i++)
        if (!es[i].is_dir) CHECK(check_file(fs, &es[i]));
    struct stat st;
    CHECK_INT(be->stat(fs, "/note.txt", &st), 0);
    CHECK(st.st_mtime > 1700000000);
    duneos_lfs_unmount(fs);

    /* The first write left the superblock at the core's version; nothing else moved. */
    CHECK_INT(read_super(&m, &after), 0);
    CHECK_INT(after.version, 0x00020001);
    CHECK_INT(after.block_size, before.block_size);
    CHECK_INT(after.block_count, before.block_count);
    CHECK_INT(after.name_max, before.name_max);
    CHECK_INT(after.file_max, before.file_max);
    CHECK_INT(after.attr_max, before.attr_max);
    close_medium(&m);
}

static void test_images(void)
{
    exercise("fixtures/sysbin_flashimg.lfsimg", "fixtures/sysbin_manifest.txt", 0);
    exercise("fixtures/data_esp_littlefs.lfsimg", "fixtures/data_manifest.txt", 1);
}

/* ---- format semantics ---------------------------------------------------- */

static void test_blank_medium(void)
{
    medium_t m;
    CHECK_INT(open_medium(&m, "fixtures/sysbin_flashimg.lfsimg"), 0);
    uint8_t ff[BLOCK];
    memset(ff, 0xff, sizeof ff);
    for (size_t off = 0; off < m.flash.size; off += BLOCK)
        CHECK_INT(pwrite(m.fd, ff, BLOCK, (off_t)off), BLOCK);

    duneos_lfs_t *fs = NULL;
    CHECK(duneos_lfs_mount(&m.flash, false, &fs) < 0);
    CHECK(fs == NULL);

    CHECK_INT(duneos_lfs_mount(&m.flash, true, &fs), 0);
    super_t s;
    CHECK_INT(read_super(&m, &s), 0);
    CHECK_INT(s.version, 0x00020001);
    CHECK_INT(s.block_count, m.flash.size / BLOCK);
    CHECK_INT(s.name_max, 255);
    uint64_t total = 0, used = 0;
    CHECK_INT(duneos_lfs_info(fs, &total, &used), 0);
    CHECK_INT(total, m.flash.size);
    CHECK(used > 0 && used < total);
    duneos_lfs_unmount(fs);
    CHECK_INT(duneos_lfs_info(fs, &total, &used), -ENODEV);
    duneos_lfs_destroy(fs);

    uint8_t junk[BLOCK];
    memset(junk, 0x5a, sizeof junk);
    CHECK_INT(pwrite(m.fd, junk, BLOCK, 0), BLOCK);
    CHECK_INT(pwrite(m.fd, junk, BLOCK, BLOCK), BLOCK);
    CHECK(duneos_lfs_mount(&m.flash, false, &fs) < 0);
    CHECK_INT(duneos_lfs_mount(&m.flash, true, &fs), 0);
    duneos_lfs_destroy(fs);
    close_medium(&m);
}

/* ---- the POSIX behaviour esp_littlefs gave ------------------------------- */

static void test_semantics(void)
{
    medium_t m;
    CHECK_INT(open_medium(&m, "fixtures/data_esp_littlefs.lfsimg"), 0);
    duneos_lfs_t *fs = NULL;
    CHECK_INT(duneos_lfs_mount(&m.flash, false, &fs), 0);
    struct stat st;

    CHECK_INT(be->stat(fs, "/", &st), 0);
    CHECK(S_ISDIR(st.st_mode));
    CHECK_INT(be->stat(fs, "/missing", &st), -ENOENT);
    CHECK_INT(be->open(fs, "/missing", O_RDONLY, 0), -ENOENT);
    CHECK_INT(be->open(fs, "/prefs", O_RDONLY, 0), -EISDIR);

    int h = be->open(fs, "/wifi/known.yaml", O_RDONLY, 0);
    CHECK(h >= 0);
    CHECK_INT(be->fcntl(fs, h, F_GETFL, 0), O_RDONLY);
    CHECK_INT(be->fcntl(fs, h, F_SETFL, 0), -ENOSYS);
    CHECK_INT(be->fstat(fs, h, &st), 0);
    CHECK_INT(st.st_size, 210);
    CHECK_INT(st.st_mtime, 1700000011);
    CHECK_INT(st.st_blksize, BLOCK);
    CHECK_INT(be->lseek(fs, h, 0, SEEK_END), 210);
    CHECK_INT(be->lseek(fs, h, -10, SEEK_CUR), 200);
    CHECK_INT(be->lseek(fs, h, 5, SEEK_SET), 5);
    CHECK_INT(be->lseek(fs, h, 0, 99), -EINVAL);
    uint8_t one;
    CHECK_INT(be->read(fs, h, &one, 1), 1);
    CHECK_INT(one, pat(5, 11));
    CHECK_INT(be->write(fs, h, "x", 1), -EBADF);
    CHECK_INT(be->unlink(fs, "/wifi/known.yaml"), -EBUSY);
    CHECK_INT(be->rename(fs, "/wifi/known.yaml", "/wifi/other"), -EBUSY);
    CHECK_INT(be->rename(fs, "/prefs/theme.yaml", "/wifi/known.yaml"), -EBUSY);
    CHECK_INT(be->close(fs, h), 0);
    CHECK_INT(be->close(fs, h), -EBADF);
    CHECK_INT(be->read(fs, h, &one, 1), -EBADF);

    int w = be->open(fs, "/prefs/dial.yaml", O_WRONLY, 0);
    CHECK(w >= 0);
    CHECK_INT(be->fcntl(fs, w, F_GETFL, 0), O_WRONLY);
    CHECK_INT(be->read(fs, w, &one, 1), -EBADF);
    CHECK_INT(be->fsync(fs, w), 0);
    CHECK_INT(be->close(fs, w), 0);
    int rw = be->open(fs, "/prefs/dial.yaml", O_RDWR, 0);
    CHECK_INT(be->fcntl(fs, rw, F_GETFL, 0), O_RDWR);
    be->close(fs, rw);

    CHECK_INT(be->unlink(fs, "/prefs"), -EISDIR);
    CHECK_INT(be->unlink(fs, "/nope"), -ENOENT);
    CHECK_INT(be->rmdir(fs, "/prefs"), -ENOTEMPTY);
    CHECK_INT(be->rmdir(fs, "/prefs/theme.yaml"), -ENOTDIR);
    CHECK_INT(be->mkdir(fs, "/prefs", 0755), -EEXIST);
    CHECK_INT(be->mkdir(fs, "/a/b", 0755), -ENOENT);
    CHECK_INT(be->open(fs, "/prefs/theme.yaml", O_WRONLY | O_CREAT | O_EXCL, 0), -EEXIST);
    CHECK_INT(be->mkdir(fs, "/gone", 0755), 0);
    CHECK_INT(be->rmdir(fs, "/gone"), 0);

    int err = 0;
    CHECK(be->opendir(fs, "/nope", &err) == NULL);
    CHECK_INT(err, ENOENT);

    char longname[300];
    memset(longname, 'a', sizeof longname - 1);
    longname[0] = '/';
    longname[sizeof longname - 1] = '\0';
    CHECK_INT(be->open(fs, longname, O_WRONLY | O_CREAT, 0), -ENAMETOOLONG);

    int hs[DUNEOS_LFS_FILES_MAX + 1];
    int opened = 0;
    for (int i = 0; i <= DUNEOS_LFS_FILES_MAX; i++) {
        hs[i] = be->open(fs, "/prefs/theme.yaml", O_RDONLY, 0);
        if (hs[i] >= 0) opened++;
    }
    CHECK_INT(opened, DUNEOS_LFS_FILES_MAX);
    CHECK_INT(hs[DUNEOS_LFS_FILES_MAX], -ENFILE);
    for (int i = 0; i < DUNEOS_LFS_FILES_MAX; i++) be->close(fs, hs[i]);

    duneos_lfs_unmount(fs);
    CHECK_INT(be->open(fs, "/prefs/theme.yaml", O_RDONLY, 0), -ENOENT);
    CHECK_INT(be->stat(fs, "/prefs", &st), -ENOENT);
    CHECK_INT(be->mkdir(fs, "/x", 0755), -ENOENT);
    CHECK(be->opendir(fs, "/prefs", &err) == NULL);
    CHECK_INT(err, ENOENT);
    duneos_lfs_destroy(fs);
    close_medium(&m);
}

/* ---- stat: one walk, the same answers ------------------------------------ */

static void test_stat_answers(void)
{
    medium_t m;
    CHECK_INT(open_medium(&m, "fixtures/data_esp_littlefs.lfsimg"), 0);
    duneos_lfs_t *fs = NULL;
    CHECK_INT(duneos_lfs_mount(&m.flash, false, &fs), 0);
    struct stat st;

    CHECK_INT(be->stat(fs, "/wifi/known.yaml", &st), 0);
    CHECK(S_ISREG(st.st_mode));
    CHECK_INT(st.st_size, 210);
    CHECK_INT(st.st_mtime, 1700000011);
    CHECK_INT(st.st_blksize, BLOCK);

    CHECK_INT(write_file(fs, "/empty", "", 0, O_WRONLY | O_CREAT | O_TRUNC), 0);
    CHECK_INT(be->stat(fs, "/empty", &st), 0);
    CHECK(S_ISREG(st.st_mode));
    CHECK_INT(st.st_size, 0);
    CHECK(st.st_mtime > 1700000000);

    CHECK_INT(be->stat(fs, "/prefs", &st), 0);
    CHECK(S_ISDIR(st.st_mode));
    CHECK_INT(st.st_size, 0);
    CHECK_INT(st.st_mtime, -1);
    CHECK_INT(be->stat(fs, "/prefs/", &st), 0);
    CHECK(S_ISDIR(st.st_mode));
    CHECK_INT(be->stat(fs, "/", &st), 0);
    CHECK(S_ISDIR(st.st_mode));
    CHECK_INT(st.st_mtime, -1);

    CHECK_INT(be->stat(fs, "/missing", &st), -ENOENT);
    CHECK_INT(be->stat(fs, "/nope/missing", &st), -ENOENT);
    CHECK_INT(be->stat(fs, "/prefs/theme.yaml/x", &st), -ENOTDIR);
    CHECK_INT(be->stat(fs, "/prefs/theme.yaml/", &st), -ENOTDIR);

    duneos_lfs_unmount(fs);
    CHECK_INT(be->stat(fs, "/prefs", &st), -ENOENT);
    duneos_lfs_destroy(fs);

    CHECK_INT(open_medium(&m, "fixtures/sysbin_flashimg.lfsimg"), 0);
    CHECK_INT(duneos_lfs_mount(&m.flash, false, &fs), 0);
    entry_t es[16];
    int n = load_manifest("fixtures/sysbin_manifest.txt", es, 16);
    for (int i = 0; i < n; i++) {
        if (es[i].is_dir) continue;
        CHECK_INT(be->stat(fs, es[i].path, &st), 0);
        CHECK_INT(st.st_mtime, -1);
        CHECK_INT(st.st_size, es[i].size);
    }
    duneos_lfs_destroy(fs);
    close_medium(&m);
}

/* ---- the read size is not on flash ---------------------------------------- */

#define RAM_BLOCKS 96u

typedef struct {
    uint8_t mem[RAM_BLOCKS * 4096u];
} ram_t;

static int ram_rd(const struct lfs_config *c, lfs_block_t b, lfs_off_t o, void *buf, lfs_size_t n)
{
    memcpy(buf, ((ram_t *)c->context)->mem + b * 4096u + o, n);
    return 0;
}

static int ram_pr(const struct lfs_config *c, lfs_block_t b, lfs_off_t o, const void *buf, lfs_size_t n)
{
    memcpy(((ram_t *)c->context)->mem + b * 4096u + o, buf, n);
    return 0;
}

static int ram_er(const struct lfs_config *c, lfs_block_t b)
{
    memset(((ram_t *)c->context)->mem + b * 4096u, 0xff, 4096u);
    return 0;
}

static int ram_sy(const struct lfs_config *c)
{
    (void)c;
    return 0;
}

static struct lfs_config ram_cfg(ram_t *r, lfs_size_t read_size)
{
    return (struct lfs_config){
        .context = r, .read = ram_rd, .prog = ram_pr, .erase = ram_er, .sync = ram_sy,
        .read_size = read_size, .prog_size = DUNEOS_LFS_PROG_SIZE, .block_size = BLOCK,
        .block_count = RAM_BLOCKS, .block_cycles = DUNEOS_LFS_BLOCK_CYCLES,
        .cache_size = DUNEOS_LFS_CACHE_SIZE, .lookahead_size = DUNEOS_LFS_LOOKAHEAD,
    };
}

static uint32_t g_rng;

static uint32_t rnd(void)
{
    g_rng = g_rng * 1664525u + 1013904223u;
    return g_rng >> 8;
}

static void churn(lfs_t *lfs, int ops)
{
    static uint8_t buf[5000];
    for (int i = 0; i < ops; i++) {
        char a[32], b[32];
        snprintf(a, sizeof a, "/d%u/f%u", rnd() % 3, rnd() % 12);
        snprintf(b, sizeof b, "/d%u/f%u", rnd() % 3, rnd() % 12);
        char d[8];
        snprintf(d, sizeof d, "/d%u", rnd() % 3);
        unsigned size = rnd() % (sizeof buf + 1);
        for (unsigned j = 0; j < size; j++) buf[j] = (uint8_t)(rnd() >> 3);
        lfs_file_t f;
        switch (rnd() % 6) {
        case 0:
            lfs_mkdir(lfs, d);
            break;
        case 1:
        case 2:
            if (lfs_file_open(lfs, &f, a, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC) == 0) {
                lfs_file_write(lfs, &f, buf, size);
                lfs_file_close(lfs, &f);
            }
            break;
        case 3:
            if (lfs_file_open(lfs, &f, a, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_APPEND) == 0) {
                lfs_file_write(lfs, &f, buf, size % 700);
                lfs_file_close(lfs, &f);
            }
            break;
        case 4:
            lfs_remove(lfs, a);
            break;
        default:
            lfs_rename(lfs, a, b);
            break;
        }
    }
}

static void run_churn(ram_t *r, lfs_size_t read_size, int ops, int format)
{
    struct lfs_config cfg = ram_cfg(r, read_size);
    lfs_t lfs;
    if (format) CHECK_INT(lfs_format(&lfs, &cfg), 0);
    CHECK_INT(lfs_mount(&lfs, &cfg), 0);
    churn(&lfs, ops);
    CHECK_INT(lfs_unmount(&lfs), 0);
}

static uint64_t tree_hash(lfs_t *lfs, const char *path, uint64_t h)
{
    lfs_dir_t dir;
    if (lfs_dir_open(lfs, &dir, path) < 0) return h;
    struct lfs_info info;
    static uint8_t buf[5000];
    while (lfs_dir_read(lfs, &dir, &info) > 0) {
        if (!strcmp(info.name, ".") || !strcmp(info.name, "..")) continue;
        char sub[600];
        snprintf(sub, sizeof sub, "%s%s%s", path, strcmp(path, "/") ? "/" : "", info.name);
        for (const char *p = sub; *p; p++) h = (h ^ (uint8_t)*p) * 1099511628211ull;
        if (info.type == LFS_TYPE_DIR) {
            h = tree_hash(lfs, sub, h);
        } else {
            lfs_file_t f;
            if (lfs_file_open(lfs, &f, sub, LFS_O_RDONLY) == 0) {
                lfs_ssize_t n = lfs_file_read(lfs, &f, buf, sizeof buf);
                for (lfs_ssize_t i = 0; i < n; i++) h = (h ^ buf[i]) * 1099511628211ull;
                lfs_file_close(lfs, &f);
            }
        }
    }
    lfs_dir_close(lfs, &dir);
    return h;
}

static uint64_t read_back(ram_t *r, lfs_size_t read_size)
{
    struct lfs_config cfg = ram_cfg(r, read_size);
    lfs_t lfs;
    CHECK_INT(lfs_mount(&lfs, &cfg), 0);
    uint64_t h = tree_hash(&lfs, "/", 1469598103934665603ull);
    CHECK_INT(lfs_unmount(&lfs), 0);
    return h;
}

static void test_read_size_is_not_on_flash(void)
{
    static ram_t a, b, c, x;

    memset(&a, 0xff, sizeof a);
    memset(&b, 0xff, sizeof b);
    g_rng = 12345;
    run_churn(&a, 128, 1200, 1);
    g_rng = 12345;
    run_churn(&b, DUNEOS_LFS_READ_SIZE, 1200, 1);
    CHECK(memcmp(a.mem, b.mem, sizeof a.mem) == 0);
    CHECK(read_back(&a, 128) == read_back(&a, DUNEOS_LFS_READ_SIZE));
    CHECK(read_back(&b, 128) == read_back(&b, DUNEOS_LFS_READ_SIZE));

    memset(&c, 0xff, sizeof c);
    memset(&x, 0xff, sizeof x);
    g_rng = 777;
    run_churn(&c, 128, 700, 1);
    memcpy(&x, &c, sizeof x);
    uint32_t resume = g_rng;
    run_churn(&c, 128, 700, 0);
    g_rng = resume;
    run_churn(&x, DUNEOS_LFS_READ_SIZE, 700, 0);
    CHECK(memcmp(c.mem, x.mem, sizeof c.mem) == 0);
    CHECK(read_back(&c, DUNEOS_LFS_READ_SIZE) == read_back(&x, 128));
}

static unsigned g_progress;

static void count_progress(void)
{
    g_progress++;
}

/* A flash program or erase that completed is progress for a task inside a kernel section
 * on this file system (the liveness bound counts it); with no hook nothing is called. */
static void test_flash_operations_count_as_progress(void)
{
    medium_t m;
    CHECK_INT(open_medium(&m, "fixtures/sysbin_flashimg.lfsimg"), 0);
    uint8_t ff[BLOCK];
    memset(ff, 0xff, sizeof ff);
    for (size_t off = 0; off < m.flash.size; off += BLOCK)
        CHECK_INT(pwrite(m.fd, ff, BLOCK, (off_t)off), BLOCK);

    duneos_lfs_t *fs = NULL;
    g_progress = 0;
    CHECK_INT(duneos_lfs_mount(&m.flash, true, &fs), 0);
    CHECK_INT(g_progress, 0);
    duneos_lfs_destroy(fs);

    for (size_t off = 0; off < m.flash.size; off += BLOCK)
        CHECK_INT(pwrite(m.fd, ff, BLOCK, (off_t)off), BLOCK);
    duneos_lfs_progress_hook = count_progress;
    CHECK_INT(duneos_lfs_mount(&m.flash, true, &fs), 0);
    CHECK(g_progress >= 2);
    duneos_lfs_progress_hook = NULL;
    duneos_lfs_destroy(fs);
    close_medium(&m);
}

int main(void)
{
    test_flash_operations_count_as_progress();
    test_images();
    test_blank_medium();
    test_semantics();
    test_stat_answers();
    test_read_size_is_not_on_flash();
    return t_report("test_vfs_lfs");
}
