/*
 * sdk/ui — the system theme (SETTINGS-02): ui_icon_theme() resolves the `theme`
 * pref once, ui_create() starts on it, and ui_theme_save() persists a choice.
 * The palettes come from a theme file the test writes (theme_model.c, which
 * compiles the shipped ui_themes.c, included here so each case can clear its
 * process state); the shipped ui.c is linked, with gfx and the pref calls stubbed.
 */

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/ui.h"
#include "tassert.h"

#include "theme_model.c"

static int  s_get_rc;
static char s_get_value[64];
static int  s_get_calls;
static int  s_set_rc;
static int  s_set_calls;
static char s_set_key[32], s_set_value[64];

int duneos_pref_get(const char *key, char *out, size_t outsz)
{
    s_get_calls++;
    CHECK_STR(key, "theme");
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

void gfx_get_info(const gfx_ctx_t *ctx, uint16_t *w, uint16_t *h)
{ (void)ctx; *w = 240; *h = 135; }
void gfx_flush(gfx_ctx_t *ctx) { (void)ctx; }
void gfx_region(gfx_ctx_t *ctx, int x, int y, int w, int h)
{ (void)ctx; (void)x; (void)y; (void)w; (void)h; }
static int      s_rects, s_texts;
static uint16_t s_rect_col, s_text_bg;
void gfx_rect(gfx_ctx_t *c, int x, int y, int w, int h, uint16_t col)
{ (void)c; (void)x; (void)y; (void)w; (void)h; s_rects++; s_rect_col = col; }
void gfx_text(gfx_ctx_t *c, int x, int y, const char *s, uint16_t fg, uint16_t bg)
{ (void)c; (void)x; (void)y; (void)s; (void)fg; s_texts++; s_text_bg = bg; }

void gfx_text_scaled(gfx_ctx_t *c, int x, int y, const char *s, uint16_t fg, uint16_t bg, int k)
{ (void)k; gfx_text(c, x, y, s, fg, bg); }

static void fresh(int get_rc, const char *value)
{
    s_icon_theme = NULL;
    theme_model_use_table();
    s_get_rc = get_rc;
    snprintf(s_get_value, sizeof s_get_value, "%s", value ? value : "");
    s_get_calls = 0;
    s_set_rc = 0;
    s_set_calls = 0;
    s_set_key[0] = s_set_value[0] = '\0';
}

static ui_theme_t palette_of(const char *name)
{
    ui_theme_def_t def;
    CHECK_INT(ui_theme_def_find(name, &def), 0);
    return ui_theme_from_def(&def);
}

static void test_a_known_pref_is_the_theme(void)
{
    for (int i = 0; i < ui_theme_count(); i++) {
        ui_theme_def_t def;
        CHECK_INT(ui_theme_def_at(i, &def), 0);
        fresh(0, def.name);
        CHECK_STR(ui_icon_theme(), def.name);
    }
}

static void test_anything_else_is_dune(void)
{
    fresh(-ENOENT, "nord-dark");
    CHECK_STR(ui_icon_theme(), "dune");
    fresh(-ENODEV, "nord-dark");
    CHECK_STR(ui_icon_theme(), "dune");
    fresh(-EIO, "nord-dark");
    CHECK_STR(ui_icon_theme(), "dune");
    fresh(0, "no-such-theme");
    CHECK_STR(ui_icon_theme(), "dune");
    fresh(0, "");
    CHECK_STR(ui_icon_theme(), "dune");
    fresh(0, "Nord-Dark");
    CHECK_STR(ui_icon_theme(), "dune");
}

static void test_the_pref_is_read_once(void)
{
    fresh(0, "nord-light");
    for (int i = 0; i < 5; i++) CHECK_STR(ui_icon_theme(), "nord-light");
    CHECK_INT(s_get_calls, 1);

    fresh(-ENODEV, "");
    for (int i = 0; i < 5; i++) CHECK_STR(ui_icon_theme(), "dune");
    CHECK_INT(s_get_calls, 1);

    fresh(0, "nord-light");
    ui_icon_theme_set("rose-pine-light");
    CHECK_STR(ui_icon_theme(), "rose-pine-light");
    CHECK_INT(s_get_calls, 0);
}

static void test_create_starts_on_the_system_theme(void)
{
    static int token;
    gfx_ctx_t *g = (gfx_ctx_t *)&token;

    fresh(0, "nord-light");
    ui_t *ui = ui_create(g);
    CHECK(ui != NULL);
    ui_theme_t want = palette_of("nord-light");
    const ui_theme_t *got = ui_theme(ui);
    CHECK_INT(got->bg, want.bg);
    CHECK_INT(got->fg, want.fg);
    CHECK_INT(got->accent, want.accent);

    ui_theme_t other = ui_theme_default();
    ui_set_theme(ui, &other);
    CHECK_INT(ui_theme(ui)->bg, other.bg);
    ui_destroy(ui);

    fresh(-ENOENT, "");
    ui = ui_create(g);
    CHECK(ui != NULL);
    want = palette_of("dune");
    CHECK_INT(ui_theme(ui)->bg, want.bg);
    CHECK_INT(ui_theme(ui)->fg, want.fg);
    CHECK_INT(ui_theme(ui)->accent, want.accent);
    ui_destroy(ui);

    CHECK(ui_create(NULL) == NULL);
}

static void test_save(void)
{
    fresh(-ENOENT, "");
    CHECK_INT(ui_theme_save("no-such-theme"), -ENOENT);   /* a file without it */
    CHECK_INT(ui_theme_save(NULL), -EINVAL);
    CHECK_INT(s_set_calls, 0);
    CHECK_STR(ui_icon_theme(), "dune");

    CHECK_INT(ui_theme_save("nord-dark"), 0);
    CHECK_INT(s_set_calls, 1);
    CHECK_STR(s_set_key, "theme");
    CHECK_STR(s_set_value, "nord-dark");
    CHECK_STR(ui_icon_theme(), "nord-dark");

    s_set_rc = -ENODEV;
    CHECK_INT(ui_theme_save("nord-light"), -ENODEV);
    CHECK_STR(ui_icon_theme(), "nord-dark");

    s_set_rc = -ENOSPC;
    CHECK_INT(ui_theme_save("rose-pine-light"), -ENOSPC);
    CHECK_STR(ui_icon_theme(), "nord-dark");
}

static int lum(uint32_t c)
{
    return (int)((299u * ((c >> 16) & 255u) + 587u * ((c >> 8) & 255u) + 114u * (c & 255u)) / 1000u);
}

static uint16_t rgb565(uint32_t c)
{
    return GFX_RGB((c >> 16) & 255u, (c >> 8) & 255u, c & 255u);
}

static void test_every_theme_carries_translucent_bar_roles(void)
{
    for (int i = 0; i < ui_theme_count(); i++) {
        ui_theme_def_t def;
        CHECK_INT(ui_theme_def_at(i, &def), 0);
        const ui_theme_def_t *d = &def;
        CHECK(d->bar_pct > 0 && d->bar_pct < 100);          /* translucent, never invisible */
        CHECK(d->bar != d->panel || d->bar == 0);           /* a role of its own */
        CHECK(abs(lum(d->bar) - lum(d->fg)) > 100);         /* the text reads on the bar */
        CHECK(abs(lum(d->shadow) - lum(d->fg)) > 100);      /* and the shadow against the text */
        CHECK((d->bar & 0xFF) == ((d->bar >> 8) & 0xFF) &&
              (d->bar & 0xFF) == ((d->bar >> 16) & 0xFF));  /* a grey */

        ui_theme_t t = ui_theme_from_def(d);
        CHECK_INT(t.bar_over, rgb565(d->bar));
        CHECK_INT(t.shadow, rgb565(d->shadow));
        CHECK(t.bar_alpha > 0 && t.bar_alpha < GFX_ALPHA_MAX);
        CHECK_INT(t.bar_alpha, gfx_alpha_from_percent(d->bar_pct));
        CHECK_INT(t.bar_bg, rgb565(d->panel));              /* the opaque bar is unchanged */
    }
    ui_theme_t def = ui_theme_default();
    CHECK_INT(def.bar_alpha, GFX_ALPHA_MAX);                /* a hand-made theme: opaque */
}

/* ---- over a wallpaper ---------------------------------------------------- */

static int      s_can_blend;
static int      s_backdrops, s_alpha_rects, s_over_texts;
static uint16_t s_alpha_col, s_over_shadow;
static uint8_t  s_alpha_val;

static bool     t_can(const gfx_ctx_t *g) { (void)g; return s_can_blend; }
static void     t_blit(gfx_ctx_t *g, int x, int y, int w, int h, const uint16_t *p,
                       const uint8_t *a, uint16_t u)
{ (void)g; (void)x; (void)y; (void)w; (void)h; (void)p; (void)a; (void)u; }
static void     t_rect(gfx_ctx_t *g, int x, int y, int w, int h, uint16_t c, uint8_t a)
{ (void)g; (void)x; (void)y; (void)w; (void)h; s_alpha_rects++; s_alpha_col = c; s_alpha_val = a; }
static void     t_text(gfx_ctx_t *g, int x, int y, const char *s, uint16_t fg, uint16_t sh)
{ (void)g; (void)x; (void)y; (void)s; (void)fg; s_over_texts++; s_over_shadow = sh; }
static const gfx_blend_ops_t k_ops = { t_can, t_blit, t_rect, t_text };

static void backdrop(ui_t *ui, int x, int y, int w, int h, void *ctx)
{ (void)ui; (void)x; (void)y; (void)w; (void)h; (void)ctx; s_backdrops++; s_rects += 100; }

static void reset_draw(void)
{
    s_rects = s_texts = s_backdrops = s_alpha_rects = s_over_texts = 0;
}

static void test_bars_and_labels_follow_over_only_where_pixels_can_be_read(void)
{
    static int token;
    fresh(0, "nord-dark");
    ui_t *ui = ui_create((gfx_ctx_t *)&token);
    const ui_theme_t *th = ui_theme(ui);

    /* default: opaque bar, boxed label */
    reset_draw();
    ui_statusbar(ui, "hint");
    CHECK_INT(s_alpha_rects, 0);
    CHECK_INT(s_rects, 2);                                  /* the bar, then the label's box */
    CHECK_INT(s_texts, 1);

    /* blend table given, but no picture declared: still opaque */
    ui_set_blend(ui, &k_ops, backdrop, NULL);
    s_can_blend = 1;
    CHECK(ui_blend(ui) == &k_ops);
    CHECK(!ui_over(ui));
    reset_draw();
    ui_statusbar(ui, "hint");
    CHECK_INT(s_alpha_rects, 0);
    CHECK_INT(s_backdrops, 0);

    /* a picture behind: the backdrop, then the theme's bar colour at the theme's alpha,
     * and the text boxless with the theme's shadow */
    ui_set_over(ui, true);
    CHECK(ui_over(ui));
    reset_draw();
    ui_statusbar(ui, "hint");
    CHECK_INT(s_backdrops, 1);
    CHECK_INT(s_alpha_rects, 1);
    CHECK_INT(s_alpha_col, th->bar_over);
    CHECK_INT(s_alpha_val, th->bar_alpha);
    CHECK_INT(s_texts, 0);
    CHECK_INT(s_over_texts, 1);
    CHECK_INT(s_over_shadow, th->shadow);
    CHECK_INT(s_rects, 100);                                /* only the backdrop's fill: no box */

    reset_draw();
    ui_titlebar(ui, "title");
    CHECK_INT(s_alpha_rects, 1);
    CHECK_INT(s_over_texts, 1);

    /* a context with nothing under the pixel (streaming): everything opaque again */
    s_can_blend = 0;
    CHECK(ui_blend(ui) == NULL);
    CHECK(!ui_over(ui));
    reset_draw();
    ui_statusbar(ui, "hint");
    CHECK_INT(s_alpha_rects, 0);
    CHECK_INT(s_over_texts, 0);
    CHECK_INT(s_backdrops, 0);
    CHECK_INT(s_rects, 2);
    CHECK_INT(s_rect_col, th->bar_bg);

    /* turned off */
    s_can_blend = 1;
    ui_set_over(ui, false);
    reset_draw();
    ui_statusbar(ui, "hint");
    CHECK_INT(s_alpha_rects, 0);
    ui_set_blend(ui, NULL, NULL, NULL);
    CHECK(ui_blend(ui) == NULL);
    ui_destroy(ui);
    (void)s_text_bg;
}

/* ---- the theme file ------------------------------------------------------ */

#define TWELFTH_NAME "test-twelfth"
#define TWELFTH_BG   0x123456

static uint8_t s_file[THEME_MODEL_IMAGE_MAX];

static void test_the_file_lists_the_table_in_order_dune_first(void)
{
    fresh(-ENOENT, "");
    CHECK_INT(ui_theme_count(), theme_model_table_count());
    CHECK_INT(ui_theme_count(), 11);
    ui_theme_def_t def;
    CHECK_INT(ui_theme_def_at(0, &def), 0);
    CHECK_STR(def.name, "dune");
    CHECK_INT(ui_theme_def_at(ui_theme_count() - 1, &def), 0);
    CHECK_STR(def.name, "catppuccin-light");
    CHECK_INT(ui_theme_def_at(ui_theme_count(), &def), -ENOENT);
    CHECK_INT(ui_theme_def_at(-1, &def), -ENOENT);
    CHECK_INT(ui_theme_def_find("no-such-theme", &def), -ENOENT);
    CHECK_INT(ui_theme_def_find(NULL, &def), -EINVAL);
}

static void test_a_twelfth_theme_in_the_file_reaches_the_app_unrebuilt(void)
{
    static int token;
    ui_theme_def_t extra;
    memset(&extra, 0, sizeof extra);
    strcpy(extra.name, TWELFTH_NAME);
    extra.bg = TWELFTH_BG;
    extra.fg = 0xFFFFFF;
    extra.bar_pct = 50;
    theme_model_set(s_file, theme_model_image(s_file, sizeof s_file, UI_THEMES_VERSION, &extra));

    s_icon_theme = NULL;
    s_get_rc = 0;
    snprintf(s_get_value, sizeof s_get_value, "%s", TWELFTH_NAME);
    CHECK_INT(ui_theme_count(), 12);
    CHECK_STR(ui_icon_theme(), TWELFTH_NAME);

    ui_t *ui = ui_create((gfx_ctx_t *)&token);
    CHECK(ui != NULL);
    CHECK_INT(ui_theme(ui)->bg, rgb565(TWELFTH_BG));
    ui_destroy(ui);
}

static void test_no_usable_file_leaves_the_defaults(void)
{
    static int token;
    uint8_t wrong[THEME_MODEL_IMAGE_MAX];
    const struct { const uint8_t *img; size_t len; } bad[] = {
        { NULL, 0 },
        { wrong, theme_model_image(wrong, sizeof wrong, UI_THEMES_VERSION + 1, NULL) },
        { wrong, sizeof(ui_themes_header_t) - 1 },
    };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        fresh(0, "nord-light");
        theme_model_set(bad[i].img, bad[i].len);
        CHECK_INT(ui_theme_count(), 0);
        CHECK_STR(ui_icon_theme(), "dune");
        ui_t *ui = ui_create((gfx_ctx_t *)&token);
        CHECK(ui != NULL);
        ui_theme_t def = ui_theme_default();
        CHECK_INT(ui_theme(ui)->bg, def.bg);
        CHECK_INT(ui_theme(ui)->accent, def.accent);
        ui_destroy(ui);
        CHECK_INT(ui_theme_save("dune"), -ENOENT);
        CHECK_INT(s_set_calls, 0);
        ui_theme_def_t d;
        CHECK_INT(ui_theme_def_at(0, &d), -ENOENT);
    }
}

static void test_a_file_with_another_magic_is_refused(void)
{
    uint8_t img[THEME_MODEL_IMAGE_MAX];
    size_t n = theme_model_image(img, sizeof img, UI_THEMES_VERSION, NULL);
    ui_themes_header_t hdr;
    memcpy(&hdr, img, sizeof hdr);
    hdr.magic ^= 1;
    memcpy(img, &hdr, sizeof hdr);
    fresh(0, "nord-light");
    theme_model_set(img, n);
    CHECK_INT(ui_theme_count(), 0);
    CHECK_STR(ui_icon_theme(), "dune");
}

static void test_a_truncated_record_is_not_a_theme(void)
{
    uint8_t img[THEME_MODEL_IMAGE_MAX];
    size_t n = theme_model_image(img, sizeof img, UI_THEMES_VERSION, NULL);
    fresh(0, "nord-light");
    theme_model_set(img, n - 1);
    ui_theme_def_t def;
    CHECK_INT(ui_theme_def_at(theme_model_table_count() - 1, &def), -EIO);
    CHECK_INT(ui_theme_def_at(0, &def), 0);
}

static void test_the_theme_path_never_allocates(void)
{
    static int token;
    ui_theme_def_t def;
    fresh(0, "nord-light");
    unsigned before = theme_model_mallocs();
    (void)ui_theme_count();
    CHECK_INT(ui_theme_def_at(3, &def), 0);
    CHECK_INT(ui_theme_def_find("nord-dark", &def), 0);
    (void)ui_icon_theme();
    ui_icon_theme_set("dune");
    CHECK_INT(ui_theme_save("nord-dark"), 0);
    ui_t *ui = ui_create((gfx_ctx_t *)&token);   /* ui.c's own calloc is not the theme path's */
    unsigned during_create = theme_model_mallocs() - before;
    ui_destroy(ui);
    CHECK_INT(during_create, 0);
    CHECK(theme_model_opens() > 0);
}

int main(void)
{
    test_every_theme_carries_translucent_bar_roles();
    test_bars_and_labels_follow_over_only_where_pixels_can_be_read();
    test_a_known_pref_is_the_theme();
    test_anything_else_is_dune();
    test_the_pref_is_read_once();
    test_create_starts_on_the_system_theme();
    test_save();
    test_the_file_lists_the_table_in_order_dune_first();
    test_a_twelfth_theme_in_the_file_reaches_the_app_unrebuilt();
    test_no_usable_file_leaves_the_defaults();
    test_a_file_with_another_magic_is_refused();
    test_a_truncated_record_is_not_a_theme();
    test_the_theme_path_never_allocates();
    return t_report("test_ui_theme_pref");
}
