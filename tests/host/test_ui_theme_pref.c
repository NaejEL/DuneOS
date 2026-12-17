/*
 * sdk/ui — the system theme (SETTINGS-02): ui_icon_theme() resolves the `theme`
 * pref once, ui_create() starts on it, and ui_theme_save() persists a choice.
 * The shipped ui_themes.c is included here so each case can clear its process
 * state; the shipped ui.c is linked, with gfx and the pref calls stubbed.
 */

#include <errno.h>
#include <stdint.h>
#include <string.h>

#include "duneos/ui.h"
#include "tassert.h"

#include "../../sdk/ui/ui_themes.c"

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
void gfx_rect(gfx_ctx_t *c, int x, int y, int w, int h, uint16_t col)
{ (void)c; (void)x; (void)y; (void)w; (void)h; (void)col; }
void gfx_text(gfx_ctx_t *c, int x, int y, const char *s, uint16_t fg, uint16_t bg)
{ (void)c; (void)x; (void)y; (void)s; (void)fg; (void)bg; }

static void fresh(int get_rc, const char *value)
{
    s_icon_theme = NULL;
    s_get_rc = get_rc;
    snprintf(s_get_value, sizeof s_get_value, "%s", value ? value : "");
    s_get_calls = 0;
    s_set_rc = 0;
    s_set_calls = 0;
    s_set_key[0] = s_set_value[0] = '\0';
}

static void test_a_known_pref_is_the_theme(void)
{
    for (int i = 0; i < UI_THEME_COUNT; i++) {
        const char *name = ui_theme_def_at(i)->name;
        fresh(0, name);
        CHECK_STR(ui_icon_theme(), name);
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
    ui_theme_t want = ui_theme_from_def(ui_theme_def_find("nord-light"));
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
    want = ui_theme_from_def(ui_theme_def_find("dune"));
    CHECK_INT(ui_theme(ui)->bg, want.bg);
    CHECK_INT(ui_theme(ui)->fg, want.fg);
    CHECK_INT(ui_theme(ui)->accent, want.accent);
    ui_destroy(ui);

    CHECK(ui_create(NULL) == NULL);
}

static void test_save(void)
{
    fresh(-ENOENT, "");
    CHECK_INT(ui_theme_save("no-such-theme"), -EINVAL);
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

int main(void)
{
    test_a_known_pref_is_the_theme();
    test_anything_else_is_dune();
    test_the_pref_is_read_once();
    test_create_starts_on_the_system_theme();
    test_save();
    return t_report("test_ui_theme_pref");
}
