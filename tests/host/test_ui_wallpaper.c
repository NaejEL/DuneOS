/*
 * sdk/ui — the launcher wallpaper (SETTINGS-08): the `wallpaper` pref resolved
 * once per process, its save, and the streamed draw. The test includes the
 * SHIPPED ui_wallpaper.c with open/read/lseek/close and malloc redirected to
 * in-memory stand-ins, and the pref, gfx and ui calls stubbed.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "duneos/gfx.h"
#include "duneos/image.h"
#include "duneos/libdune.h"
#include "duneos/ui.h"
#include "tassert.h"

#define PANEL_W_MAX 800
#define PANEL_H_MAX 480

static int      s_malloc_calls;
static int      s_malloc_fail;
static size_t   s_malloc_req;
static int      s_opens_seen, s_reads, s_seeks;
static uint8_t  s_file[8 + PANEL_W_MAX * PANEL_H_MAX * 2];
static size_t   s_file_len;
static size_t   s_pos;
static int      s_have_file;

static void *t_malloc(size_t n)
{
    s_malloc_calls++;
    s_malloc_req = n;
    return s_malloc_fail ? NULL : malloc(n);
}

static int t_open(const char *path, int flags, ...)
{
    (void)flags;
    if (!s_have_file) return -1;
    if (strcmp(path, "/sd/share/wallpapers/w.dr") != 0 &&
        strcmp(path, "/sd/share/wallpapers/o.dr") != 0) return -1;
    s_opens_seen++;
    s_pos = 0;
    return 3;
}

static ssize_t t_read(int fd, void *buf, size_t n)
{
    (void)fd;
    s_reads++;
    size_t left = s_pos < s_file_len ? s_file_len - s_pos : 0;
    if (n > left) n = left;
    memcpy(buf, s_file + s_pos, n);
    s_pos += n;
    return (ssize_t)n;
}

static off_t t_lseek(int fd, off_t off, int whence)
{
    (void)fd;
    s_seeks++;
    CHECK_INT(whence, SEEK_SET);
    s_pos = (size_t)off;
    return off;
}

static int t_close(int fd) { (void)fd; return 0; }

#define malloc(n)           t_malloc(n)
#define open(...)           t_open(__VA_ARGS__)
#define read(fd, b, n)      t_read(fd, b, n)
#define lseek(fd, o, w)     t_lseek(fd, o, w)
#define close(fd)           t_close(fd)

#include "../../sdk/ui/ui_wallpaper.c"

static int  s_get_rc;
static char s_get_value[80];
static int  s_get_calls;
static int  s_set_rc;
static int  s_set_calls;
static char s_set_key[32], s_set_value[80];

int duneos_pref_get(const char *key, char *out, size_t outsz)
{
    s_get_calls++;
    CHECK_STR(key, "wallpaper");
    if (s_get_rc) { out[0] = '\0'; return s_get_rc; }
    snprintf(out, outsz, "%s", s_get_value);
    return 0;
}

int duneos_pref_set(const char *key, const char *value)
{
    s_set_calls++;
    snprintf(s_set_key, sizeof s_set_key, "%s", key);
    snprintf(s_set_value, sizeof s_set_value, "%s", value);
    return s_set_rc;
}

#define BG 0x1234
#define MAX_BLITS 2048
#define MAX_RECTS 16

static struct { int x, y, w, h; uint16_t first; } s_blit[MAX_BLITS];
static int s_blits;
static struct { int x, y, w, h; uint16_t col; } s_rect[MAX_RECTS];
static int s_rects;
static int s_sw = 240, s_sh = 135;
static uint16_t s_canvas[PANEL_W_MAX * PANEL_H_MAX];

void gfx_rect(gfx_ctx_t *c, int x, int y, int w, int h, uint16_t col)
{
    (void)c;
    for (int r = y; r < y + h; r++)
        for (int q = x; q < x + w; q++)
            if (r >= 0 && r < s_sh && q >= 0 && q < s_sw) s_canvas[r * s_sw + q] = col;
    if (s_rects < MAX_RECTS) {
        s_rect[s_rects].x = x; s_rect[s_rects].y = y;
        s_rect[s_rects].w = w; s_rect[s_rects].h = h;
        s_rect[s_rects].col = col;
    }
    s_rects++;
}

void gfx_blit(gfx_ctx_t *c, int x, int y, int w, int h, const uint16_t *px)
{
    (void)c;
    for (int r = 0; r < h; r++)
        for (int q = 0; q < w; q++)
            if (y + r >= 0 && y + r < s_sh && x + q >= 0 && x + q < s_sw)
                s_canvas[(y + r) * s_sw + x + q] = px[r * w + q];
    if (s_blits < MAX_BLITS) {
        s_blit[s_blits].x = x; s_blit[s_blits].y = y;
        s_blit[s_blits].w = w; s_blit[s_blits].h = h;
        s_blit[s_blits].first = px[0];
    }
    s_blits++;
}

gfx_ctx_t *ui_gfx(const ui_t *ui) { (void)ui; return NULL; }
const ui_theme_t *ui_theme(const ui_t *ui)
{
    static ui_theme_t th;
    (void)ui;
    th.bg = BG;
    return &th;
}
int ui_screen_w(const ui_t *ui) { (void)ui; return s_sw; }
int ui_screen_h(const ui_t *ui) { (void)ui; return s_sh; }

static void fresh(int get_rc, const char *value)
{
    s_resolved = false;
    s_name[0] = '\0';
    s_get_rc = get_rc;
    snprintf(s_get_value, sizeof s_get_value, "%s", value ? value : "");
    s_get_calls = 0;
    s_set_rc = 0;
    s_set_calls = 0;
    s_set_key[0] = s_set_value[0] = '\0';
    s_geo_w = s_geo_h = 0;
}

static void reset_draw(void)
{
    s_blits = s_rects = s_malloc_calls = 0;
}

/* pixel (x, y) of a w x h image holds y * w + x */
static void make_dr(int w, int h, uint16_t magic, uint16_t fmt)
{
    uint16_t hdr[4] = { magic, (uint16_t)w, (uint16_t)h, fmt };
    memcpy(s_file, hdr, sizeof hdr);
    size_t px = (size_t)w * h;
    if (8 + px * 2 > sizeof s_file) px = (sizeof s_file - 8) / 2;
    for (size_t i = 0; i < px; i++) {
        uint16_t v = (uint16_t)i;
        memcpy(s_file + 8 + i * 2, &v, 2);
    }
    s_file_len = 8 + (size_t)w * h * 2;
    if (s_file_len > sizeof s_file) s_file_len = sizeof s_file;
    s_pos = 0;
    s_have_file = 1;
}

static void test_a_file_name_resolves_to_its_path(void)
{
    char path[96];
    fresh(0, "dunes.dr");
    CHECK_INT(ui_wallpaper_path(path, sizeof path), 0);
    CHECK_STR(path, "/sd/share/wallpapers/dunes.dr");

    fresh(0, "DUNES.DR");
    CHECK_INT(ui_wallpaper_path(path, sizeof path), 0);
    CHECK_STR(path, "/sd/share/wallpapers/DUNES.DR");
    CHECK_STR(ui_wallpaper_name(), "DUNES.DR");
}

static void test_anything_else_is_no_wallpaper(void)
{
    char path[96];
    static const char *const bad[] = {
        "", "none", "a/b.dr", "../x.dr", "..dr", "dunes.png", "dunes", ".dr", "dr",
        "dunes.dr.bak",
    };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        fresh(0, bad[i]);
        CHECK_INT(ui_wallpaper_path(path, sizeof path), -ENOENT);
        CHECK_STR(ui_wallpaper_name(), "");
    }
    fresh(-ENOENT, "dunes.dr");
    CHECK_INT(ui_wallpaper_path(path, sizeof path), -ENOENT);
    fresh(-ENODEV, "dunes.dr");
    CHECK_INT(ui_wallpaper_path(path, sizeof path), -ENOENT);
    fresh(-EIO, "dunes.dr");
    CHECK_INT(ui_wallpaper_path(path, sizeof path), -ENOENT);

    fresh(0, "dunes.dr");
    CHECK_INT(ui_wallpaper_path(path, 10), -ENOENT);
}

static void test_the_pref_is_read_once(void)
{
    char path[96];
    fresh(0, "dunes.dr");
    for (int i = 0; i < 5; i++) CHECK_INT(ui_wallpaper_path(path, sizeof path), 0);
    CHECK_INT(s_get_calls, 1);

    fresh(-ENODEV, "");
    for (int i = 0; i < 5; i++) CHECK_INT(ui_wallpaper_path(path, sizeof path), -ENOENT);
    CHECK_INT(s_get_calls, 1);
}

static void test_save(void)
{
    char path[96];
    fresh(-ENOENT, "");
    CHECK_INT(ui_wallpaper_save("a/b.dr"), -EINVAL);
    CHECK_INT(ui_wallpaper_save("x.png"), -EINVAL);
    CHECK_INT(ui_wallpaper_save("none"), -EINVAL);
    CHECK_INT(s_set_calls, 0);

    CHECK_INT(ui_wallpaper_save("dunes.dr"), 0);
    CHECK_INT(s_set_calls, 1);
    CHECK_STR(s_set_key, "wallpaper");
    CHECK_STR(s_set_value, "dunes.dr");
    CHECK_INT(ui_wallpaper_path(path, sizeof path), 0);
    CHECK_STR(path, "/sd/share/wallpapers/dunes.dr");
    CHECK_INT(s_get_calls, 0);

    s_set_rc = -ENODEV;
    CHECK_INT(ui_wallpaper_save("other.dr"), -ENODEV);
    CHECK_STR(ui_wallpaper_name(), "dunes.dr");

    s_set_rc = 0;
    CHECK_INT(ui_wallpaper_save(NULL), 0);
    CHECK_STR(s_set_value, "");
    CHECK_INT(ui_wallpaper_path(path, sizeof path), -ENOENT);
    CHECK_INT(ui_wallpaper_save("dunes.dr"), 0);
    CHECK_INT(ui_wallpaper_save(""), 0);
    CHECK_INT(s_set_calls, 5);
    CHECK_STR(s_set_value, "");
    CHECK_INT(ui_wallpaper_path(path, sizeof path), -ENOENT);
    CHECK_INT(s_get_calls, 0);
}

static void check_blits_inside(int rx, int ry, int rw, int rh)
{
    for (int i = 0; i < s_blits && i < MAX_BLITS; i++) {
        CHECK_INT(s_blit[i].h, 1);
        CHECK(s_blit[i].w >= 1 && s_blit[i].w <= GFX_ROW_PIECE_PX);
        CHECK(s_blit[i].x >= rx && s_blit[i].x + s_blit[i].w <= rx + rw);
        CHECK(s_blit[i].y >= ry && s_blit[i].y < ry + rh);
    }
}

static void test_a_panel_sized_image_is_clipped_to_the_rectangle(void)
{
    make_dr(240, 20, DUNEOS_IMAGE_MAGIC, 0);
    /* 240x20 on a 240x135 screen: rows 57..76 */
    reset_draw();
    CHECK_INT(ui_wallpaper_blit(NULL, "/sd/share/wallpapers/w.dr", 240, 135,
                                0, 60, 240, 40, BG), 0);
    CHECK_INT(s_malloc_calls, 0);
    CHECK_INT(s_blits, 17);                       /* rows 60..76 */
    check_blits_inside(0, 60, 240, 40);
    CHECK_INT(s_blit[0].y, 60);
    CHECK_INT(s_blit[0].x, 0);
    CHECK_INT(s_blit[0].w, 240);
    CHECK_INT(s_blit[0].first, (60 - 57) * 240);  /* row 3 of the image */
    CHECK_INT(s_blit[16].y, 76);
    CHECK_INT(s_rects, 1);                        /* the strip below the image */
    CHECK_INT(s_rect[0].y, 77);
    CHECK_INT(s_rect[0].h, 23);
    CHECK_INT(s_rect[0].col, BG);
}

static void test_a_smaller_image_is_centred_on_the_theme_background(void)
{
    make_dr(100, 20, DUNEOS_IMAGE_MAGIC, 0);
    reset_draw();
    CHECK_INT(ui_wallpaper_blit(NULL, "/sd/share/wallpapers/w.dr", 240, 135,
                                0, 0, 240, 135, BG), 0);
    CHECK_INT(s_blits, 20);
    check_blits_inside(0, 0, 240, 135);
    CHECK_INT(s_blit[0].x, 70);
    CHECK_INT(s_blit[0].y, 57);
    CHECK_INT(s_blit[0].w, 100);
    CHECK_INT(s_blit[19].first, 19 * 100);
    CHECK_INT(s_rects, 4);
    long covered = 0;
    for (int i = 0; i < s_rects; i++) {
        CHECK_INT(s_rect[i].col, BG);
        covered += (long)s_rect[i].w * s_rect[i].h;
    }
    CHECK_INT(covered + 100L * 20, 240L * 135);
    CHECK_INT(s_malloc_calls, 0);
}

static void test_a_wider_image_is_cropped_at_the_sides(void)
{
    make_dr(300, 20, DUNEOS_IMAGE_MAGIC, 0);
    reset_draw();
    CHECK_INT(ui_wallpaper_blit(NULL, "/sd/share/wallpapers/w.dr", 240, 135,
                                0, 57, 240, 20, BG), 0);
    CHECK_INT(s_blits, 20);
    check_blits_inside(0, 57, 240, 20);
    CHECK_INT(s_blit[0].x, 0);
    CHECK_INT(s_blit[0].w, 240);
    CHECK_INT(s_blit[0].first, 30);               /* 30 px cropped on the left */
    CHECK_INT(s_blit[1].first, 300 + 30);
    CHECK_INT(s_rects, 0);
}

static void test_a_rectangle_off_the_image_is_all_background(void)
{
    make_dr(100, 20, DUNEOS_IMAGE_MAGIC, 0);
    reset_draw();
    CHECK_INT(ui_wallpaper_blit(NULL, "/sd/share/wallpapers/w.dr", 240, 135,
                                0, 0, 240, 20, BG), 0);
    CHECK_INT(s_blits, 0);
    CHECK_INT(s_rects, 1);
    CHECK_INT(s_rect[0].w, 240);
    CHECK_INT(s_rect[0].h, 20);
}

static void expect_plain(int rc)
{
    CHECK(rc < 0);
    CHECK_INT(s_blits, 0);
    CHECK_INT(s_rects, 1);
    CHECK_INT(s_rect[0].x, 0);
    CHECK_INT(s_rect[0].y, 14);
    CHECK_INT(s_rect[0].w, 240);
    CHECK_INT(s_rect[0].h, 107);
    CHECK_INT(s_rect[0].col, BG);
}

static int blit_carousel_rect(void)
{
    reset_draw();
    return ui_wallpaper_blit(NULL, "/sd/share/wallpapers/w.dr", 240, 135,
                             0, 14, 240, 107, BG);
}

static void test_an_unusable_file_is_one_plain_fill(void)
{
    s_have_file = 0;
    expect_plain(blit_carousel_rect());

    make_dr(100, 20, 0xBEEF, 0);
    expect_plain(blit_carousel_rect());

    make_dr(100, 20, DUNEOS_IMAGE_MAGIC, 1);
    expect_plain(blit_carousel_rect());

    make_dr(0, 20, DUNEOS_IMAGE_MAGIC, 0);
    expect_plain(blit_carousel_rect());

    make_dr(100, 20, DUNEOS_IMAGE_MAGIC, 0);
    s_file_len = 5;
    expect_plain(blit_carousel_rect());
    CHECK_INT(s_malloc_calls, 0);
}

static void test_a_truncated_body_ends_on_the_plain_background(void)
{
    make_dr(240, 135, DUNEOS_IMAGE_MAGIC, 0);
    s_file_len = 8 + 240 * 2 * 40;
    CHECK_INT(blit_carousel_rect(), -EIO);
    CHECK(s_blits < 107);
    CHECK_INT(s_rect[s_rects - 1].w, 240);
    CHECK_INT(s_rect[s_rects - 1].h, 107);
    CHECK_INT(s_rect[s_rects - 1].col, BG);
}

static void test_draw_uses_the_pref_and_the_screen(void)
{
    make_dr(240, 135, DUNEOS_IMAGE_MAGIC, 0);
    fresh(0, "w.dr");
    reset_draw();
    CHECK_INT(ui_wallpaper_draw((ui_t *)&s_blits, 0, 14, 240, 107), 0);
    CHECK_INT(s_blits, 107);
    CHECK_INT(s_blit[0].first, 14 * 240);

    fresh(-ENOENT, "");
    reset_draw();
    CHECK_INT(ui_wallpaper_draw((ui_t *)&s_blits, 0, 14, 240, 107), -ENOENT);
    CHECK_INT(s_blits, 0);
    CHECK_INT(s_rects, 1);
    CHECK_INT(s_rect[0].col, BG);
}

/* ---- the decoded cache (TEMBED-UI-02) ------------------------------------ */

#define TEST_UI ((ui_t *)&s_blits)

static void set_screen(int w, int h)
{
    s_sw = w;
    s_sh = h;
}

static void no_cache_state(void)
{
    free(s_px);
    s_px = NULL;
    s_cache_tried = false;
    s_px_state = PX_STALE;
    s_geo_w = s_geo_h = 0;
    s_opens = 0;
    s_malloc_fail = 0;
}

static void clear_canvas(void)
{
    memset(s_canvas, 0xAB, sizeof s_canvas);
}

static const struct { int x, y, w, h; } k_rects[] = {
    { 0, 14, 240, 107 }, { 0, 0, 240, 14 }, { 60, 40, 100, 50 }, { 200, 100, 40, 35 },
};
#define N_RECTS ((int)(sizeof k_rects / sizeof k_rects[0]))

static void draw_all_rects(void)
{
    for (int i = 0; i < N_RECTS; i++)
        CHECK_INT(ui_wallpaper_draw(TEST_UI, k_rects[i].x, k_rects[i].y,
                                    k_rects[i].w, k_rects[i].h), 0);
}

static void test_the_cache_opens_the_file_once_and_matches_the_stream(void)
{
    set_screen(240, 135);
    make_dr(240, 135, DUNEOS_IMAGE_MAGIC, 0);
    fresh(0, "w.dr");
    no_cache_state();

    s_cache_tried = true;                  /* no memory: the reference is the stream */
    clear_canvas();
    reset_draw();
    draw_all_rects();
    static uint16_t ref[PANEL_W_MAX * PANEL_H_MAX];
    memcpy(ref, s_canvas, sizeof s_canvas);

    no_cache_state();
    fresh(0, "w.dr");
    reset_draw();
    CHECK_INT(ui_wallpaper_cache(TEST_UI), 0);
    CHECK_INT(s_malloc_req, 240 * 135 * sizeof(uint16_t));
    CHECK_INT(ui_wallpaper_cache_bytes(), 240 * 135 * sizeof(uint16_t));
    s_opens_seen = s_reads = s_seeks = 0;
    clear_canvas();
    reset_draw();
    CHECK_INT(ui_wallpaper_draw(TEST_UI, k_rects[0].x, k_rects[0].y,
                                k_rects[0].w, k_rects[0].h), 0);
    CHECK_INT(s_opens_seen, 1);
    int reads = s_reads;
    CHECK_INT(s_seeks, 0);
    for (int i = 1; i < N_RECTS; i++)
        CHECK_INT(ui_wallpaper_draw(TEST_UI, k_rects[i].x, k_rects[i].y,
                                    k_rects[i].w, k_rects[i].h), 0);
    CHECK_INT(s_opens_seen, 1);
    CHECK_INT(s_reads, reads);
    CHECK_INT(s_seeks, 0);
    CHECK_INT(s_malloc_calls, 0);          /* the cache's own was before reset_draw */
    CHECK_INT(ui_wallpaper_opens(), 1);
    CHECK(memcmp(ref, s_canvas, sizeof s_canvas) == 0);
    no_cache_state();
}

static void test_the_buffer_is_the_screen_size(void)
{
    static const int dims[2][2] = { { 320, 170 }, { 240, 135 } };
    for (int i = 0; i < 2; i++) {
        set_screen(dims[i][0], dims[i][1]);
        make_dr(dims[i][0], dims[i][1], DUNEOS_IMAGE_MAGIC, 0);
        fresh(0, "w.dr");
        no_cache_state();
        s_malloc_req = 0;
        CHECK_INT(ui_wallpaper_cache(TEST_UI), 0);
        CHECK_INT(s_malloc_req, (size_t)dims[i][0] * dims[i][1] * sizeof(uint16_t));
        reset_draw();
        CHECK_INT(ui_wallpaper_draw(TEST_UI, 0, 0, dims[i][0], dims[i][1]), 0);
        CHECK_INT(s_canvas[(dims[i][1] - 1) * dims[i][0] + dims[i][0] - 1],
                  (uint16_t)(dims[i][0] * dims[i][1] - 1));
    }

    set_screen(240, 135);
    static const struct { int w, h; uint16_t magic, fmt; } bad[] = {
        { 241, 20, DUNEOS_IMAGE_MAGIC, 0 }, { 100, 136, DUNEOS_IMAGE_MAGIC, 0 },
        { 100, 20, 0xBEEF, 0 }, { 100, 20, DUNEOS_IMAGE_MAGIC, 1 },
        { 0, 20, DUNEOS_IMAGE_MAGIC, 0 },
    };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        no_cache_state();
        fresh(0, "w.dr");
        CHECK_INT(ui_wallpaper_cache(TEST_UI), 0);
        make_dr(bad[i].w, bad[i].h, bad[i].magic, bad[i].fmt);
        reset_draw();
        int rc = ui_wallpaper_draw(TEST_UI, 0, 14, 240, 107);
        CHECK(rc < 0);
        CHECK_INT(s_blits, 0);
        CHECK_INT(s_rects, 1);
        CHECK_INT(s_rect[0].w, 240);
        CHECK_INT(s_rect[0].h, 107);
        CHECK_INT(s_rect[0].col, BG);
        s_opens_seen = 0;
        CHECK(ui_wallpaper_draw(TEST_UI, 0, 14, 240, 107) < 0);
        CHECK_INT(s_opens_seen, 0);       /* a failed decode is not retried per frame */
    }
    no_cache_state();
}

static void test_without_memory_the_stream_reads_only_the_rows_it_paints(void)
{
    set_screen(240, 135);
    make_dr(240, 20, DUNEOS_IMAGE_MAGIC, 0);     /* rows 57..76 */
    fresh(0, "w.dr");
    no_cache_state();
    s_malloc_fail = 1;
    reset_draw();
    CHECK_INT(ui_wallpaper_cache(TEST_UI), -ENOMEM);
    CHECK_INT(ui_wallpaper_cache(TEST_UI), -ENOMEM);
    CHECK_INT(s_malloc_calls, 1);                /* asked once, never again */
    CHECK_INT(ui_wallpaper_cache_bytes(), 0);

    reset_draw();
    s_reads = s_seeks = 0;
    CHECK_INT(ui_wallpaper_draw(TEST_UI, 0, 14, 240, 107), 0);
    CHECK_INT(s_reads, 20 + 1);                  /* the rows and, once, the header */
    CHECK_INT(s_malloc_calls, 0);

    s_reads = s_seeks = 0;
    reset_draw();
    CHECK_INT(ui_wallpaper_draw(TEST_UI, 0, 14, 240, 107), 0);
    CHECK_INT(s_reads, 20);
    CHECK_INT(s_seeks, 20);
    CHECK_INT(s_malloc_calls, 0);

    s_reads = s_seeks = 0;
    reset_draw();
    CHECK_INT(ui_wallpaper_draw(TEST_UI, 0, 60, 240, 10), 0);   /* 10 of the 20 rows */
    CHECK_INT(s_reads, 10);
    CHECK_INT(s_blits, 10);

    s_reads = 0;
    reset_draw();
    CHECK_INT(ui_wallpaper_draw(TEST_UI, 0, 100, 240, 20), 0);  /* nothing of the image */
    CHECK_INT(s_reads, 0);
    CHECK_INT(s_blits, 0);
    no_cache_state();
}

static void test_a_new_wallpaper_is_decoded_once_and_none_clears_it(void)
{
    set_screen(240, 135);
    make_dr(240, 135, DUNEOS_IMAGE_MAGIC, 0);
    fresh(0, "w.dr");
    no_cache_state();
    CHECK_INT(ui_wallpaper_cache(TEST_UI), 0);
    s_opens_seen = 0;
    reset_draw();
    CHECK_INT(ui_wallpaper_draw(TEST_UI, 0, 0, 240, 20), 0);
    CHECK_INT(s_canvas[5], 5);
    CHECK_INT(s_opens_seen, 1);

    CHECK_INT(ui_wallpaper_save("o.dr"), 0);
    make_dr(100, 20, DUNEOS_IMAGE_MAGIC, 0);
    for (int i = 0; i < 100 * 20; i++) {
        uint16_t v = 0x7000;
        memcpy(s_file + 8 + i * 2, &v, 2);
    }
    s_opens_seen = 0;
    clear_canvas();
    reset_draw();
    CHECK_INT(ui_wallpaper_draw(TEST_UI, 0, 57, 240, 20), 0);
    CHECK_INT(s_opens_seen, 1);
    CHECK_INT(s_canvas[57 * 240 + 70], 0x7000);
    CHECK_INT(s_canvas[57 * 240 + 69], BG);
    CHECK_INT(ui_wallpaper_draw(TEST_UI, 0, 57, 240, 20), 0);
    CHECK_INT(s_opens_seen, 1);

    CHECK_INT(ui_wallpaper_save(NULL), 0);
    clear_canvas();
    reset_draw();
    CHECK_INT(ui_wallpaper_draw(TEST_UI, 0, 57, 240, 20), -ENOENT);
    CHECK_INT(s_blits, 0);
    CHECK_INT(s_rects, 1);
    CHECK_INT(s_canvas[57 * 240 + 70], BG);
    CHECK_INT(s_canvas[76 * 240 + 239], BG);
    no_cache_state();
}

/* A wallpaper as wide as the 800 x 480 fb0 of a MIPI-DSI board: streamed in pieces of
 * at most GFX_ROW_PIECE_PX, every column reaches the canvas, nothing is allocated. */
static void test_a_screen_wide_wallpaper_streams_in_pieces(void)
{
    set_screen(800, 480);
    make_dr(800, 480, DUNEOS_IMAGE_MAGIC, 0);
    clear_canvas();
    reset_draw();
    CHECK_INT(ui_wallpaper_blit(NULL, "/sd/share/wallpapers/w.dr", 800, 480,
                                0, 0, 800, 480, BG), 0);
    CHECK_INT(s_malloc_calls, 0);
    CHECK_INT(s_rects, 0);
    CHECK_INT(s_blits, 480 * 3);                  /* 320 + 320 + 160 px a row */
    check_blits_inside(0, 0, 800, 480);
    CHECK_INT(s_blit[2].x, 640);
    CHECK_INT(s_blit[2].w, 160);
    for (int i = 0; i < 800 * 480; i++)
        if (s_canvas[i] != (uint16_t)i) { CHECK_INT(i, -1); break; }
    CHECK_INT(s_canvas[479 * 800 + 799], (uint16_t)(800 * 480 - 1));

    reset_draw();
    CHECK_INT(ui_wallpaper_blit(NULL, "/sd/share/wallpapers/w.dr", 800, 480,
                                700, 100, 100, 10, BG), 0);
    CHECK_INT(s_blits, 10);
    CHECK_INT(s_blit[0].x, 700);
    CHECK_INT(s_blit[0].w, 100);
    CHECK_INT(s_blit[0].first, (uint16_t)(100 * 800 + 700));
    set_screen(240, 135);
}

int main(void)
{
    test_a_file_name_resolves_to_its_path();
    test_anything_else_is_no_wallpaper();
    test_the_pref_is_read_once();
    test_save();
    test_a_panel_sized_image_is_clipped_to_the_rectangle();
    test_a_smaller_image_is_centred_on_the_theme_background();
    test_a_wider_image_is_cropped_at_the_sides();
    test_a_screen_wide_wallpaper_streams_in_pieces();
    test_a_rectangle_off_the_image_is_all_background();
    test_an_unusable_file_is_one_plain_fill();
    test_a_truncated_body_ends_on_the_plain_background();
    test_draw_uses_the_pref_and_the_screen();
    test_the_cache_opens_the_file_once_and_matches_the_stream();
    test_the_buffer_is_the_screen_size();
    test_without_memory_the_stream_reads_only_the_rows_it_paints();
    test_a_new_wallpaper_is_decoded_once_and_none_clears_it();
    return t_report("test_ui_wallpaper");
}
