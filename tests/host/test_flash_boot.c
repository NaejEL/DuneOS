/*
 * FLASH-BOOT-01 — an ordinary boot writes nothing to flash. The shipped
 * vfs_lfs.c and third_party/littlefs run over a RAM flash that counts reads,
 * programs and erases, on an image with 27 files in /bin; each "boot" is a
 * mount, the /board.info step (board_info_sync, the code vfs.c write_board_info
 * runs, with the backend as its file) and an unmount.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "board_info.h"
#include "duneos/vfs_lfs.h"
#include "tassert.h"

#define BLOCK  4096u
#define NBLOCK 96u
#define NFILES 27

struct duneos_hal_flash { size_t size; };

static uint8_t g_mem[NBLOCK * BLOCK];
static duneos_hal_flash_t g_flash = { sizeof g_mem };
static unsigned long g_reads, g_progs, g_erases;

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
    g_progs++;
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
    g_erases++;
    memset(g_mem + off, 0xff, n);
    return 0;
}

static const duneos_vfs_backend_t *be = &duneos_lfs_backend;

static const board_info_display_t k_display = {
    .width = 170, .height = 320, .fb = true,
    .spi_host = 1, .mosi = 11, .clk = 12, .cs = 41, .dc = 16, .rst = 40, .bl = 21,
    .freq_hz = 40000000, .rotation = 1, .madctl = 96, .swap_xy = 1,
    .col_offset = 35, .row_offset = 0, .bus_shared = true,
};

static const board_info_facts_t k_with_display = {
    .board = "test-board", .psram_mb = 8, .sd_slot = true, .battery = true,
    .wifi = true, .backlight = true, .display = &k_display,
    .has_i2c0 = true, .i2c0_scl = 9, .i2c0_sda = 8,
};

static const board_info_display_t k_dsi_display = {
    .width = 480, .height = 800, .fb = true, .spi_host = BOARD_INFO_NO_SPI,
    .rst = 5, .bl = 23, .rotation = 1,
};

static const board_info_facts_t k_dsi = {
    .board = "test-dsi", .psram_mb = 32, .sd_slot = true, .wifi = true,
    .backlight = true, .display = &k_dsi_display,
};

static const board_info_facts_t k_headless = {
    .board = "test-board", .psram_mb = 0, .sd_slot = true, .wifi = true,
    .has_i2c0 = true, .i2c0_scl = 9, .i2c0_sda = 8,
};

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
    duneos_lfs_unmount(g_fs);
}

typedef struct {
    int    handle;
    char  *out;
    size_t len;
    int    always;
} io_t;

static int io_open(void *ctx, bool for_write)
{
    io_t *io = ctx;
    io->handle = for_write ? be->open(g_fs, "/board.info", O_WRONLY | O_CREAT | O_TRUNC, 0644)
                           : be->open(g_fs, "/board.info", O_RDONLY, 0);
    return io->handle < 0 ? io->handle : 0;
}

static int io_read(void *ctx, char *buf, size_t n)
{
    io_t *io = ctx;
    return io->always ? -EIO : (int)be->read(g_fs, io->handle, buf, n);
}

static void io_emit(void *ctx, const char *buf, int n)
{
    io_t *io = ctx;
    if (io->handle >= 0) be->write(g_fs, io->handle, buf, (size_t)n);
    if (io->out) {
        memcpy(io->out + io->len, buf, (size_t)n);
        io->len += (size_t)n;
    }
}

static void io_close(void *ctx) { be->close(g_fs, ((io_t *)ctx)->handle); }

static const board_info_io_t k_io = {
    .open = io_open, .read = io_read, .emit = io_emit, .close = io_close,
};

/* The shipped decide-and-write step, board_info_sync(), over the backend. `always`
 * makes every read fail, so the file is judged stale and rewritten each time. */
static int info_step(const board_info_facts_t *f, unsigned heap, size_t cap, int always)
{
    char buf[768];
    io_t io = { .always = always };
    return board_info_sync(f, heap, buf, cap, &k_io, &io);
}

static int read_all(const char *path, char *out, size_t cap)
{
    int h = be->open(g_fs, path, O_RDONLY, 0);
    if (h < 0) return h;
    size_t got = 0;
    for (;;) {
        ssize_t n = be->read(g_fs, h, out + got, cap - got);
        if (n <= 0) break;
        got += (size_t)n;
    }
    be->close(g_fs, h);
    out[got] = '\0';
    return (int)got;
}

static unsigned long stat_reads(void)
{
    unsigned long before = g_reads;
    struct stat st;
    CHECK_INT(be->stat(g_fs, "/bin/app13.dap", &st), 0);
    CHECK_INT(be->stat(g_fs, "/bin/app26.dap", &st), 0);
    return g_reads - before;
}

typedef struct {
    int           wrote[10];
    unsigned long progs[10], erases[10], reads[10];
} boots_t;

static void ten_boots(const board_info_facts_t *f, size_t cap, int always, boots_t *r)
{
    make_image();
    for (int b = 0; b < 10; b++) {
        unsigned heap = 100000u + (unsigned)((b * 733) % 2048);
        unsigned long p0 = g_progs, e0 = g_erases;
        CHECK_INT(duneos_lfs_mount(&g_flash, false, &g_fs), 0);
        r->wrote[b] = info_step(f, heap, cap, always);
        r->progs[b] = g_progs - p0;
        r->erases[b] = g_erases - e0;
        r->reads[b] = stat_reads();
        duneos_lfs_unmount(g_fs);
        printf("  boot %d: wrote %d, programs %lu, erases %lu, reads per stat pair %lu\n",
               b + 1, r->wrote[b], r->progs[b], r->erases[b], r->reads[b]);
    }
}

static void test_ten_boots(void)
{
    boots_t kept, always;
    printf("with the compare:\n");
    ten_boots(&k_with_display, 768, 0, &kept);
    printf("with an unconditional rewrite:\n");
    ten_boots(&k_with_display, 768, 1, &always);

    CHECK_INT(kept.wrote[0], 1);
    unsigned long kept_progs = 0, kept_erases = 0, always_progs = 0;
    int distinct = 0;
    for (int b = 1; b < 10; b++) {
        kept_progs += kept.progs[b];
        kept_erases += kept.erases[b];
        always_progs += always.progs[b];
        CHECK_INT(kept.reads[b], kept.reads[1]);
        if (always.reads[b] != always.reads[1]) distinct = 1;
    }
    CHECK_INT(kept_progs, 0);
    CHECK_INT(kept_erases, 0);
    CHECK(always_progs >= 9);
    CHECK(distinct);
}

static void expect_file(const board_info_facts_t *f, unsigned heap)
{
    char want[2048], got[2048];
    io_t io = { .handle = -1, .out = want };
    char buf[768];
    CHECK_INT(board_info_format(f, heap, buf, sizeof buf, io_emit, &io), 0);
    want[io.len] = '\0';
    CHECK_INT(read_all("/board.info", got, sizeof got), (int)io.len);
    CHECK_STR(got, want);
}

static void cases(const board_info_facts_t *f, size_t cap)
{
    const unsigned heap = 120000;
    make_image();
    CHECK_INT(duneos_lfs_mount(&g_flash, false, &g_fs), 0);

    CHECK_INT(info_step(f, heap, cap, 0), 1);
    expect_file(f, heap);
    CHECK_INT(info_step(f, heap, cap, 0), 0);

    CHECK_INT(be->unlink(g_fs, "/board.info"), 0);
    CHECK_INT(info_step(f, heap, cap, 0), 1);
    expect_file(f, heap);
    CHECK_INT(info_step(f, heap, cap, 0), 0);

    char whole[2048];
    int n = read_all("/board.info", whole, sizeof whole);
    CHECK(n > 40);
    CHECK_INT(put_file("/board.info", whole, (size_t)n / 2), 0);
    CHECK_INT(info_step(f, heap, cap, 0), 1);
    expect_file(f, heap);
    CHECK_INT(info_step(f, heap, cap, 0), 0);

    char longer[2200];
    memcpy(longer, whole, (size_t)n);
    memcpy(longer + n, "extra: 1\n", 9);
    CHECK_INT(put_file("/board.info", longer, (size_t)n + 9), 0);
    CHECK_INT(info_step(f, heap, cap, 0), 1);
    expect_file(f, heap);

    char *v = strstr(whole, "version: ");
    CHECK(v != NULL);
    if (v) v[9] = (v[9] == '9') ? '8' : '9';
    CHECK_INT(put_file("/board.info", whole, (size_t)n), 0);
    CHECK_INT(info_step(f, heap, cap, 0), 1);
    expect_file(f, heap);
    CHECK_INT(info_step(f, heap, cap, 0), 0);

    CHECK_INT(info_step(f, heap + 4095, cap, 0), 0);
    CHECK_INT(info_step(f, heap - 4095, cap, 0), 0);
    expect_file(f, heap);
    CHECK_INT(info_step(f, heap + 4096, cap, 0), 1);
    expect_file(f, heap + 4096);
    CHECK_INT(info_step(f, heap + 4096 - 4095, cap, 0), 0);
    CHECK_INT(info_step(f, heap - 4096, cap, 0), 1);
    expect_file(f, heap - 4096);

    CHECK_INT(info_step(f, 9999, cap, 0), 1);
    expect_file(f, 9999);
    CHECK_INT(info_step(f, 10001, cap, 0), 0);
    CHECK_INT(info_step(f, 14095, cap, 0), 1);
    expect_file(f, 14095);

    duneos_lfs_unmount(g_fs);
}

static void test_cases(void)
{
    cases(&k_with_display, 768);
    cases(&k_dsi, 768);
    cases(&k_headless, 128);
}

static void heap_text_case(const char *heap_text, unsigned heap, int want)
{
    char whole[2048], file[2200];
    make_image();
    CHECK_INT(duneos_lfs_mount(&g_flash, false, &g_fs), 0);
    CHECK_INT(info_step(&k_with_display, heap, 768, 0), 1);
    int n = read_all("/board.info", whole, sizeof whole);
    char *h = strstr(whole, "heap: ");
    CHECK(h != NULL);
    if (h) {
        size_t head = (size_t)(h - whole) + 6;
        char *nl = strchr(h, '\n');
        size_t len = (size_t)snprintf(file, sizeof file, "%.*s%s%s", (int)head, whole,
                                      heap_text, nl);
        CHECK_INT(put_file("/board.info", file, len), 0);
        CHECK_INT(info_step(&k_with_display, heap, 768, 0), want);
    }
    (void)n;
    duneos_lfs_unmount(g_fs);
}

static void test_heap_parse(void)
{
    heap_text_case("100000", 100000, 0);
    heap_text_case("0100000", 100000, 1);
    heap_text_case("0", 0, 0);
    heap_text_case("00", 0, 1);
    heap_text_case("4294967295", 4294967295u, 0);
    heap_text_case("4294967296", 0, 1);
    heap_text_case("4294967299", 3, 1);
    heap_text_case("10000000000", 1410065408u, 1);
    heap_text_case("", 100000, 1);
    heap_text_case("12a", 12, 1);
}

int main(void)
{
    test_ten_boots();
    test_cases();
    test_heap_parse();
    return t_report("test_flash_boot");
}
