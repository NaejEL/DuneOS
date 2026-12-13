/*
 * sdk/ui/ui_carousel.c — the icon search path (ADR 023, ASSETS-01), compiled
 * from the shipped source with the existence test injected: adjacent .dr, then
 * the SD copy before the flash copy, then application.dr the same way.
 *
 * ui_carousel.c also draws; the gfx, ui and image symbols it links against are
 * stubbed below and never reached by these cases.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "duneos/ui_carousel.h"
#include "duneos/image.h"
#include "tassert.h"

void gfx_rect(gfx_ctx_t *c, int x, int y, int w, int h, uint16_t col)
{ (void)c; (void)x; (void)y; (void)w; (void)h; (void)col; }
void gfx_text(gfx_ctx_t *c, int x, int y, const char *s, uint16_t fg, uint16_t bg)
{ (void)c; (void)x; (void)y; (void)s; (void)fg; (void)bg; }
void gfx_blit(gfx_ctx_t *c, int x, int y, int w, int h, const uint16_t *px)
{ (void)c; (void)x; (void)y; (void)w; (void)h; (void)px; }
gfx_ctx_t *ui_gfx(const ui_t *ui) { (void)ui; return NULL; }
const ui_theme_t *ui_theme(const ui_t *ui) { (void)ui; return NULL; }
void ui_label(ui_t *ui, int x, int y, int w, const char *s, ui_align_t a,
              uint16_t fg, uint16_t bg)
{ (void)ui; (void)x; (void)y; (void)w; (void)s; (void)a; (void)fg; (void)bg; }
int duneos_image_load_dr(const char *p, duneos_image_t *o)
{ (void)p; (void)o; return -1; }
void duneos_image_free(duneos_image_t *i) { (void)i; }

#define MAX_PRESENT 4

static const char *g_present[MAX_PRESENT];
static int         g_n_present;

static bool exists(const char *path)
{
    for (int i = 0; i < g_n_present; i++)
        if (strcmp(g_present[i], path) == 0) return true;
    return false;
}

static void have(const char *a, const char *b, const char *c, const char *d)
{
    const char *all[MAX_PRESENT] = { a, b, c, d };
    g_n_present = 0;
    for (int i = 0; i < MAX_PRESENT; i++)
        if (all[i]) g_present[g_n_present++] = all[i];
}

static bool resolve_app(const char *icon, char *out, int n)
{
    return ui_app_icon_path_with("/sd/apps/snake.dap", icon, out, n, exists);
}

/* ------------------------------------------------------------------- AC1 */

static void test_adjacent_icon_wins(void)
{
    char out[96];
    have("/sd/apps/snake.dr", "/sd/share/icons/snake.dr", "/share/icons/snake.dr",
         "/sd/share/icons/application.dr");
    CHECK(resolve_app("snake", out, sizeof(out)));
    CHECK_STR(out, "/sd/apps/snake.dr");
}

static void test_sd_theme_icon_beats_flash(void)
{
    char out[96];
    have("/sd/share/icons/snake.dr", "/share/icons/snake.dr",
         "/share/icons/application.dr", NULL);
    CHECK(resolve_app("snake", out, sizeof(out)));
    CHECK_STR(out, "/sd/share/icons/snake.dr");
}

static void test_flash_theme_icon_without_an_sd_copy(void)
{
    char out[96];
    have("/share/icons/snake.dr", "/sd/share/icons/application.dr", NULL, NULL);
    CHECK(resolve_app("snake", out, sizeof(out)));
    CHECK_STR(out, "/share/icons/snake.dr");
}

static void test_application_fallback_is_sd_first(void)
{
    char out[96];
    have("/sd/share/icons/application.dr", "/share/icons/application.dr",
         NULL, NULL);
    CHECK(resolve_app("snake", out, sizeof(out)));
    CHECK_STR(out, "/sd/share/icons/application.dr");

    have("/share/icons/application.dr", NULL, NULL, NULL);
    CHECK(resolve_app("snake", out, sizeof(out)));
    CHECK_STR(out, "/share/icons/application.dr");

    have("/sd/share/icons/application.dr", NULL, NULL, NULL);
    CHECK(resolve_app(NULL, out, sizeof(out)));
    CHECK_STR(out, "/sd/share/icons/application.dr");
    CHECK(resolve_app("", out, sizeof(out)));
    CHECK_STR(out, "/sd/share/icons/application.dr");
}

static void test_nothing_resolves_to_false(void)
{
    char out[96];
    have(NULL, NULL, NULL, NULL);
    CHECK(!resolve_app("snake", out, sizeof(out)));
}

/* ------------------------------------------------------------------- AC2 */

static void test_category_icon_is_sd_first(void)
{
    char out[96];
    have("/sd/share/icons/cat_games.dr", "/share/icons/cat_games.dr", NULL, NULL);
    CHECK(ui_theme_icon_path_with("cat_games", out, sizeof(out), exists));
    CHECK_STR(out, "/sd/share/icons/cat_games.dr");

    have("/share/icons/cat_games.dr", NULL, NULL, NULL);
    CHECK(ui_theme_icon_path_with("cat_games", out, sizeof(out), exists));
    CHECK_STR(out, "/share/icons/cat_games.dr");
}

static void test_category_icon_has_no_generic_fallback(void)
{
    char out[96];
    have("/sd/share/icons/application.dr", "/share/icons/application.dr",
         "/sd/share/icons/cat_nfc.dr", NULL);
    CHECK(!ui_theme_icon_path_with("cat_games", out, sizeof(out), exists));
    CHECK(!ui_theme_icon_path_with(NULL, out, sizeof(out), exists));
    CHECK(!ui_theme_icon_path_with("", out, sizeof(out), exists));
}

int main(void)
{
    test_adjacent_icon_wins();
    test_sd_theme_icon_beats_flash();
    test_flash_theme_icon_without_an_sd_copy();
    test_application_fallback_is_sd_first();
    test_nothing_resolves_to_false();
    test_category_icon_is_sd_first();
    test_category_icon_has_no_generic_fallback();
    return t_report("test_ui_icon_path");
}
