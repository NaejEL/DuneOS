#pragma once

/*
 * libui — the system themes and the icon-cache geometry (ICONS-02).
 *
 * A theme is a palette plus eight category colours. The palettes live in one
 * file on flash, /share/themes.bin, which `dbt system build` writes from
 * ui_themes_table.h (tools/dbt/icons.py) and which an app reads one record at a
 * time: no table of themes is linked into any app. The icon cache holds one
 * directory of pre-rendered .dr images per theme, per displayed size:
 * <root>/share/icons/<theme>/<size>/<name>.dr.
 *
 * File: a ui_themes_header_t, then `count` records, each a ui_theme_def_t as
 * little-endian bytes. Without the file, or with another magic or version, every
 * lookup fails with -ENOENT and the system theme falls back to UI_THEME_DEFAULT
 * with the navy palette of ui_theme_default().
 *
 * No gfx and no allocation, so the iconcache bin shares it. Link
 * $SDK/ui/ui_themes.c; ui.c needs it too.
 */

#include <stdbool.h>
#include <stdint.h>

#define UI_THEME_CATEGORIES  8      /* indexed by appmeta_category_t */
#define UI_THEME_DEFAULT     "dune"
#define UI_THEME_NAME_MAX    32     /* with the terminating NUL */

#define UI_THEMES_PATH       "/share/themes.bin"
#define UI_THEMES_MAGIC      0x54             /* "T" */
#define UI_THEMES_VERSION    1

#define UI_ICON_SIZES        3      /* focused item, then one and two steps out */
#define UI_ICON_SIZE_MIN     16
#define UI_ICON_SIZE_MAX     64

typedef struct ui_themes_header {
    uint8_t  magic;             /* UI_THEMES_MAGIC */
    uint8_t  version;           /* UI_THEMES_VERSION: it fixes the record layout */
    uint8_t  count;
    uint8_t  reserved;          /* zero */
    uint16_t record_size;       /* sizeof(ui_theme_def_t), for tools */
    uint16_t reserved2;         /* zero */
} ui_themes_header_t;

typedef struct ui_theme_def {
    char     name[UI_THEME_NAME_MAX];
    uint32_t bg, panel, fg, fg_muted, accent, line, vif;   /* 0xRRGGBB */
    uint32_t bar;         /* bars over a wallpaper, 0xRRGGBB            */
    uint8_t  bar_pct;     /* how opaque they lay over it, percent       */
    uint8_t  reserved[3]; /* zero in the file                           */
    uint32_t shadow;      /* behind a text drawn straight over it       */
    uint32_t cat[UI_THEME_CATEGORIES];
} ui_theme_def_t;

_Static_assert(sizeof(ui_themes_header_t) == 8, "theme file header layout");
_Static_assert(sizeof(ui_theme_def_t) == 104, "theme file record layout");

/* Themes in the file, in file order; 0 when the file is missing or unusable. */
int ui_theme_count(void);

/* Copy a theme record into `out`: 0, or -ENOENT past the end, for an unknown
 * name or without a usable file, -EINVAL for a NULL name. Reads from the file,
 * allocates nothing. */
int ui_theme_def_at(int index, ui_theme_def_t *out);
int ui_theme_def_find(const char *name, ui_theme_def_t *out);

/* The system theme: the `theme` pref (<duneos/libdune.h> duneos_pref_get),
 * read once per process, or UI_THEME_DEFAULT when it is absent, unreadable or
 * names no theme of the file. It picks both the icon directory and ui_create()'s
 * palette. ui_icon_theme_set() overrides it for this process; an unknown name is
 * ignored. The returned string lives as long as the process. */
const char *ui_icon_theme(void);
void        ui_icon_theme_set(const char *name);

/* Persists `name` as the system theme (needs FS_WRITE) and makes it this
 * process's. -ENOENT for a name the file does not list or without a usable file,
 * -EINVAL for a NULL name; otherwise duneos_pref_set()'s result (-ENODEV without
 * /data), with the process's theme unchanged on error. */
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
