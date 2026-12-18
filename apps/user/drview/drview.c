/*
 * drview — .dr raster gallery / viewer.
 *
 * Scans the icon cache (the active theme's largest size) and /sd for .dr images
 * and shows them as a libui coverflow gallery (an icon is its own thumbnail at
 * every size; any other image shows a placeholder there); VALIDATE blits the
 * selected one full-screen. A tiny app — all the work is in libui (ui_carousel)
 * and libimage (duneos_image_blit_dr); this is just the plumbing.
 *
 * Until the ADR 026 "open with" handoff lands, it finds images itself; later it
 * will also accept a path argument from the file explorer.
 */

#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include <dirent.h>

#include "duneos/input.h"
#include "duneos/gfx.h"
#include "duneos/ui.h"
#include "duneos/ui_carousel.h"
#include "duneos/ui_themes.h"
#include "duneos/image.h"

extern void duneos_exit(int code);

#define MAX_IMG  48
#define PATH_LEN 160
#define NAME_LEN 40

static gfx_ctx_t *g;
static ui_t      *ui;
static duneos_input_t s_in;
static uint16_t   s_sw, s_sh;

static char        s_path[MAX_IMG][PATH_LEN];
static char        s_name[MAX_IMG][NAME_LEN];
static const char *s_name_ptr[MAX_IMG];
static bool        s_in_cache[MAX_IMG];   /* from the icon cache: has a file per size */
static char        s_cache_dir[PATH_LEN]; /* <root>/share/icons/<theme>                */
static int         s_n;

static ui_carousel_t s_car;
enum { MODE_GALLERY, MODE_FULL };
static int s_mode;

static int has_dr(const char *n)
{
    int L = (int)strlen(n);
    return L >= 3 && n[L-3] == '.' && (n[L-2]|0x20) == 'd' && (n[L-1]|0x20) == 'r';
}

static void scan(const char *dir, bool in_cache)
{
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while (s_n < MAX_IMG && (e = readdir(d)) != NULL) {
        if (!has_dr(e->d_name)) continue;
        snprintf(s_path[s_n], PATH_LEN, "%s/%s", dir, e->d_name);
        snprintf(s_name[s_n], NAME_LEN, "%s", e->d_name);
        s_name_ptr[s_n] = s_name[s_n];
        s_in_cache[s_n] = in_cache;
        s_n++;
    }
    closedir(d);
}

/* The active theme's images at the carousel's focused size: the SD cache first
 * (it holds every icon), then flash (the generic icon only). */
static void scan_icon_cache(int size)
{
    char dir[PATH_LEN];
    snprintf(s_cache_dir, sizeof(s_cache_dir), "/sd/share/icons/%s", ui_icon_theme());
    snprintf(dir, sizeof(dir), "%s/%d", s_cache_dir, size);
    scan(dir, true);
    snprintf(dir, sizeof(dir), "/share/icons/%s/%d", ui_icon_theme(), size);
    scan(dir, false);
}

/* An icon-cache image has a file at every slot size; any other image has none,
 * and the carousel draws its placeholder rather than scaling it. */
static const char *icon_of(int idx, int size, void *ctx)
{
    static char path[PATH_LEN];
    (void)ctx;
    if (!s_in_cache[idx]) return NULL;
    snprintf(path, sizeof(path), "%s/%d/%s", s_cache_dir, size, s_name[idx]);
    return path;
}

/* Appends "  <control>=<what>" when the board can produce the intent, and
 * nothing when it cannot: a hint never names a control the board lacks. */
static void hint_add(char *buf, size_t cap, uint8_t intent, const char *what)
{
    const char *ctl = duneos_input_intent_label(&s_in.topo, intent);
    if (!ctl) return;
    size_t l = strlen(buf);
    if (l < cap) snprintf(buf + l, cap - l, "%s%s=%s", l ? "  " : "", ctl, what);
}

static void draw_gallery(void)
{
    ui_clear(ui);
    ui_titlebar(ui, "drview");
    char st[40] = "";
    if (s_n == 0) {
        hint_add(st, sizeof(st), INPUT_INTENT_BACK, "quit");
        ui_message(ui, "No .dr images", st);
        ui_flush(ui);
        return;
    }
    ui_carousel_draw(ui, &s_car);
    snprintf(st, sizeof(st), "%d/%d", s_car.sel + 1, s_n);
    hint_add(st, sizeof(st), INPUT_INTENT_VALIDATE, "view");
    hint_add(st, sizeof(st), INPUT_INTENT_BACK, "quit");
    ui_statusbar(ui, st);
    ui_flush(ui);
}

static void draw_full(void)
{
    ui_clear(ui);
    const char *p = s_path[s_car.sel];
    uint16_t iw, ih;
    if (duneos_image_info_dr(p, &iw, &ih) == 0) {
        int x = ((int)s_sw - (int)iw) / 2, y = ((int)s_sh - (int)ih) / 2;
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        duneos_image_blit_dr_over(g, x, y, p, GFX_BLACK);
    }
    ui_statusbar(ui, s_name[s_car.sel]);
    ui_flush(ui);
}

void app_main(void)
{
    g = gfx_open_mode(GFX_MODE_STREAM);
    if (!g) duneos_exit(10);
    if (duneos_input_open(&s_in) != 0) { gfx_close(g); duneos_exit(11); }
    ui = ui_create(g);
    if (!ui) { duneos_input_close(&s_in); gfx_close(g); duneos_exit(10); }
    ui_size(ui, &s_sw, &s_sh);

    int sizes[UI_ICON_SIZES];
    ui_icon_sizes(ui_icon_area(s_sw, s_sh, ui_theme(ui)->pad), sizes);
    scan_icon_cache(sizes[0]);
    scan("/sd", false);

    int bar_h = 8 + 2 * ui_theme(ui)->pad;
    ui_carousel_init(&s_car, 0, bar_h, s_sw, s_sh - 2 * bar_h);
    ui_carousel_set_items(&s_car, s_name_ptr, s_n, icon_of, NULL);
    draw_gallery();

    /* Left returns from the full view only on a keyboard. Without one, the ALT
     * pair comes from a wheel under the double-click latch, which must never
     * mean back. */
    bool kb = duneos_input_has_keyboard(&s_in.topo);
    for (;;) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int n = duneos_input_read(&s_in, it, INPUT_INTENT_BATCH_MAX);
        for (int i = 0; i < n; i++) {
            uint8_t k = it[i].kind;
            if (s_mode == MODE_FULL) {
                if (k == INPUT_INTENT_BACK || (kb && k == INPUT_INTENT_ALT_PREV)) {
                    s_mode = MODE_GALLERY;
                    draw_gallery();
                }
                continue;
            }
            if (s_n == 0) {
                if (k == INPUT_INTENT_BACK) goto done;
                continue;
            }
            switch (ui_carousel_intent(&s_car, &it[i])) {
            case UI_CAROUSEL_MOVED:  draw_gallery(); break;
            case UI_CAROUSEL_SELECT: s_mode = MODE_FULL; draw_full(); break;
            case UI_CAROUSEL_CANCEL: goto done;
            case UI_CAROUSEL_NONE:   break;
            }
        }
    }

done:
    ui_destroy(ui);
    duneos_input_close(&s_in);
    gfx_close(g);
    duneos_exit(0);
}
