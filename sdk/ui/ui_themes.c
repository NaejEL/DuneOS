/*
 * libui — system themes. See <duneos/ui_themes.h>.
 */

#include "duneos/ui_themes.h"

#include <errno.h>
#include <string.h>

#include "duneos/libdune.h"

#define THEME_PREF "theme"
#define THEME_NAME_MAX 32

#define UI_THEME_ROW(name, bg, panel, fg, muted, accent, line, vif, bar, bar_pct, \
                     shadow, c0, c1, c2, c3, c4, c5, c6, c7)                     \
    { name, bg, panel, fg, muted, accent, line, vif, bar, bar_pct, shadow,       \
      { c0, c1, c2, c3, c4, c5, c6, c7 } },

static const ui_theme_def_t k_themes[UI_THEME_COUNT] = {
#include "duneos/ui_themes_table.h"
};

#undef UI_THEME_ROW

#define BAR_GLYPH_H 8

const ui_theme_def_t *ui_theme_def_at(int index)
{
    return (index >= 0 && index < UI_THEME_COUNT) ? &k_themes[index] : NULL;
}

const ui_theme_def_t *ui_theme_def_find(const char *name)
{
    if (!name) return NULL;
    for (int i = 0; i < UI_THEME_COUNT; i++)
        if (strcmp(k_themes[i].name, name) == 0) return &k_themes[i];
    return NULL;
}

static const char *s_icon_theme;

static const char *resolve_pref(void)
{
    char name[THEME_NAME_MAX];
    const ui_theme_def_t *def = NULL;
    if (duneos_pref_get(THEME_PREF, name, sizeof name) == 0)
        def = ui_theme_def_find(name);
    return def ? def->name : UI_THEME_DEFAULT;
}

const char *ui_icon_theme(void)
{
    if (!s_icon_theme) s_icon_theme = resolve_pref();
    return s_icon_theme;
}

void ui_icon_theme_set(const char *name)
{
    const ui_theme_def_t *def = ui_theme_def_find(name);
    if (def) s_icon_theme = def->name;
}

int ui_theme_save(const char *name)
{
    const ui_theme_def_t *def = ui_theme_def_find(name);
    if (!def) return -EINVAL;
    int rc = duneos_pref_set(THEME_PREF, def->name);
    if (rc == 0) s_icon_theme = def->name;
    return rc;
}

static int clampi(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

void ui_icon_sizes(int area_h, int sizes[UI_ICON_SIZES])
{
    int big = clampi(area_h * 52 / 100, 40, UI_ICON_SIZE_MAX);
    big = (big + 4) & ~7;
    sizes[0] = big;
    sizes[1] = (big * 5 / 8 + 2) & ~3;
    sizes[2] = (big / 2 + 2) & ~3;
}

int ui_icon_area_h(int screen_h, int pad)
{
    return screen_h - 2 * (BAR_GLYPH_H + 2 * pad);
}
