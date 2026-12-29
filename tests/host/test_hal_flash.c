/*
 * The shipped hal_flash.c on a simulated chip: its own interface, what it answers ESP-IDF, and the
 * real LittleFS on top, with the power cut at every command that writes.
 */
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include <fcntl.h>

#include "tassert.h"
#include "fake_chip.h"
#include "duneos/hal_flash.h"
#include "duneos/klog.h"
#include "duneos/vfs_lfs.h"

nor_sim_t fake_sim;
uint8_t  *fake_cache;
unsigned  fake_stopped, fake_stops, fake_faults, fake_restarts;
uint64_t  fake_stop_us, fake_longest_us;
pthread_mutex_t fake_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_t fake_owner;
const uint8_t *fake_far;
size_t    fake_far_n;
int       fake_map_rc;
#ifdef FAKE_ROOM
unsigned  fake_flushes;
const uint8_t *fake_window;
uint32_t  fake_window_n, fake_read_lines;
bool      fake_quad_off = FAKE_ROOM == 0;     /* one of the two builds */
#endif

void klog_write(char level, const char *tag, const char *fmt, ...) { (void)level; (void)tag; (void)fmt; }

esp_err_t __wrap_esp_flash_read(esp_flash_t *chip, void *buf, uint32_t at, uint32_t n);
esp_err_t __wrap_esp_flash_write(esp_flash_t *chip, const void *buf, uint32_t at, uint32_t n);
esp_err_t __wrap_esp_flash_erase_region(esp_flash_t *chip, uint32_t at, uint32_t n);

#define DATA_AT   0x490000u
#define DATA_SIZE 0x20000u         /* 32 blocks: small, so that a cut lands in every kind of write */

static unsigned rows;
static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }

static void row(uint8_t type, uint8_t sub, uint32_t at, uint32_t size, const char *label, uint32_t flags)
{
    uint8_t *e = fake_sim.mem + LL_FLASH_TABLE_AT + 32 * rows++;
    memset(e, 0, 32);
    e[0] = 0xAA, e[1] = 0x50, e[2] = type, e[3] = sub;
    put32(e + 4, at), put32(e + 8, size), put32(e + 28, flags);
    memcpy(e + 12, label, strlen(label));
}

static void chip_with_a_table(void)
{
    sim_init(&fake_sim);
    row(1, 2, 0x9000, 0x6000, "nvs", 0);
    row(1, 1, 0xF000, 0x1000, "phy_init", 2);
    row(0, 0, 0x10000, 0x280000, "factory", 0);
    row(1, 0x83, 0x290000, 0x200000, "sysbin", 0);
    row(1, 0x83, DATA_AT, DATA_SIZE, "userdata", 0);
    uint8_t *e = fake_sim.mem + LL_FLASH_TABLE_AT + 32 * rows;
    e[0] = e[1] = 0xEB;
    ll_flash_md5(fake_sim.mem + LL_FLASH_TABLE_AT, 32 * rows, e + 16);
}

static void test_interface(duneos_hal_flash_t *f)
{
    static uint8_t a[5000], b[5000];
    duneos_hal_flash_t *none;
    CHECK_INT(duneos_hal_flash_open("factory", &none), -ENOENT);
    CHECK_INT(duneos_hal_flash_size(f), DATA_SIZE);
    for (unsigned i = 0; i < sizeof a; i++) a[i] = (uint8_t)(i * 13 + 1);

    /* Any length, any alignment, read back through the window. */
    CHECK_INT(duneos_hal_flash_erase(f, 0, 8192), 0);
    CHECK_INT(duneos_hal_flash_write(f, 3, a, sizeof a), 0);
    CHECK_INT(duneos_hal_flash_read(f, 3, b, sizeof b), 0);
    CHECK_INT(memcmp(a, b, sizeof a), 0);
    CHECK_INT(duneos_hal_flash_erase(f, 4096, 4096), 0);
    CHECK_INT(duneos_hal_flash_read(f, 4096, b, 16), 0);
    CHECK_INT(b[0], 0xFF);

    /* From a memory the stopped flash cannot be left from. */
    fake_far = a, fake_far_n = sizeof a;
    CHECK_INT(duneos_hal_flash_write(f, 4099, a, 900), 0);
    fake_far = NULL;
    CHECK_INT(duneos_hal_flash_read(f, 4099, b, 900), 0);
    CHECK_INT(memcmp(a, b, 900), 0);

    /* Not a byte outside the partition, however it is asked. */
    unsigned writes = fake_sim.writes;
    CHECK_INT(duneos_hal_flash_write(f, DATA_SIZE - 1, a, 2), -EINVAL);
    CHECK_INT(duneos_hal_flash_write(f, 0xFFFFFFFFu, a, 2), -EINVAL);
    CHECK_INT(duneos_hal_flash_write(f, 4, a, SIZE_MAX - 2), -EINVAL);
    CHECK_INT(duneos_hal_flash_erase(f, DATA_SIZE, 4096), -EINVAL);
    CHECK_INT(duneos_hal_flash_erase(f, 100, 4096), -EINVAL);
    CHECK_INT(duneos_hal_flash_erase(f, 0, 100), -EINVAL);
    CHECK_INT(duneos_hal_flash_read(f, DATA_SIZE - 1, b, 2), -EINVAL);
    CHECK_INT(fake_sim.writes, writes);
    CHECK(fake_longest_us < 100000);
}

/* The bytes are in the caches when they change: written, read, erased, read, at the mapped address
 * and by the call, for places and lengths that share cache lines and pages with their neighbours. */
static void test_what_the_caches_hold(duneos_hal_flash_t *f)
{
    static uint8_t a[700], b[700];
    const uint8_t *map = fake_cache + DATA_AT;
#ifdef FAKE_ROOM
#define SEEN(at, n) ((at) + (n) <= FAKE_ROOM)
#else
#define SEEN(at, n) true
#endif
    CHECK_INT(duneos_hal_flash_erase(f, 0, 12288), 0);
    for (unsigned round = 0; round < 40; round++) {
        uint32_t off = 4096 + round * 97 % 3000, n = 1 + round * 211 % (unsigned)sizeof a;
        for (unsigned i = 0; i < n; i++) a[i] = (uint8_t)(i * 7 + round);
        CHECK_INT(duneos_hal_flash_write(f, off, a, n), 0);
        if (SEEN(off, n)) CHECK_INT(memcmp(map + off, a, n), 0);
        CHECK_INT(duneos_hal_flash_read(f, off, b, n), 0);
        CHECK_INT(memcmp(b, a, n), 0);
        if (SEEN(off - 1, n + 2)) CHECK_INT(map[off - 1], 0xFF);
        if (SEEN(off - 1, n + 2)) CHECK_INT(map[off + n], 0xFF);
        CHECK_INT(duneos_hal_flash_erase(f, 4096, 4096), 0);
        if (SEEN(off, 1)) CHECK_INT(map[off], 0xFF);
        CHECK_INT(duneos_hal_flash_read(f, off, b, n), 0);
        for (unsigned i = 0; i < n; i++) if (b[i] != 0xFF) { CHECK(0); break; }
    }
}

#ifdef FAKE_ROOM
/* One partition has a window, the first one opened, of what there is room for. The caches lose the code
 * too, so nothing written outside it empties them. */
static void test_one_window(duneos_hal_flash_t *f)
{
    static uint8_t a[2048], b[2048];
    duneos_hal_flash_t *nvs;
    CHECK_INT(duneos_hal_flash_open("nvs", &nvs), 0);
    CHECK_INT(duneos_hal_flash_read(nvs, 0, b, 64), 0);
    CHECK_INT(fake_read_lines, fake_quad_off ? 1 : 4);
    for (unsigned i = 0; i < sizeof a; i++) a[i] = (uint8_t)(i * 3 + 1);
    unsigned flushes = fake_flushes, stops = fake_stops;
    CHECK_INT(duneos_hal_flash_erase(nvs, 0, 4096), 0);
    CHECK_INT(duneos_hal_flash_write(nvs, 100, a, sizeof a), 0);
    CHECK_INT(duneos_hal_flash_erase(f, FAKE_ROOM / 4096 * 4096 + 4096, 8192), 0);
    CHECK_INT(duneos_hal_flash_write(f, FAKE_ROOM / 4096 * 4096 + 4096 + 1000, a, sizeof a), 0);
    CHECK_INT(fake_flushes, flushes);
    CHECK_INT(duneos_hal_flash_read(nvs, 100, b, sizeof b), 0);
    CHECK_INT(memcmp(a, b, sizeof a), 0);

    /* Across the window's end; inside it nobody is stopped. */
    if (FAKE_ROOM > 0) {
        CHECK_INT(duneos_hal_flash_erase(f, 4096, 8192), 0);
        CHECK_INT(duneos_hal_flash_write(f, FAKE_ROOM - 1000, a, sizeof a), 0);
        CHECK(fake_flushes > flushes);
        CHECK_INT(duneos_hal_flash_read(f, FAKE_ROOM - 1000, b, sizeof b), 0);
        CHECK_INT(memcmp(a, b, sizeof a), 0);
        stops = fake_stops;
        CHECK_INT(duneos_hal_flash_read(f, FAKE_ROOM - 1000, b, 1000), 0);
        CHECK_INT(fake_stops, stops);
        CHECK_INT(duneos_hal_flash_read(f, FAKE_ROOM - 1000, b, 1001), 0);
        CHECK_INT(fake_stops, stops + 1);
    }

    /* Into a memory the stopped flash cannot be left from. */
    memset(b, 0, sizeof b);
    fake_far = b, fake_far_n = sizeof b;
    CHECK_INT(duneos_hal_flash_read(nvs, 100, b, sizeof b), 0);
    fake_far = NULL;
    CHECK_INT(memcmp(a, b, sizeof a), 0);
}
#endif

static void test_what_esp_idf_gets(duneos_hal_flash_t *f)
{
    static uint8_t a[600], b[600];
    for (unsigned i = 0; i < sizeof a; i++) a[i] = (uint8_t)(i * 5);
    CHECK_INT(__wrap_esp_flash_erase_region(NULL, 0x9000, 0x2000), ESP_OK);
    CHECK_INT(__wrap_esp_flash_write(NULL, a, 0x9021, sizeof a), ESP_OK);
    CHECK_INT(__wrap_esp_flash_read(NULL, b, 0x9021, sizeof b), ESP_OK);
    CHECK_INT(memcmp(a, b, sizeof a), 0);
    CHECK_INT(__wrap_esp_flash_read(NULL, b, 0x8000, 32), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_esp_flash_read(NULL, b, 0x9000 + 0x6000 - 16, 32), ESP_ERR_INVALID_ARG);

    /* A window over the range sees it too. */
    CHECK_INT(__wrap_esp_flash_erase_region(NULL, DATA_AT, 4096), ESP_OK);
    CHECK_INT(__wrap_esp_flash_write(NULL, a, DATA_AT + 7, 100), ESP_OK);
    CHECK_INT(duneos_hal_flash_read(f, 7, b, 100), 0);
    CHECK_INT(memcmp(a, b, 100), 0);

    /* The bootloader, the table, the kernel, a read-only partition, the free space, past the end. */
    static const uint32_t no[] = { 0, 0x8000, 0xF000, 0x10000, 0x28F000, DATA_AT + DATA_SIZE, 0x7FF000, 0x800000,
                                   0x1000000, 0xFFFFF000u };
    unsigned writes = fake_sim.writes;
    for (unsigned i = 0; i < sizeof no / sizeof no[0]; i++) {
        CHECK_INT(__wrap_esp_flash_erase_region(NULL, no[i], 4096), ESP_ERR_NOT_ALLOWED);
        CHECK_INT(__wrap_esp_flash_write(NULL, a, no[i], 32), ESP_ERR_NOT_ALLOWED);
    }
    CHECK_INT(fake_sim.writes, writes);

    /* Out of the partition it starts in: refused whole, before a byte, as esp_partition_write and
     * esp_partition_erase_range do: into the free space, into a read-only partition. */
    CHECK_INT(__wrap_esp_flash_erase_region(NULL, DATA_AT + DATA_SIZE - 8192, 8192), ESP_OK);
    writes = fake_sim.writes;
    CHECK_INT(__wrap_esp_flash_write(NULL, a, DATA_AT + DATA_SIZE - 600, sizeof a), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_esp_flash_erase_region(NULL, DATA_AT + DATA_SIZE - 4096, 8192), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_esp_flash_write(NULL, a, 0x9000 + 0x6000 - 100, 200), ESP_ERR_INVALID_ARG);
    CHECK_INT(__wrap_esp_flash_erase_region(NULL, 0x9000 + 0x6000 - 4096, 8192), ESP_ERR_INVALID_ARG);
    CHECK_INT(fake_sim.writes, writes);
    CHECK_INT(duneos_hal_flash_read(f, DATA_SIZE - 600, b, 600), 0);
    for (unsigned i = 0; i < 600; i++) CHECK_INT(b[i], 0xFF);
}

/* A page the chip does not finish, then a chip that never answers again. */
static void test_a_failing_chip(duneos_hal_flash_t *f)
{
    static const uint8_t a[64] = { 1, 2, 3 };
    CHECK_INT(duneos_hal_flash_erase(f, 0, 4096), 0);
    fake_sim.program_us = UINT32_MAX;
    CHECK_INT(duneos_hal_flash_write(f, 0, a, 64), -EIO);
    fake_sim.program_us = 700;
    CHECK_INT(duneos_hal_flash_write(f, 256, a, 64), 0);
    fake_sim.erase_us = UINT32_MAX;
    fake_sim.deaf_to_reset = true;
    if (setjmp(fake_sim.power) == 0) {
        (void)duneos_hal_flash_erase(f, 0, 4096);
        CHECK(0);
    }
    CHECK_INT(fake_restarts, 1);
    fake_sim.erase_us = 45000;
    fake_sim.deaf_to_reset = false;
    ll_flash_unstop();
    sim_power_on(&fake_sim);
}

/* LittleFS and NVS write at the same time, each on its own core: the chip hears one at a time, and
 * each finds what it wrote. */
typedef struct { duneos_hal_flash_t *flash; uint8_t base; unsigned wrong; } writer_t;

static void *write_a_lot(void *arg)
{
    writer_t *w = arg;
    uint8_t a[300], b[300];
    for (unsigned round = 0; round < 60; round++) {
        uint32_t at = 0x9000 + 4096 * (round % 3), off = 4096 * (round % 4);
        for (unsigned i = 0; i < sizeof a; i++) a[i] = (uint8_t)(w->base + round + i);
        bool ok = w->flash ? duneos_hal_flash_erase(w->flash, off, 4096) == 0 &&
                             duneos_hal_flash_write(w->flash, off + 5, a, sizeof a) == 0 &&
                             duneos_hal_flash_read(w->flash, off + 5, b, sizeof b) == 0
                           : __wrap_esp_flash_erase_region(NULL, at, 4096) == ESP_OK &&
                             __wrap_esp_flash_write(NULL, a, at + 5, sizeof a) == ESP_OK &&
                             __wrap_esp_flash_read(NULL, b, at + 5, sizeof b) == ESP_OK;
        w->wrong += !ok || memcmp(a, b, sizeof a) != 0;
    }
    return NULL;
}

static void test_two_writers(duneos_hal_flash_t *f)
{
    writer_t w[2] = { { f, 0x10, 0 }, { NULL, 0x80, 0 } };
    pthread_t t[2];
    for (int i = 0; i < 2; i++) CHECK_INT(pthread_create(&t[i], NULL, write_a_lot, &w[i]), 0);
    for (int i = 0; i < 2; i++) pthread_join(t[i], NULL);
    CHECK_INT(w[0].wrong, 0);
    CHECK_INT(w[1].wrong, 0);
}

/* ---- LittleFS, and the power ------------------------------------------------ */

static const duneos_vfs_backend_t *be = &duneos_lfs_backend;
static duneos_lfs_t *fs;

static int put_file(const char *path, char c, size_t n)
{
    static uint8_t body[9000];
    memset(body, c, n);
    int h = be->open(fs, path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (h < 0) return h;
    ssize_t w = be->write(fs, h, body, n);
    int rc = be->close(fs, h);
    return w == (ssize_t)n ? rc : -EIO;
}

/* The letter the whole file is made of when it has that length, 0 when there is no file, EMPTY, or -1
 * for anything else. */
#define EMPTY 1
static int look(const char *path, size_t n)
{
    static uint8_t body[9001];
    int h = be->open(fs, path, O_RDONLY, 0);
    if (h == -ENOENT) return 0;
    if (h < 0) return -1;
    ssize_t r = be->read(fs, h, body, sizeof body);
    be->close(fs, h);
    if (r == 0) return EMPTY;
    if (r != (ssize_t)n) return -1;
    for (size_t i = 1; i < n; i++) if (body[i] != body[0]) return -1;
    return body[0];
}

static int steps_done;

static void work(void)
{
    steps_done = 0;
    if (put_file("/config", 'B', 700) != 0) return;            /* replaces 'A' */
    steps_done++;
    if (put_file("/new", 'N', 8500) != 0) return;              /* three blocks */
    steps_done++;
    if (be->rename(fs, "/new", "/moved") != 0) return;
    steps_done++;
    if (be->unlink(fs, "/old") != 0) return;
    steps_done++;
    if (put_file("/config", 'C', 700) != 0) return;
    steps_done++;
}

static void check_after_a_cut(int done, unsigned at, unsigned how)
{
    int bad = 0;
    int c = look("/config", 700), old = look("/old", 3000), moved = look("/moved", 8500), new = look("/new", 8500);
    /* Every step that returned is there; the one that was cut is there whole or not at all. An open
     * with O_TRUNC is a step of its own: the file may be left empty, as POSIX has it. */
    if (done == 0) bad |= c != 'A' && c != EMPTY && c != 'B';
    else if (done < 4) bad |= c != 'B';
    else bad |= c != 'B' && c != EMPTY && c != 'C';
    bad |= new != 0 && new != 'N' && !(done == 1 && new == EMPTY);
    bad |= look("/untouched", 5000) != 'U';
    if (done <= 1) bad |= moved != 0;
    if (done == 2) bad |= !((new == 'N' && moved == 0) || (new == 0 && moved == 'N'));
    if (done >= 3) bad |= new != 0 || moved != 'N';
    if (done < 3) bad |= old != 'O';
    if (done >= 4) bad |= old != 0;
    if (bad) fprintf(stderr, "  cut %u/%u after %d steps: config %d old %d new %d moved %d\n", at, how, done, c, old,
                     new, moved);
    CHECK(!bad);
}

/* The board starts again: nothing of before is in the caches. */
static void caches_anew(void)
{
#ifdef FAKE_ROOM
    if (fake_window) ll_flash_forget(fake_window, fake_window_n);
#else
    ll_flash_forget(fake_cache + DATA_AT, DATA_SIZE);
#endif
}

static void test_power_cuts(duneos_hal_flash_t *f)
{
    static uint8_t before[DATA_SIZE];
    CHECK_INT(duneos_hal_flash_erase(f, 0, DATA_SIZE), 0);
    CHECK_INT(duneos_lfs_mount(f, true, &fs), 0);
    CHECK_INT(put_file("/config", 'A', 700), 0);
    CHECK_INT(put_file("/old", 'O', 3000), 0);
    CHECK_INT(put_file("/untouched", 'U', 5000), 0);
    duneos_lfs_unmount(fs);
    duneos_lfs_destroy(fs);
    memcpy(before, fake_sim.mem + DATA_AT, DATA_SIZE);

    for (unsigned how = 0; how < 3; how++) {
        unsigned at = 1;
        for (;; at++) {
            memcpy(fake_sim.mem + DATA_AT, before, DATA_SIZE);
            caches_anew();
            sim_power_on(&fake_sim);
            fake_sim.seed = at * 7919u + how;
            CHECK_INT(duneos_lfs_mount(f, false, &fs), 0);
            fake_sim.writes = 0;
            fake_sim.cut_at = at;
            fake_sim.cut_how = how;
            volatile bool cut = true;
            if (setjmp(fake_sim.power) == 0) {
                work();
                cut = false;
                CHECK_INT(steps_done, 5);
                duneos_lfs_unmount(fs);
                duneos_lfs_destroy(fs);
            }
            ll_flash_unstop();
            sim_power_on(&fake_sim);
            caches_anew();
            if (!cut) break;
            int done = steps_done;
            CHECK_INT(duneos_lfs_mount(f, false, &fs), 0);
            check_after_a_cut(done, at, how);
            CHECK_INT(put_file("/after", 'Z', 2000), 0);
            CHECK_INT(look("/after", 2000), 'Z');
            duneos_lfs_unmount(fs);
            duneos_lfs_destroy(fs);
        }
        CHECK(at > 100);
        printf("  power cut at each of %u writes, kind %u\n", at - 1, how);
    }
}

int main(void)
{
    chip_with_a_table();
    fake_cache = calloc(1, SIM_BYTES);
    uint8_t *shadow = malloc(SIM_BYTES);
    memcpy(shadow, fake_sim.mem, SIM_BYTES);

    duneos_hal_flash_t *f;
    CHECK_INT(duneos_hal_flash_open("userdata", &f), 0);
    test_interface(f);
    test_what_the_caches_hold(f);
#ifdef FAKE_ROOM
    test_one_window(f);
#endif
    test_what_esp_idf_gets(f);
    test_a_failing_chip(f);
    test_two_writers(f);
    test_power_cuts(f);

    CHECK_INT(fake_faults, 0);
    CHECK_INT(fake_sim.forbidden, 0);
    CHECK_INT(memcmp(shadow, fake_sim.mem, 0x9000), 0);
    CHECK_INT(memcmp(shadow + 0xF000, fake_sim.mem + 0xF000, DATA_AT - 0xF000), 0);
    CHECK_INT(memcmp(shadow + DATA_AT + DATA_SIZE, fake_sim.mem + DATA_AT + DATA_SIZE,
                     SIM_BYTES - DATA_AT - DATA_SIZE), 0);
    free(shadow);
    free(fake_cache);
    free(fake_sim.mem);
    return t_report("test_hal_flash");
}
