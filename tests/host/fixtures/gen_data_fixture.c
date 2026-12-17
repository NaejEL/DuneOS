/*
 * Writes data_esp_littlefs.lfsimg with the configuration the esp_littlefs 1.21.1
 * component ran with on the device before VFS-NATIVE-01 S4: 4096-byte blocks,
 * 128-byte reads and programs, a 512-byte cache, a 128-byte lookahead, 512 block
 * cycles, name_max/file_max/attr_max left at the core's defaults, and the
 * modification time in attribute 't' (a time_t, written on every sync of a
 * writable file). Files are written the way its vfs_littlefs_open/close do: opened
 * with the attribute config, synced on open, closed with a fresh time.
 *
 * Built against the core that component bundles (src/littlefs in the
 * joltwallet__littlefs_1.21.1 package), not the repository's submodule:
 *
 *   cc -std=c17 -DLFS_NO_DEBUG -DLFS_NO_WARN -DLFS_NO_ERROR -I<core> \
 *      gen_data_fixture.c <core>/lfs.c <core>/lfs_util.c -o gen && ./gen out.lfsimg
 *
 * Not part of `make test`: the component is not in this repository.
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "lfs.h"

#define BLOCK 4096u
#define BLOCKS 64u

static uint8_t g_mem[BLOCK * BLOCKS];

static int rd(const struct lfs_config *c, lfs_block_t b, lfs_off_t o, void *buf, lfs_size_t n)
{
    (void)c;
    memcpy(buf, g_mem + b * BLOCK + o, n);
    return 0;
}

static int pr(const struct lfs_config *c, lfs_block_t b, lfs_off_t o, const void *buf, lfs_size_t n)
{
    (void)c;
    memcpy(g_mem + b * BLOCK + o, buf, n);
    return 0;
}

static int er(const struct lfs_config *c, lfs_block_t b)
{
    (void)c;
    memset(g_mem + b * BLOCK, 0xff, BLOCK);
    return 0;
}

static int sy(const struct lfs_config *c)
{
    (void)c;
    return 0;
}

static lfs_t lfs;
static struct lfs_config cfg = {
    .read = rd, .prog = pr, .erase = er, .sync = sy,
    .read_size = 128, .prog_size = 128, .block_size = BLOCK, .block_count = 0,
    .block_cycles = 512, .cache_size = 512, .lookahead_size = 128,
};

static void put(const char *path, unsigned size, unsigned seed, int rewrites)
{
    uint8_t cache[512];
    for (int pass = 0; pass <= rewrites; pass++) {
        time_t mtime = 1700000000 + (time_t)seed;
        struct lfs_attr attr = { .type = 't', .buffer = &mtime, .size = sizeof(mtime) };
        struct lfs_file_config fc = { .buffer = cache, .attrs = &attr, .attr_count = 1 };
        lfs_file_t f;
        int flags = LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC;
        if (lfs_file_opencfg(&lfs, &f, path, flags, &fc) < 0 || lfs_file_sync(&lfs, &f) < 0) exit(2);
        for (unsigned i = 0; i < size; i++) {
            uint8_t b = (uint8_t)((i * 31 + seed + (pass < rewrites ? 99 : 0)) & 0xff);
            if (lfs_file_write(&lfs, &f, &b, 1) != 1) exit(3);
        }
        if (lfs_file_close(&lfs, &f) < 0) exit(4);
    }
}

int main(int argc, char **argv)
{
    if (argc != 2) return 1;
    memset(g_mem, 0xff, sizeof(g_mem));
    cfg.block_count = BLOCKS;
    if (lfs_format(&lfs, &cfg) < 0) return 5;
    cfg.block_count = 0;
    if (lfs_mount(&lfs, &cfg) < 0) return 6;

    lfs_mkdir(&lfs, "/wifi");
    lfs_mkdir(&lfs, "/prefs");
    lfs_mkdir(&lfs, "/scores");
    put("/wifi/known.yaml", 210, 11, 3);
    put("/prefs/theme.yaml", 40, 12, 1);
    put("/prefs/dial.yaml", 8, 13, 0);
    put("/scores/snake.bin", 9000, 14, 1);
    put("/prefs/old.yaml", 55, 15, 0);
    lfs_remove(&lfs, "/prefs/old.yaml");
    lfs_unmount(&lfs);

    FILE *out = fopen(argv[1], "wb");
    if (!out) return 7;
    uint32_t hdr[2] = { BLOCK, BLOCKS };
    fwrite("LFSI", 1, 4, out);
    fwrite(hdr, sizeof hdr, 1, out);
    for (uint32_t i = 0; i < BLOCKS; i++) {
        int blank = 1;
        for (uint32_t j = 0; j < BLOCK; j++)
            if (g_mem[i * BLOCK + j] != 0xff) { blank = 0; break; }
        if (blank) continue;
        fwrite(&i, sizeof i, 1, out);
        fwrite(g_mem + i * BLOCK, 1, BLOCK, out);
    }
    fclose(out);
    return 0;
}
