/*
 * sdk/ui — the icon cache lookup and the carousel's slot sizes (ICONS-02),
 * compiled from the shipped ui_carousel.c and ui_themes.c with the existence test
 * injected and the gfx, ui and image symbols stubbed.
 *
 * Covered: the search order (SD before flash, the generic icon last, the miss
 * flag), the three slot sizes of each board's panel, and that drawing a carousel
 * asks the provider for exactly those sizes, hands the file to the streaming
 * blit as it is and never loads, resizes or row-blits a picture.
 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "duneos/ui_carousel.h"
#include "duneos/ui_themes.h"
#include "theme_model.h"
#include "duneos/image.h"
#include "tassert.h"

static int s_rects, s_row_blits, s_loads, s_blits;
static struct { char kind; int x, y, w, h; uint16_t col; } s_ev[32];
static int s_n_ev;

static void ev(char kind, int x, int y, int w, int h, uint16_t col)
{
    if (s_n_ev < 32) {
        s_ev[s_n_ev].kind = kind; s_ev[s_n_ev].x = x; s_ev[s_n_ev].y = y;
        s_ev[s_n_ev].w = w; s_ev[s_n_ev].h = h; s_ev[s_n_ev].col = col;
    }
    s_n_ev++;
}
static struct { int x, y; char path[96]; } s_blit[16];

void gfx_rect(gfx_ctx_t *c, int x, int y, int w, int h, uint16_t col)
{ (void)c; ev('R', x, y, w, h, col); s_rects++; }
void gfx_text(gfx_ctx_t *c, int x, int y, const char *s, uint16_t fg, uint16_t bg)
{ (void)c; (void)x; (void)y; (void)s; (void)fg; (void)bg; }
void gfx_blit(gfx_ctx_t *c, int x, int y, int w, int h, const uint16_t *px)
{ (void)c; (void)x; (void)y; (void)w; (void)h; (void)px; s_row_blits++; }
gfx_ctx_t *ui_gfx(const ui_t *ui) { (void)ui; return NULL; }
int ui_glyph_h(const ui_t *ui) { (void)ui; return GFX_FONT_H; }
const ui_theme_t *ui_theme(const ui_t *ui)
{
    static ui_theme_t th = { .bg = 0x0A0B };
    (void)ui;
    return &th;
}
void ui_label(ui_t *ui, int x, int y, int w, const char *s, ui_align_t a,
              uint16_t fg, uint16_t bg)
{ (void)ui; (void)s; (void)a; (void)fg; ev('L', x, y, w, 0, bg); }
int duneos_pref_get(const char *key, char *out, size_t outsz)
{ (void)key; (void)out; (void)outsz; return -ENOENT; }
int duneos_pref_set(const char *key, const char *value)
{ (void)key; (void)value; return -ENODEV; }
int duneos_image_load_dr(const char *p, duneos_image_t *o)
{ (void)p; (void)o; s_loads++; return -1; }
void duneos_image_free(duneos_image_t *i) { (void)i; }
bool ui_over(const ui_t *ui) { (void)ui; return false; }
const gfx_blend_ops_t *ui_blend(const ui_t *ui) { (void)ui; return NULL; }
int duneos_image_blit_dr_over(gfx_ctx_t *g, int x, int y, const char *path, uint16_t under)
{
    (void)g; (void)under;
    ev('B', x, y, 0, 0, 0);
    if (s_blits < 16) {
        s_blit[s_blits].x = x;
        s_blit[s_blits].y = y;
        snprintf(s_blit[s_blits].path, sizeof s_blit[s_blits].path, "%s", path);
    }
    s_blits++;
    return 0;
}

#define MAX_PRESENT 6

static const char *g_present[MAX_PRESENT];
static int         g_n_present;

static int g_probes;

static bool exists(const char *path)
{
    g_probes++;
    for (int i = 0; i < g_n_present; i++)
        if (strcmp(g_present[i], path) == 0) return true;
    return false;
}

static void have(const char *a, const char *b, const char *c, const char *d)
{
    const char *all[4] = { a, b, c, d };
    g_n_present = 0;
    for (int i = 0; i < 4; i++)
        if (all[i]) g_present[g_n_present++] = all[i];
}

static bool resolve(const char *theme, const char *icon, int size, char *out, bool *missed)
{
    return ui_icon_path_with(theme, icon, size, out, 96, exists, missed);
}

/* ---------------------------------------------------------- search order */

static void test_sd_icon_beats_flash(void)
{
    char out[96];
    bool missed = true;
    have("/sd/share/icons/dune/64/snake.dr", "/share/icons/dune/64/snake.dr",
         "/share/icons/dune/64/application.dr", NULL);
    CHECK(resolve("dune", "snake", 64, out, &missed));
    CHECK_STR(out, "/sd/share/icons/dune/64/snake.dr");
    CHECK(!missed);
}

static void test_flash_icon_without_an_sd_copy(void)
{
    char out[96];
    bool missed = true;
    have("/share/icons/dune/40/snake.dr", NULL, NULL, NULL);
    CHECK(resolve("dune", "snake", 40, out, &missed));
    CHECK_STR(out, "/share/icons/dune/40/snake.dr");
    CHECK(!missed);
}

static void test_each_size_and_theme_has_its_own_file(void)
{
    char out[96];
    have("/sd/share/icons/nord-dark/32/snake.dr", "/sd/share/icons/dune/64/snake.dr",
         "/share/icons/dune/application.dr", NULL);
    CHECK(resolve("nord-dark", "snake", 32, out, NULL));
    CHECK_STR(out, "/sd/share/icons/nord-dark/32/snake.dr");
    CHECK(!resolve("nord-dark", "snake", 64, out, NULL));
}

static void test_generic_icon_answers_a_miss(void)
{
    char out[96];
    bool missed = false;
    have("/sd/share/icons/nord-dark/40/application.dr",
         "/share/icons/dune/40/application.dr", NULL, NULL);
    CHECK(resolve("nord-dark", "snake", 40, out, &missed));
    CHECK_STR(out, "/sd/share/icons/nord-dark/40/application.dr");
    CHECK(missed);
}

static void test_flash_generic_icon_is_the_default_themes(void)
{
    char out[96];
    bool missed = false;
    have("/share/icons/dune/32/application.dr", NULL, NULL, NULL);
    CHECK(resolve("rose-pine-light", "snake", 32, out, &missed));
    CHECK_STR(out, "/share/icons/dune/32/application.dr");
    CHECK(missed);
}

static void test_no_icon_name_is_not_a_miss(void)
{
    char out[96];
    bool missed = true;
    have("/share/icons/dune/64/application.dr", NULL, NULL, NULL);
    CHECK(resolve("dune", NULL, 64, out, &missed));
    CHECK_STR(out, "/share/icons/dune/64/application.dr");
    CHECK(!missed);
    missed = true;
    CHECK(resolve("dune", "", 64, out, &missed));
    CHECK(!missed);
}

static void test_nothing_resolves_to_false(void)
{
    char out[96];
    have(NULL, NULL, NULL, NULL);
    CHECK(!resolve("dune", "snake", 64, out, NULL));
}

/* ------------------------------------------------------ cached resolution */

static void test_cached_resolution_probes_the_card_once(void)
{
    char out[96];
    bool missed = false;
    uint8_t entry = UI_ICON_UNRESOLVED;
    have("/sd/share/icons/dune/64/application.dr", NULL, NULL, NULL);
    g_probes = 0;
    CHECK(ui_icon_path_cached(&entry, "dune", "snake", 64, out, 96, exists, &missed));
    CHECK_STR(out, "/sd/share/icons/dune/64/application.dr");
    CHECK(missed);
    CHECK(g_probes > 0);

    int first = g_probes;
    for (int i = 0; i < 5; i++) {
        out[0] = '\0';
        missed = false;
        CHECK(ui_icon_path_cached(&entry, "dune", "snake", 64, out, 96, exists, &missed));
        CHECK_STR(out, "/sd/share/icons/dune/64/application.dr");
        CHECK(missed);
    }
    CHECK_INT(g_probes, first);
}

static void test_cached_miss_with_nothing_on_disk_stays_false(void)
{
    char out[96];
    bool missed = false;
    uint8_t entry = UI_ICON_UNRESOLVED;
    have(NULL, NULL, NULL, NULL);
    CHECK(!ui_icon_path_cached(&entry, "dune", "snake", 64, out, 96, exists, &missed));
    g_probes = 0;
    CHECK(!ui_icon_path_cached(&entry, "dune", "snake", 64, out, 96, exists, &missed));
    CHECK(missed);
    CHECK_INT(g_probes, 0);
}

static void test_cached_entry_resolves_again_once_reset(void)
{
    char out[96];
    uint8_t entry = UI_ICON_UNRESOLVED;
    have("/share/icons/dune/40/application.dr", NULL, NULL, NULL);
    CHECK(ui_icon_path_cached(&entry, "dune", "snake", 40, out, 96, exists, NULL));
    CHECK_STR(out, "/share/icons/dune/40/application.dr");

    have("/sd/share/icons/dune/40/snake.dr", NULL, NULL, NULL);
    CHECK(ui_icon_path_cached(&entry, "dune", "snake", 40, out, 96, exists, NULL));
    CHECK_STR(out, "/share/icons/dune/40/application.dr");

    entry = UI_ICON_UNRESOLVED;
    CHECK(ui_icon_path_cached(&entry, "dune", "snake", 40, out, 96, exists, NULL));
    CHECK_STR(out, "/sd/share/icons/dune/40/snake.dr");
}

static void test_cached_named_hit_is_not_a_miss(void)
{
    char out[96];
    bool missed = true;
    uint8_t entry = UI_ICON_UNRESOLVED;
    have("/share/icons/dune/32/snake.dr", NULL, NULL, NULL);
    CHECK(ui_icon_path_cached(&entry, "dune", "snake", 32, out, 96, exists, &missed));
    CHECK(!missed);
    missed = true;
    CHECK(ui_icon_path_cached(&entry, "dune", "snake", 32, out, 96, exists, &missed));
    CHECK_STR(out, "/share/icons/dune/32/snake.dr");
    CHECK(!missed);
}

/* -------------------------------------------------------------- sizes */

static void sizes_of(int screen_w, int screen_h, int out[UI_ICON_SIZES])
{
    ui_icon_sizes_scaled(ui_icon_area(screen_w, screen_h, 3),
                         ui_text_scale(ui_short_side(screen_w, screen_h)), out);
}

static void test_slot_sizes_per_board(void)
{
    int s[UI_ICON_SIZES];

    sizes_of(320, 170, s);                                 /* T-Embed 320x170 */
    CHECK_INT(s[0], 64); CHECK_INT(s[1], 40); CHECK_INT(s[2], 32);

    sizes_of(240, 135, s);                                 /* CardPuter 240x135 */
    CHECK_INT(s[0], 56); CHECK_INT(s[1], 36); CHECK_INT(s[2], 28);

    sizes_of(480, 800, s);                            /* Guition 480x800: cap 64 x 2 */
    CHECK_INT(s[0], 128); CHECK_INT(s[1], 80); CHECK_INT(s[2], 64);

    sizes_of(800, 480, s);                            /* the same panel turned */
    CHECK_INT(s[0], 128); CHECK_INT(s[1], 80); CHECK_INT(s[2], 64);
}

/* PORT-P4-03: the glyph scale is max(1, short side / 240), and the icon cap and the bars
 * follow it; below 480 px everything is what it was. */
static void test_text_scale_and_what_follows_it(void)
{
    CHECK_INT(ui_text_scale(135), 1);
    CHECK_INT(ui_text_scale(170), 1);
    CHECK_INT(ui_text_scale(239), 1);
    CHECK_INT(ui_text_scale(240), 1);
    CHECK_INT(ui_text_scale(479), 1);
    CHECK_INT(ui_text_scale(480), 2);
    CHECK_INT(ui_text_scale(960), UI_TEXT_SCALE_MAX);
    CHECK_INT(ui_text_scale(4000), UI_TEXT_SCALE_MAX);

    CHECK_INT(ui_icon_area(320, 170, 3), 142);      /* two 8 px bars of padding 3 */
    CHECK_INT(ui_icon_area(240, 135, 3), 107);
    CHECK_INT(ui_icon_area(800, 480, 3), 436);      /* two 16 px bars of padding 3 */
    CHECK_INT(ui_icon_area(480, 800, 3), 756);      /* portrait: short side 480, scale 2 */

    CHECK_INT(ui_short_side(480, 800), 480);
    CHECK_INT(ui_short_side(800, 480), 480);
    CHECK_INT(ui_text_scale(ui_short_side(480, 800)), 2);   /* not 3, as the height 800 says */

    for (int h = 40; h < 480; h++) {                  /* the unscaled rule below 480 */
        int a[UI_ICON_SIZES], b[UI_ICON_SIZES];
        sizes_of(2 * h, h, a);
        ui_icon_sizes(ui_icon_area(2 * h, h, 3), b);
        for (int i = 0; i < UI_ICON_SIZES; i++) CHECK_INT(a[i], b[i]);
    }
}

static void test_slot_sizes_stay_inside_the_renderer_bounds(void)
{
    for (int h = 40; h <= 480; h++) {
        int s[UI_ICON_SIZES];
        ui_icon_sizes(h, s);
        for (int i = 0; i < UI_ICON_SIZES; i++) {
            CHECK(s[i] >= UI_ICON_SIZE_MIN && s[i] <= UI_ICON_SIZE_MAX);
            if (i) CHECK(s[i] < s[i - 1]);
        }
    }
}

/* ------------------------------------------------------- the carousel */

static char s_asked[16][96];
static int  s_asked_size[16];
static int  s_n_asked;

static const char *provider(int idx, int size, void *ctx)
{
    (void)ctx;
    if (s_n_asked >= 16) return NULL;
    s_asked_size[s_n_asked] = size;
    snprintf(s_asked[s_n_asked], sizeof s_asked[0], "/icon/%d/%d.dr", size, idx);
    return s_asked[s_n_asked++];
}

static void test_carousel_blits_each_slot_at_its_own_size_unscaled(void)
{
    static const char *labels[5] = { "a", "b", "c", "d", "e" };
    ui_carousel_t c;
    int sizes[UI_ICON_SIZES];

    sizes_of(320, 170, sizes);
    ui_carousel_init(&c, 0, 14, 320, ui_icon_area(320, 170, 3));
    ui_carousel_set_items(&c, labels, 5, provider, NULL);
    c.sel = 2;
    s_rects = s_row_blits = s_loads = s_blits = s_n_asked = 0;

    ui_carousel_draw(NULL, &c);

    CHECK_INT(s_n_asked, 5);
    CHECK_INT(s_blits, 5);
    CHECK_INT(s_loads, 0);
    CHECK_INT(s_row_blits, 0);
    CHECK_INT(s_asked_size[4], sizes[0]);         /* the focused one is drawn last */
    for (int i = 0; i < 4; i++)
        CHECK(s_asked_size[i] == sizes[1] || s_asked_size[i] == sizes[2]);
    for (int i = 0; i < 5; i++) CHECK_STR(s_blit[i].path, s_asked[i]);
}

/* PORT-P4-03: a carousel told the 480 px screen's text scale asks for the larger sizes
 * of the icons the board pre-renders, and an untouched one keeps the 64 px cap. */
static void test_carousel_at_text_scale_2_asks_for_the_larger_sizes(void)
{
    static const char *labels[5] = { "a", "b", "c", "d", "e" };
    ui_carousel_t c;
    int sizes[UI_ICON_SIZES];

    sizes_of(800, 480, sizes);
    ui_carousel_init(&c, 0, 22, 800, ui_icon_area(800, 480, 3));
    ui_carousel_set_scale(&c, ui_text_scale(480));
    ui_carousel_set_items(&c, labels, 5, provider, NULL);
    c.sel = 2;
    s_rects = s_row_blits = s_loads = s_blits = s_n_asked = 0;
    ui_carousel_draw(NULL, &c);
    CHECK_INT(s_n_asked, 5);
    CHECK_INT(s_asked_size[4], 128);
    CHECK_INT(sizes[0], 128);

    ui_carousel_init(&c, 0, 22, 800, ui_icon_area(800, 480, 3));
    ui_carousel_set_items(&c, labels, 5, provider, NULL);
    c.sel = 2;
    s_n_asked = 0;
    ui_carousel_draw(NULL, &c);
    CHECK_INT(s_asked_size[4], UI_ICON_SIZE_MAX);
}

static void test_carousel_without_a_file_draws_the_placeholder(void)
{
    static const char *labels[1] = { "a" };
    ui_carousel_t c;

    ui_carousel_init(&c, 0, 14, 320, ui_icon_area(320, 170, 3));
    ui_carousel_set_items(&c, labels, 1, NULL, NULL);
    s_rects = s_row_blits = s_loads = s_blits = 0;
    ui_carousel_draw(NULL, &c);
    CHECK_INT(s_blits, 0);
    CHECK(s_rects >= 2);
}

/* ------------------------------------------------- the background hook */

static int s_hook_calls;
static struct { int x, y, w, h; void *ctx; } s_hook;

static void bg_hook(ui_t *ui, int x, int y, int w, int h, void *ctx)
{
    (void)ui;
    s_hook.x = x; s_hook.y = y; s_hook.w = w; s_hook.h = h; s_hook.ctx = ctx;
    ev('H', x, y, w, h, 0);
    s_hook_calls++;
}

static void test_carousel_bg_hook_replaces_only_the_first_fill(void)
{
    static const char *labels[3] = { "a", "b", "c" };
    static int token;
    ui_carousel_t c;
    int area_h = ui_icon_area(240, 135, 3);

    ui_carousel_init(&c, 0, 14, 240, area_h);
    CHECK(c.bg_fn == NULL);
    ui_carousel_set_items(&c, labels, 3, provider, NULL);

    s_n_ev = s_n_asked = s_blits = 0;
    ui_carousel_draw(NULL, &c);
    CHECK_INT(s_ev[0].kind, 'R');
    CHECK_INT(s_ev[0].x, 0);
    CHECK_INT(s_ev[0].y, 14);
    CHECK_INT(s_ev[0].w, 240);
    CHECK_INT(s_ev[0].h, area_h);
    CHECK_INT(s_ev[0].col, 0x0A0B);
    CHECK_INT(s_n_ev, 5);                       /* fill, three icons, label */
    CHECK_INT(s_ev[4].kind, 'L');
    int plain_events = s_n_ev;

    c.bg_fn = bg_hook;
    c.bg_ctx = &token;
    s_n_ev = s_n_asked = s_blits = s_hook_calls = 0;
    ui_carousel_draw(NULL, &c);
    CHECK_INT(s_hook_calls, 1);
    CHECK(s_hook.ctx == &token);
    CHECK_INT(s_hook.x, 0);
    CHECK_INT(s_hook.y, 14);
    CHECK_INT(s_hook.w, 240);
    CHECK_INT(s_hook.h, area_h);
    CHECK_INT(s_ev[0].kind, 'H');
    CHECK_INT(s_n_ev, plain_events);
    for (int i = 1; i < 4; i++) CHECK_INT(s_ev[i].kind, 'B');
    CHECK_INT(s_blits, 3);
    CHECK_INT(s_ev[4].kind, 'L');
    CHECK_INT(s_ev[4].col, 0x0A0B);            /* the label keeps its opaque band */
}

/* ------------------------------------------------------------- themes */

static void test_default_theme_and_unknown_names(void)
{
    CHECK_STR(ui_icon_theme(), "dune");
    ui_icon_theme_set("no-such-theme");
    CHECK_STR(ui_icon_theme(), "dune");
    ui_icon_theme_set("nord-light");
    CHECK_STR(ui_icon_theme(), "nord-light");
    ui_icon_theme_set(UI_THEME_DEFAULT);
    ui_theme_def_t def;
    CHECK_INT(ui_theme_def_find("catppuccin-dark", &def), 0);
    CHECK_INT(ui_theme_def_find(NULL, &def), -EINVAL);
    CHECK_INT(ui_theme_def_at(ui_theme_count(), &def), -ENOENT);
    CHECK_INT(ui_theme_def_at(0, &def), 0);
    CHECK_STR(def.name, "dune");
}

/* ------------------------------------------------------------- icon packs */

static const char *g_packed[4];

static bool has_pack(const char *ref)
{
    for (int i = 0; i < 4; i++)
        if (g_packed[i] && strcmp(g_packed[i], ref) == 0) return true;
    return false;
}

static bool packed(const char *icon, int size, char *out, bool *missed)
{
    uint8_t entry = UI_ICON_UNRESOLVED;
    return ui_icon_path_packed(&entry, "dune", icon, size, out, 96, exists, has_pack, missed);
}

static void test_a_pack_answers_before_the_files(void)
{
    char out[96];
    bool missed = true;

    g_packed[0] = "/sd/share/icons/dune/icons.pack#64:snake";
    have("/sd/share/icons/dune/64/snake.dr", NULL, NULL, NULL);
    g_probes = 0;
    CHECK(packed("snake", 64, out, &missed));
    CHECK_STR(out, "/sd/share/icons/dune/icons.pack#64:snake");
    CHECK(!missed);
    CHECK_INT(g_probes, 0);
}

static void test_a_name_the_pack_lacks_falls_to_the_files(void)
{
    char out[96];
    bool missed = true;

    g_packed[0] = "/sd/share/icons/dune/icons.pack#40:snake";   /* another size */
    have("/sd/share/icons/dune/64/snake.dr", NULL, NULL, NULL);
    CHECK(packed("snake", 64, out, &missed));
    CHECK_STR(out, "/sd/share/icons/dune/64/snake.dr");
    CHECK(!missed);
}

static void test_the_generic_icon_is_the_packs_first(void)
{
    char out[96];
    bool missed = false;

    g_packed[0] = "/sd/share/icons/dune/icons.pack#64:application";
    have("/sd/share/icons/dune/64/application.dr", NULL, NULL, NULL);
    CHECK(packed("snake", 64, out, &missed));
    CHECK_STR(out, "/sd/share/icons/dune/icons.pack#64:application");
    CHECK(missed);

    g_packed[0] = NULL;                 /* no pack, or an invalid one: today's chain */
    CHECK(packed("snake", 64, out, &missed));
    CHECK_STR(out, "/sd/share/icons/dune/64/application.dr");
    CHECK(missed);
    have(NULL, NULL, NULL, NULL);
    CHECK(!packed("snake", 64, out, &missed));
}

static void test_a_pack_reference_is_remembered_like_a_path(void)
{
    char out[96];
    bool missed = true;
    uint8_t entry = UI_ICON_UNRESOLVED;

    g_packed[0] = "/sd/share/icons/dune/icons.pack#32:snake";
    have(NULL, NULL, NULL, NULL);
    CHECK(ui_icon_path_packed(&entry, "dune", "snake", 32, out, 96, exists, has_pack, &missed));
    g_packed[0] = NULL;                 /* later calls answer from the byte alone */
    out[0] = '\0';
    CHECK(ui_icon_path_packed(&entry, "dune", "snake", 32, out, 96, exists, has_pack, &missed));
    CHECK_STR(out, "/sd/share/icons/dune/icons.pack#32:snake");
    CHECK(!missed);
}

int main(void)
{
    theme_model_use_table();
    test_sd_icon_beats_flash();
    test_flash_icon_without_an_sd_copy();
    test_each_size_and_theme_has_its_own_file();
    test_generic_icon_answers_a_miss();
    test_flash_generic_icon_is_the_default_themes();
    test_no_icon_name_is_not_a_miss();
    test_nothing_resolves_to_false();
    test_cached_resolution_probes_the_card_once();
    test_cached_miss_with_nothing_on_disk_stays_false();
    test_cached_entry_resolves_again_once_reset();
    test_cached_named_hit_is_not_a_miss();
    test_slot_sizes_per_board();
    test_slot_sizes_stay_inside_the_renderer_bounds();
    test_text_scale_and_what_follows_it();
    test_carousel_blits_each_slot_at_its_own_size_unscaled();
    test_carousel_at_text_scale_2_asks_for_the_larger_sizes();
    test_carousel_without_a_file_draws_the_placeholder();
    test_carousel_bg_hook_replaces_only_the_first_fill();
    test_default_theme_and_unknown_names();
    test_a_pack_answers_before_the_files();
    test_a_name_the_pack_lacks_falls_to_the_files();
    test_the_generic_icon_is_the_packs_first();
    test_a_pack_reference_is_remembered_like_a_path();
    return t_report("test_ui_icon_path");
}
