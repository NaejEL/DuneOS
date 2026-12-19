/*
 * sdk/ui — the decoded icon cache (TEMBED-UI-02), from the SHIPPED
 * sdk/ui/ui_icon_cache.c (included here) with open/read/close/malloc redirected
 * to counting stand-ins over an in-memory set of `.dr` files.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "duneos/ui_themes.h"
#include "tassert.h"

#define MAX_FILES   96
#define PATH_MAX_T  96
#define SIZE_BIG    64
#define SIZE_MID    40
#define SIZE_SMALL  32
#define PER_SIZE    4
#define ITEMS_BIG   32          /* the launcher's LM_MAX_APPS */

static struct {
    char     path[PATH_MAX_T];
    int      w, h;
    uint16_t seed;
    uint16_t magic;
    uint16_t fmt;
} s_files[MAX_FILES];
static int s_nfiles;

static int      s_opens, s_mallocs;
static uint8_t *s_img;
static size_t   s_img_len, s_pos;

static void *t_malloc(size_t n) { s_mallocs++; return malloc(n); }

static int t_open(const char *path, int flags, ...)
{
    (void)flags;
    s_opens++;
    for (int i = 0; i < s_nfiles; i++) {
        if (strcmp(s_files[i].path, path) != 0) continue;
        int w = s_files[i].w, h = s_files[i].h;
        size_t astride = s_files[i].fmt == 1 ? (size_t)(w + 1) / 2 : 0;
        free(s_img);
        s_img_len = 8 + (size_t)h * ((size_t)w * 2 + astride);
        s_img = calloc(1, s_img_len);
        uint16_t hdr[4] = { s_files[i].magic, (uint16_t)w, (uint16_t)h, s_files[i].fmt };
        memcpy(s_img, hdr, sizeof hdr);
        uint8_t *o = s_img + 8;
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++, o += 2) {
                uint16_t v = (uint16_t)(s_files[i].seed + (size_t)y * w + x);
                memcpy(o, &v, 2);
            }
            for (int x = 0; x < w && astride; x++)
                o[x >> 1] |= (uint8_t)(((x + y) & 15) << ((x & 1) * 4));
            o += astride;
        }
        s_pos = 0;
        return 5;
    }
    return -1;
}

static ssize_t t_read(int fd, void *buf, size_t n)
{
    (void)fd;
    size_t left = s_pos < s_img_len ? s_img_len - s_pos : 0;
    if (n > left) n = left;
    memcpy(buf, s_img + s_pos, n);
    s_pos += n;
    return (ssize_t)n;
}

static int t_close(int fd) { (void)fd; return 0; }

#define malloc(n)        t_malloc(n)
#define open(...)        t_open(__VA_ARGS__)
#define read(fd, b, n)   t_read(fd, b, n)
#define close(fd)        t_close(fd)

int icon_pack_ref_open(const char *ref, uint32_t *off)
{
    *off = 0;
    return t_open(ref, 0);
}

void icon_pack_ref_done(int fd) { t_close(fd); }

#include "../../sdk/ui/ui_icon_cache.c"

#undef malloc
#undef open
#undef read
#undef close

static void add_file(const char *path, int size, uint16_t seed)
{
    snprintf(s_files[s_nfiles].path, PATH_MAX_T, "%s", path);
    s_files[s_nfiles].w = s_files[s_nfiles].h = size;
    s_files[s_nfiles].seed = seed;
    s_files[s_nfiles].magic = DR_MAGIC;
    s_files[s_nfiles].fmt = 0;
    s_nfiles++;
}

static char s_path[PATH_MAX_T];

static const char *path_of(const char *theme, int size, int item)
{
    snprintf(s_path, sizeof s_path, "/sd/share/icons/%s/%d/i%d.dr", theme, size, item);
    return s_path;
}

static void add_items(const char *theme, int size, int n)
{
    for (int i = 0; i < n; i++)
        add_file(path_of(theme, size, i), size, (uint16_t)(size * 100 + i));
}

static const int k_sizes[3] = { SIZE_BIG, SIZE_MID, SIZE_SMALL };

static ui_icon_cache_t *fresh(void)
{
    s_nfiles = 0;
    s_opens = s_mallocs = 0;
    add_items("dune", SIZE_BIG, 12);
    add_items("dune", SIZE_MID, 12);
    add_items("dune", SIZE_SMALL, 12);
    add_items("dark", SIZE_BIG, 12);
    ui_icon_cache_t *c = ui_icon_cache_new(k_sizes, 3, PER_SIZE);
    s_opens = s_mallocs = 0;
    return c;
}

static const uint16_t *get(ui_icon_cache_t *c, const char *theme, int item, int size)
{
    return ui_icon_cache_get(c, theme, item, size, path_of(theme, size, item));
}

static void test_a_second_request_is_a_hit(void)
{
    ui_icon_cache_t *c = fresh();
    const uint16_t *a = get(c, "dune", 3, SIZE_BIG);
    CHECK(a != NULL);
    CHECK_INT(s_opens, 1);
    CHECK_INT(a[0], SIZE_BIG * 100 + 3);
    CHECK_INT(a[SIZE_BIG * SIZE_BIG - 1], (uint16_t)(SIZE_BIG * 100 + 3 + SIZE_BIG * SIZE_BIG - 1));
    const uint16_t *b = get(c, "dune", 3, SIZE_BIG);
    CHECK_INT(s_opens, 1);
    CHECK(a == b);
    free(c);
}

static void test_the_least_recently_used_slot_is_the_one_evicted(void)
{
    ui_icon_cache_t *c = fresh();
    for (int i = 0; i < PER_SIZE; i++) CHECK(get(c, "dune", i, SIZE_BIG) != NULL);
    CHECK_INT(s_opens, PER_SIZE);
    for (int i = 1; i < PER_SIZE; i++) CHECK(get(c, "dune", i, SIZE_BIG) != NULL);
    CHECK_INT(s_opens, PER_SIZE);

    CHECK(get(c, "dune", PER_SIZE, SIZE_BIG) != NULL);       /* capacity + 1 keys */
    CHECK_INT(s_opens, PER_SIZE + 1);
    for (int i = 1; i <= PER_SIZE; i++) CHECK(get(c, "dune", i, SIZE_BIG) != NULL);
    CHECK_INT(s_opens, PER_SIZE + 1);                        /* all but item 0 kept */
    const uint16_t *back = get(c, "dune", 0, SIZE_BIG);
    CHECK_INT(s_opens, PER_SIZE + 2);                        /* only the evicted one */
    CHECK_INT(back[0], SIZE_BIG * 100);
    free(c);
}

static void test_another_theme_size_or_a_reset_is_a_miss(void)
{
    ui_icon_cache_t *c = fresh();
    CHECK(get(c, "dune", 2, SIZE_BIG) != NULL);
    CHECK(get(c, "dune", 2, SIZE_MID) != NULL);
    CHECK_INT(s_opens, 2);                                   /* same item, other size */
    CHECK(get(c, "dune", 2, SIZE_BIG) != NULL);
    CHECK_INT(s_opens, 2);

    const uint16_t *dark = get(c, "dark", 2, SIZE_BIG);      /* other theme */
    CHECK_INT(s_opens, 3);
    CHECK_INT(dark[0], SIZE_BIG * 100 + 2);
    CHECK(get(c, "dune", 2, SIZE_BIG) != NULL);
    CHECK_INT(s_opens, 4);                                   /* the theme change dropped it */

    ui_icon_cache_reset(c);
    CHECK(get(c, "dune", 2, SIZE_BIG) != NULL);
    CHECK(get(c, "dune", 2, SIZE_MID) != NULL);
    CHECK_INT(s_opens, 6);
    CHECK_INT(ui_icon_cache_opens(c), 6);
    free(c);
}

static void test_a_missing_or_wrong_file_is_never_kept_as_present(void)
{
    ui_icon_cache_t *c = fresh();
    CHECK(ui_icon_cache_get(c, "dune", 20, SIZE_BIG, path_of("dune", SIZE_BIG, 20)) == NULL);
    CHECK(ui_icon_cache_get(c, "dune", 20, SIZE_BIG, path_of("dune", SIZE_BIG, 20)) == NULL);
    CHECK_INT(s_opens, 1);                       /* the answer "unusable" is kept: asked once */

    add_file(path_of("dune", SIZE_BIG, 20), SIZE_BIG, 9);    /* the file appears... */
    CHECK(get(c, "dune", 20, SIZE_BIG) == NULL);             /* ...and is not looked for until a reset */
    ui_icon_cache_reset(c);
    const uint16_t *px = get(c, "dune", 20, SIZE_BIG);
    CHECK(px != NULL);
    CHECK_INT(px[0], 9);

    add_file("/wrong-size.dr", SIZE_MID, 1);                 /* 40 px asked as a 64 slot */
    CHECK(ui_icon_cache_get(c, "dune", 21, SIZE_BIG, "/wrong-size.dr") == NULL);
    add_file("/bad-magic.dr", SIZE_BIG, 1);
    s_files[s_nfiles - 1].magic = 0xBEEF;
    CHECK(ui_icon_cache_get(c, "dune", 22, SIZE_BIG, "/bad-magic.dr") == NULL);
    CHECK(ui_icon_cache_get(c, "dune", 23, 48, "/x.dr") == NULL);   /* no class of 48 */
    CHECK(ui_icon_cache_get(NULL, "dune", 1, SIZE_BIG, "/x.dr") == NULL);
    free(c);
}

/* Both screens: items 0..11 are apps (items 3 and 7 have no file), 12..15 categories.
 * After one pass over every (item, size), no frame opens anything, whatever it shows. */
static void test_after_one_pass_no_frame_opens_a_file(void)
{
    enum { APPS = 12, CATS = 4, SLOTS = APPS + CATS };
    s_nfiles = 0;
    for (int s = 0; s < 3; s++)
        for (int i = 0; i < SLOTS; i++)
            if (i != 3 && i != 7) add_file(path_of("dune", k_sizes[s], i), k_sizes[s], 1);
    ui_icon_cache_t *c = ui_icon_cache_new(k_sizes, 3, SLOTS);
    CHECK(c != NULL);
    for (int s = 0; s < 3; s++)
        for (int i = 0; i < SLOTS; i++) (void)get(c, "dune", i, k_sizes[s]);
    unsigned after_the_pass = ui_icon_cache_opens(c);
    CHECK_INT(after_the_pass, 3 * SLOTS);
    for (int frame = 0; frame < 200; frame++)
        for (int s = 0; s < 3; s++) {
            int item = (frame * 5 + s) % SLOTS;
            const uint16_t *px = get(c, "dune", item, k_sizes[s]);
            CHECK((px == NULL) == (item == 3 || item == 7));
        }
    CHECK_INT(ui_icon_cache_opens(c), after_the_pass);
    free(c);
}

static void test_the_memory_is_reserved_once(void)
{
    ui_icon_cache_t *c = ui_icon_cache_new(k_sizes, 3, PER_SIZE);
    CHECK(c != NULL);
    s_nfiles = 0;
    add_items("dune", SIZE_BIG, 12);
    add_items("dune", SIZE_MID, 12);
    add_items("dune", SIZE_SMALL, 12);
    s_mallocs = 0;
    for (int frame = 0; frame < 20; frame++)
        for (int k = 0; k < 5; k++) {
            int item = (frame * 5 + k) % 12;
            CHECK(get(c, "dune", item, k_sizes[k % 3]) != NULL);
        }
    CHECK_INT(s_mallocs, 0);
    CHECK(ui_icon_cache_opens(c) > (unsigned)(3 * PER_SIZE));   /* evictions happened */
    free(c);
}

static void test_the_size_follows_the_slot_sizes_and_the_item_count(void)
{
    static const int dup[3] = { SIZE_BIG, SIZE_BIG, SIZE_SMALL };
    size_t px = (size_t)PER_SIZE * (SIZE_BIG * SIZE_BIG + SIZE_SMALL * SIZE_SMALL) * 2;
    size_t al = (size_t)PER_SIZE * (SIZE_BIG * SIZE_BIG / 2 + SIZE_SMALL * SIZE_SMALL / 2);
    size_t two = ui_icon_cache_bytes(dup, 3, PER_SIZE);
    CHECK(two >= px + al && two < px + al + 1024);             /* equal sizes share a class */

    size_t launcher = ui_icon_cache_bytes(k_sizes, 3, ITEMS_BIG);
    size_t pixels = (size_t)ITEMS_BIG *
                    (SIZE_BIG * SIZE_BIG + SIZE_MID * SIZE_MID + SIZE_SMALL * SIZE_SMALL) * 2;
    size_t alphas = (size_t)ITEMS_BIG *
                    (SIZE_BIG * SIZE_BIG + SIZE_MID * SIZE_MID + SIZE_SMALL * SIZE_SMALL) / 2;
    CHECK_INT(pixels, 430080);
    CHECK_INT(alphas, 107520);                                 /* 4 bits a pixel: a quarter more */
    CHECK(launcher >= pixels + alphas && launcher < pixels + alphas + 2048);   /* the table is small */
    CHECK_INT(ui_icon_cache_bytes(NULL, 0, ITEMS_BIG), 0);
    CHECK_INT(ui_icon_cache_bytes(k_sizes, 3, 0), 0);
    CHECK(UI_ICON_SIZES == 3 && SIZE_BIG <= UI_ICON_SIZE_MAX);
    CHECK(ui_icon_cache_new(NULL, 0, PER_SIZE) == NULL);
}

static void add_alpha_items(const char *theme, int size, int n)
{
    for (int i = 0; i < n; i++) {
        add_file(path_of(theme, size, i), size, (uint16_t)(size * 100 + i));
        s_files[s_nfiles - 1].fmt = 1;
    }
}

static void test_a_picture_with_alpha_keeps_its_plane(void)
{
    s_nfiles = 0;
    add_alpha_items("dune", SIZE_MID, 4);
    add_items("dune", SIZE_BIG, 4);
    ui_icon_cache_t *c = ui_icon_cache_new(k_sizes, 3, PER_SIZE);
    const uint16_t *px = get(c, "dune", 2, SIZE_MID);
    CHECK(px != NULL);
    const uint8_t *al = ui_icon_cache_alpha(c);
    CHECK(al != NULL);
    if (px && al) {
        int stride = SIZE_MID / 2;
        CHECK_INT(px[0], SIZE_MID * 100 + 2);
        CHECK_INT(px[SIZE_MID + 3], SIZE_MID * 100 + 2 + SIZE_MID + 3);   /* rows follow rows */
        for (int y = 0; y < SIZE_MID; y++)
            for (int x = 0; x < SIZE_MID; x++)
                CHECK_INT((al[y * stride + (x >> 1)] >> ((x & 1) * 4)) & 15, (x + y) & 15);
    }
    /* a hit answers with the plane too, a plain file with none */
    px = get(c, "dune", 2, SIZE_MID);
    CHECK(px != NULL && ui_icon_cache_alpha(c) == al);
    CHECK_INT(s_opens, 1);
    CHECK(get(c, "dune", 1, SIZE_BIG) != NULL);
    CHECK(ui_icon_cache_alpha(c) == NULL);
    CHECK(ui_icon_cache_alpha(NULL) == NULL);
    free(c);
}

static void test_an_unknown_format_is_never_kept_as_present(void)
{
    s_nfiles = 0;
    add_alpha_items("dune", SIZE_MID, 2);
    s_files[0].fmt = 2;
    ui_icon_cache_t *c = ui_icon_cache_new(k_sizes, 3, PER_SIZE);
    CHECK(get(c, "dune", 0, SIZE_MID) == NULL);
    CHECK(ui_icon_cache_alpha(c) == NULL);
    free(c);
}

int main(void)
{
    test_a_picture_with_alpha_keeps_its_plane();
    test_an_unknown_format_is_never_kept_as_present();
    test_a_second_request_is_a_hit();
    test_the_least_recently_used_slot_is_the_one_evicted();
    test_another_theme_size_or_a_reset_is_a_miss();
    test_a_missing_or_wrong_file_is_never_kept_as_present();
    test_after_one_pass_no_frame_opens_a_file();
    test_the_memory_is_reserved_once();
    test_the_size_follows_the_slot_sizes_and_the_item_count();
    return t_report("test_ui_icon_cache");
}
