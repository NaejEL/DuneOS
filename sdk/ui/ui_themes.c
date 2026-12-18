/*
 * libui — system themes. See <duneos/ui_themes.h>.
 */

#include "duneos/ui_themes.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include "duneos/libdune.h"

#define THEME_PREF "theme"

#define BAR_GLYPH_H 8

static int theme_scan(int index, const char *name, ui_theme_def_t *out)
{
    ui_themes_header_t hdr;
    int rc = -ENOENT;
    int fd = open(UI_THEMES_PATH, O_RDONLY);
    if (fd < 0) return rc;
    if (read(fd, &hdr, sizeof hdr) == (ssize_t)sizeof hdr && hdr.magic == UI_THEMES_MAGIC &&
        hdr.version == UI_THEMES_VERSION) {
        for (int i = 0; i < hdr.count && rc == -ENOENT; i++) {
            if (read(fd, out, sizeof *out) != (ssize_t)sizeof *out) rc = -EIO;
            else if (name ? strcmp(out->name, name) == 0 : i == index) rc = 0;
        }
    }
    close(fd);
    return rc;
}

int ui_theme_count(void)
{
    ui_theme_def_t def;
    int n = 0;
    while (theme_scan(n, NULL, &def) == 0) n++;
    return n;
}

int ui_theme_def_at(int index, ui_theme_def_t *out)
{
    return theme_scan(index, NULL, out);
}

int ui_theme_def_find(const char *name, ui_theme_def_t *out)
{
    return name ? theme_scan(-1, name, out) : -EINVAL;
}

static char        s_pref[UI_THEME_NAME_MAX];
static const char *s_icon_theme;

const char *ui_icon_theme(void)
{
    ui_theme_def_t def;
    if (!s_icon_theme)
        s_icon_theme = duneos_pref_get(THEME_PREF, s_pref, sizeof s_pref) == 0 &&
                       ui_theme_def_find(s_pref, &def) == 0 ? s_pref : UI_THEME_DEFAULT;
    return s_icon_theme;
}

void ui_icon_theme_set(const char *name)
{
    ui_theme_def_t def;
    if (ui_theme_def_find(name, &def) != 0) return;
    strcpy(s_pref, name);
    s_icon_theme = s_pref;
}

int ui_theme_save(const char *name)
{
    ui_theme_def_t def;
    int rc = ui_theme_def_find(name, &def);
    if (rc == 0) rc = duneos_pref_set(THEME_PREF, name);
    if (rc == 0) {
        strcpy(s_pref, name);
        s_icon_theme = s_pref;
    }
    return rc;
}

static int clampi(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

#ifdef UI_TEXT_SCALE_FIXED_ONE
void ui_icon_sizes(int area_h, int sizes[UI_ICON_SIZES])
{
    int big = clampi(area_h * 52 / 100, 40, UI_ICON_SIZE_MAX);
#else
void ui_icon_sizes_scaled(int area_h, int scale, int sizes[UI_ICON_SIZES])
{
    int big = clampi(area_h * 52 / 100, 40, UI_ICON_SIZE_MAX * (scale < 1 ? 1 : scale));
#endif
    big = (big + 4) & ~7;
    sizes[0] = big;
    sizes[1] = (big * 5 / 8 + 2) & ~3;
    sizes[2] = (big / 2 + 2) & ~3;
}

#ifndef UI_TEXT_SCALE_FIXED_ONE
void ui_icon_sizes(int area_h, int sizes[UI_ICON_SIZES])
{
    ui_icon_sizes_scaled(area_h, 1, sizes);
}
#endif

#ifdef UI_TEXT_SCALE_FIXED_ONE
int ui_icon_area_h_fixed(int screen_h, int pad)
{
    return screen_h - 2 * (BAR_GLYPH_H + 2 * pad);
}
#else
int ui_icon_area_h(int screen_w, int screen_h, int pad)
{
    return screen_h - 2 * (BAR_GLYPH_H * ui_text_scale(ui_short_side(screen_w, screen_h)) + 2 * pad);
}
#endif
