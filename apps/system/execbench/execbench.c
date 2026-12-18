/*
 * execbench — PSRAM-EXEC-01 benchmark: the same workloads in the IRAM and the
 * PSRAM placement of app code, timed from inside the app.
 *
 *   execbench [loop] [bigcode] [icons] [flash]
 *
 * With no argument loop, bigcode and icons run; flash writes /data and runs only
 * when named. Every mode reports min/median/max over RUNS runs. Exit 0 done,
 * 1 a mode failed, 2 bad usage.
 */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <duneos/bin_args.h>

#include "../../../../tools/iconproto/icon_data.h"
#include "../../../../tools/iconproto/icon_render.h"

extern void duneos_exit(int code);

#define RUNS            7
#define MAX_SIZES       8
#define FLASH_BYTES     (64 * 1024)
#define FLASH_CHUNK     4096
#define FLASH_FILE      "/data/execbench.tmp"
#define ICON_THEME_DIR  "/share/icons/dune"

#define IRAM_LOW   0x40370000u
#define IRAM_HIGH  0x403E0000u
#define IBUS_LOW   0x42000000u
#define IBUS_HIGH  0x44000000u

typedef struct {
    uint8_t  *arena;
    uint16_t *pixels;
    uint8_t  *chunk;
    int       sizes[MAX_SIZES];
    int       nsizes;
    uint32_t  sink;
} bench_t;

static void say(const char *s)
{
    write(STDOUT_FILENO, s, strlen(s));
}

static uint32_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u);
}

static int bench_loop(bench_t *b)
{
    uint32_t x = b->sink | 1u;
    for (uint32_t i = 0; i < 200000u; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        x += i * 2654435761u;
    }
    b->sink = x;
    return 0;
}

/* Distinct straight-line code: every step carries its own immediate, so no step
 * can be merged with another and the working set is the sum of the functions. */
#define STEP(k)   x = ((x << 3) | (x >> 29)) ^ (((k) * 7u + 1u) & 0x7ffu);
#define STEP4(k)  STEP(k) STEP((k) + 1) STEP((k) + 2) STEP((k) + 3)
#define STEP16(k) STEP4(k) STEP4((k) + 4) STEP4((k) + 8) STEP4((k) + 12)
#define BODY(k)   STEP16(k) STEP16((k) + 16) STEP16((k) + 32) STEP16((k) + 48) \
                  STEP16((k) + 64) STEP16((k) + 80) STEP16((k) + 96) STEP16((k) + 112)
#define BIGFN(n)  static __attribute__((noinline)) uint32_t big##n(uint32_t x) \
                  { BODY((n) * 128u) return x; }

BIGFN(0) BIGFN(1) BIGFN(2) BIGFN(3) BIGFN(4) BIGFN(5) BIGFN(6) BIGFN(7)
BIGFN(8) BIGFN(9) BIGFN(10)

typedef uint32_t (*big_fn_t)(uint32_t);

static const big_fn_t k_big[] = {
    big0, big1, big2, big3, big4, big5, big6, big7,
    big8, big9, big10,
};

static int bench_bigcode(bench_t *b)
{
    uint32_t x = b->sink | 1u;
    for (int pass = 0; pass < 4; pass++)
        for (size_t i = 0; i < sizeof(k_big) / sizeof(k_big[0]); i++)
            x = k_big[i](x);
    b->sink = x;
    return 0;
}

/* The bench renders at most the sizes the Xtensa boards display, whatever the renderer accepts. */
#define BENCH_MAX_SIZE  64

static int load_sizes(bench_t *b)
{
    DIR *d = opendir(ICON_THEME_DIR);
    struct dirent *e;

    b->nsizes = 0;
    if (d) {
        while (b->nsizes < MAX_SIZES && (e = readdir(d)) != NULL) {
            int v = atoi(e->d_name);
            if (v >= ICON_MIN_SIZE && v <= BENCH_MAX_SIZE) b->sizes[b->nsizes++] = v;
        }
        closedir(d);
    }
    if (b->nsizes == 0) {
        b->sizes[0] = 32;
        b->sizes[1] = 48;
        b->nsizes = 2;
    }
    return 0;
}

static int bench_icons(bench_t *b)
{
    icon_palette_t pal = { .bg = 0x000000, .tile = 0x202020, .border = 0x808080,
                           .fg = 0xffffff, .accent = 0x3080ff, .cat = 0x40c040 };

    for (int s = 0; s < b->nsizes; s++) {
        for (int i = 0; i < ICON_DATA_COUNT; i++) {
            NSVGarena arena;
            icon_svg_diag_t diag;
            nsvgArenaInit(&arena, b->arena, ICON_ARENA_BYTES);
            memset(&diag, 0, sizeof(diag));
            int rc = icon_render(k_icons[i].svg, b->sizes[s], &pal, b->pixels,
                                 &arena, &diag);
            if (rc != 0) return rc;
            b->sink += b->pixels[0];
        }
    }
    return 0;
}

static int bench_flash(bench_t *b)
{
    int fd = open(FLASH_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    int rc = 0;

    if (fd < 0) return -errno;
    memset(b->chunk, (int)(b->sink & 0xff), FLASH_CHUNK);
    for (int off = 0; off < FLASH_BYTES && rc == 0; off += FLASH_CHUNK)
        if (write(fd, b->chunk, FLASH_CHUNK) != FLASH_CHUNK) rc = errno ? -errno : -EIO;
    if (close(fd) != 0 && rc == 0) rc = -EIO;
    unlink(FLASH_FILE);
    return rc;
}

static void sort_us(uint32_t *v, int n)
{
    for (int i = 1; i < n; i++) {
        uint32_t k = v[i];
        int j = i - 1;
        while (j >= 0 && v[j] > k) { v[j + 1] = v[j]; j--; }
        v[j + 1] = k;
    }
}

static int measure(const char *mode, int (*fn)(bench_t *), bench_t *b)
{
    uint32_t us[RUNS];
    char line[112];

    for (int r = 0; r < RUNS; r++) {
        uint32_t t0 = now_us();
        int rc = fn(b);
        us[r] = now_us() - t0;
        if (rc != 0) {
            snprintf(line, sizeof(line), "execbench %s: failed rc=%d\r\n", mode, rc);
            say(line);
            return 1;
        }
    }
    sort_us(us, RUNS);
    snprintf(line, sizeof(line),
             "execbench %s: runs=%d min_us=%lu med_us=%lu max_us=%lu\r\n", mode, RUNS,
             (unsigned long)us[0], (unsigned long)us[RUNS / 2],
             (unsigned long)us[RUNS - 1]);
    say(line);
    return 0;
}

static const char *region_of(uintptr_t a)
{
    if (a >= IRAM_LOW && a < IRAM_HIGH) return "iram";
    if (a >= IBUS_LOW && a < IBUS_HIGH) return "psram";
    return "other";
}

#define M_LOOP    1u
#define M_BIGCODE 2u
#define M_ICONS   4u
#define M_FLASH   8u

static int parse_modes(int argc, char **argv, unsigned *modes)
{
    *modes = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "loop") == 0)         *modes |= M_LOOP;
        else if (strcmp(argv[i], "bigcode") == 0) *modes |= M_BIGCODE;
        else if (strcmp(argv[i], "icons") == 0)   *modes |= M_ICONS;
        else if (strcmp(argv[i], "flash") == 0)   *modes |= M_FLASH;
        else return -1;
    }
    if (*modes == 0) *modes = M_LOOP | M_BIGCODE | M_ICONS;
    return 0;
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8];
    char *cwd;
    char line[96];
    unsigned modes;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 8);

    if (parse_modes(argc, argv, &modes) != 0) {
        say("usage: execbench [loop] [bigcode] [icons] [flash]\r\n");
        duneos_exit(2);
    }

    uintptr_t here = (uintptr_t)&app_main;
    snprintf(line, sizeof(line), "execbench: code=0x%08lx region=%s\r\n",
             (unsigned long)here, region_of(here));
    say(line);

    bench_t b;
    memset(&b, 0, sizeof(b));
    b.arena  = malloc(ICON_ARENA_BYTES);
    b.pixels = malloc((size_t)BENCH_MAX_SIZE * BENCH_MAX_SIZE * sizeof(uint16_t));
    b.chunk  = malloc(FLASH_CHUNK);
    if (!b.arena || !b.pixels || !b.chunk) {
        say("execbench: out of memory\r\n");
        free(b.arena); free(b.pixels); free(b.chunk);
        duneos_exit(1);
    }
    load_sizes(&b);

    int rc = 0;
    if (!rc && (modes & M_LOOP))    rc = measure("loop", bench_loop, &b);
    if (!rc && (modes & M_BIGCODE)) rc = measure("bigcode", bench_bigcode, &b);
    if (!rc && (modes & M_ICONS))   rc = measure("icons", bench_icons, &b);
    if (!rc && (modes & M_FLASH))   rc = measure("flash", bench_flash, &b);

    free(b.arena); free(b.pixels); free(b.chunk);
    if (rc != 0) duneos_exit(1);
    say("execbench: done\r\n");
}
