#pragma once

/*
 * libui — the eleven system themes and the icon-cache geometry (ICONS-02).
 *
 * A theme is a palette plus eight category colours (ui_themes_table.h); the
 * icon cache holds one directory of pre-rendered .dr images per theme, per
 * displayed size:  <root>/share/icons/<theme>/<size>/<name>.dr.
 *
 * No gfx and no allocation, so the iconcache bin shares it (tools/dbt/icons.py
 * parses the same table). Link $SDK/ui/ui_themes.c; ui.c needs it too.
 */

#include <stdbool.h>
#include <stdint.h>

#define UI_THEME_COUNT       11
#define UI_THEME_CATEGORIES  8      /* indexed by appmeta_category_t */
#define UI_THEME_DEFAULT     "dune"

#define UI_ICON_SIZES        3      /* focused item, then one and two steps out */
#define UI_ICON_SIZE_MIN     16
#define UI_ICON_SIZE_MAX     64

typedef struct ui_theme_def {
    const char *name;
    uint32_t    bg, panel, fg, fg_muted, accent, line, vif;   /* 0xRRGGBB */
    uint32_t    bar;         /* bars over a wallpaper, 0xRRGGBB            */
    uint8_t     bar_pct;     /* how opaque they lay over it, percent       */
    uint32_t    shadow;      /* behind a text drawn straight over it       */
    uint32_t    cat[UI_THEME_CATEGORIES];
} ui_theme_def_t;

const ui_theme_def_t *ui_theme_def_at(int index);
const ui_theme_def_t *ui_theme_def_find(const char *name);   /* NULL if unknown */

/* The system theme: the `theme` pref (<duneos/libdune.h> duneos_pref_get),
 * read once per process, or UI_THEME_DEFAULT when it is absent, unreadable or
 * names no theme. It picks both the icon directory and ui_create()'s palette.
 * ui_icon_theme_set() overrides it for this process; an unknown name is ignored. */
const char *ui_icon_theme(void);
void        ui_icon_theme_set(const char *name);

/* Persists `name` as the system theme (needs FS_WRITE) and makes it this
 * process's. -EINVAL for an unknown name; otherwise duneos_pref_set()'s result
 * (-ENODEV without /data), with the process's theme unchanged on error. */
int         ui_theme_save(const char *name);

/*
 * Pixel sizes of the carousel slots (focused, next, next-next) for a carousel
 * area `area_h` px high: the focused one is 52% of the height clamped to
 * 40..64 and rounded to 8, the others follow it. dbt derives the sizes to
 * pre-render from the panel with the same rule (tools/dbt/icons.py).
 */
void ui_icon_sizes(int area_h, int sizes[UI_ICON_SIZES]);

/* Height of the carousel area for a panel `screen_h` px high, as the launcher
 * lays it out between its two bars. */
int ui_icon_area_h(int screen_h, int pad);
