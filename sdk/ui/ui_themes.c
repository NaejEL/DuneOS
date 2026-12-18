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

static int themes_open(ui_themes_header_t *hdr)
{
    int fd = open(UI_THEMES_PATH, O_RDONLY);
    if (fd < 0) return -ENOENT;
    if (read(fd, hdr, sizeof *hdr) != (ssize_t)sizeof *hdr ||
        memcmp(hdr->magic, UI_THEMES_MAGIC, UI_THEMES_MAGIC_LEN) != 0 ||
        hdr->version != UI_THEMES_VERSION || hdr->record_size != sizeof(ui_theme_def_t)) {
        close(fd);
        return -ENOENT;
    }
    return fd;
}

int ui_theme_count(void)
{
    ui_themes_header_t hdr;
    int fd = themes_open(&hdr);
    if (fd < 0) return 0;
    close(fd);
    return hdr.count;
}

static int theme_scan(int index, const char *name, ui_theme_def_t *out)
{
    ui_themes_header_t hdr;
    int fd = themes_open(&hdr);
    if (fd < 0) return fd;
    int rc = -ENOENT;
    for (int i = 0; i < hdr.count && rc == -ENOENT; i++) {
        if (read(fd, out, sizeof *out) != (ssize_t)sizeof *out) {
            rc = -EIO;
            break;
        }
        out->name[UI_THEME_NAME_MAX - 1] = '\0';
        if (name ? strcmp(out->name, name) == 0 : i == index) rc = 0;
    }
    close(fd);
    return rc;
}

int ui_theme_def_at(int index, ui_theme_def_t *out)
{
    return (index >= 0 && out) ? theme_scan(index, NULL, out) : -ENOENT;
}

int ui_theme_def_find(const char *name, ui_theme_def_t *out)
{
    return (name && out) ? theme_scan(-1, name, out) : -EINVAL;
}

static char s_icon_theme[UI_THEME_NAME_MAX];

static void resolve_pref(void)
{
    ui_theme_def_t def;
    char name[UI_THEME_NAME_MAX];
    if (duneos_pref_get(THEME_PREF, name, sizeof name) == 0 && ui_theme_def_find(name, &def) == 0)
        memcpy(s_icon_theme, def.name, sizeof s_icon_theme);
    else
        strcpy(s_icon_theme, UI_THEME_DEFAULT);
}

const char *ui_icon_theme(void)
{
    if (!s_icon_theme[0]) resolve_pref();
    return s_icon_theme;
}

void ui_icon_theme_set(const char *name)
{
    ui_theme_def_t def;
    if (ui_theme_def_find(name, &def) == 0) memcpy(s_icon_theme, def.name, sizeof s_icon_theme);
}

int ui_theme_save(const char *name)
{
    ui_theme_def_t def;
    int rc = ui_theme_def_find(name, &def);
    if (rc == -ENOENT && ui_theme_count() > 0) rc = -EINVAL;
    if (rc != 0) return rc;
    rc = duneos_pref_set(THEME_PREF, def.name);
    if (rc == 0) memcpy(s_icon_theme, def.name, sizeof s_icon_theme);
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
