/*
 * launcher — DuneOS graphical app launcher.
 *
 * The carousel front of the launcher. The catalogue, the selection, the requires
 * verdict, the launch and the iconcache trigger are launcher_core's, shared with any
 * other front; this file is the carousel itself: it opens on a category screen and
 * each category on its app carousel, and asks the core to launch the selected app.
 * Built on libui /
 * libgfx in STREAM mode (no back-buffer) so it leaves enough DRAM for the
 * app it spawns.
 *
 * Display ownership: the launcher releases /dev/disp0 before launching and
 * reacquires it on return. Two apps cannot share the display SPI CS at once
 * (see CLAUDE.md), and the launcher has nothing to draw while it blocks on
 * the child anyway.
 *
 * Discovery (lc_scan, launcher_core) lists flash and SD apps together in the
 * loader's order, one per display name, flash first. Each .dap's embedded
 * manifest is read with libappmeta: only apps that
 * declare the `display` capability are shown — that filters out CLI tools and
 * daemons that happen to sit in the same dir. The grid label is the manifest
 * `name`, not the bare filename.
 *
 * Icons are pre-rendered images of the carousel's exact slot sizes, one
 * directory per theme on the SD card (ICONS-02): the launcher blits them as they
 * are and draws no icon itself. An image the cache lacks shows the generic
 * `application` icon and, once per boot and theme, starts the iconcache bin in
 * the background (or, when there is no room for a second task, in its place: the
 * launcher hands off to it and is relaunched); the carousel is repainted when it
 * exits.
 */

#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <errno.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/select.h>
#include <time.h>

#include "duneos/gfx.h"
#include "duneos/ui.h"
#include "duneos/ui_carousel.h"
#include "duneos/ui_icon_cache.h"
#include "duneos/ui_themes.h"
#include "duneos/ui_wallpaper.h"
#include "duneos/gfx_blend.h"
#include "duneos/icon_pack.h"
#include "duneos/appmeta.h"
#include "duneos/input.h"
#include "duneos/ambient.h"
#include <time.h>
#include "duneos/dlog.h"
#include "duneos/libdune.h"
#include "duneos/board.h"
#include "duneos/led_ring.h"

#include "launcher_model.h"

#define MAX_APPS      LM_MAX_APPS
#define ICON_PATH_LEN 80    /* "/sd/share/icons/<theme>/icons.pack#<size>:<name>" + margin */

static lc_catalog_t   s_cat;                       /* the core's catalogue */
static lc_iconcache_t s_icc;
static const char *s_name_ptrs[MAX_APPS];            /* screen order, s_lm.g.order */
static const char *s_cat_labels[APPMETA_CAT_COUNT];  /* visible categories */
static char        s_icon_scratch[ICON_PATH_LEN];    /* reused by the icon callback */
static bool        s_over;        /* a wallpaper shows through the bars and labels */
static bool        s_icon_miss;   /* a drawn icon fell back to the generic one */

/* Frame timing (PSRAM-EXEC-01, TEMBED-UI-01, TEMBED-UI-02). A frame is what the user
 * waits for: icon path lookups, the .dr reads, the wallpaper and the panel flush are
 * all in it. One set of figures per screen, since the category screen and an app
 * carousel cost differently. The log is written on the card the panel shares and only
 * there (dlog_sd: a board with no card writes nothing to flash), one line per
 * FRAME_LOG_EVERY frames of a screen; the figures are over the whole session, never
 * reset. */
#define FRAME_LOG_EVERY 8
#define SCREEN_COUNT    2
_Static_assert(LM_SCREEN_APPS + 1 == SCREEN_COUNT, "one set of figures per launcher screen");
static const char *const k_screen_name[SCREEN_COUNT] = { "cats", "apps" };
typedef struct {
    uint32_t n, sum_us, max_us;
    uint32_t flush_px;     /* pixels presented, summed over the frames */
    uint32_t sd_opens;     /* files opened while drawing the frames    */
    uint32_t intents;      /* intents applied; more than n = coalesced */
#ifndef UI_NO_PIXEL_CACHES
    uint32_t bg_us, bar_us, flush_us, drain_us;   /* where the frame went, summed */
#endif
} frame_stats_t;
static frame_stats_t s_stats[SCREEN_COUNT];
static uint32_t      s_intents_pending;   /* applied, not yet attributed to a frame */
#ifndef UI_NO_PIXEL_CACHES
/* The parts of a frame (TEMBED-UI-02), on the boards that run the caches: the wallpaper
 * restore, the two bars, the panel flush and the input drain that led to it. The icons
 * and the label are what is left of the frame. Added up here, attributed in frame_done. */
static uint32_t      s_t_bg, s_t_bar, s_t_flush, s_t_drain;
#define PART_START(t)       uint32_t t = now_us()
#define PART_END(acc, t)    ((acc) += now_us() - (t))
#define PARTS_RESET()       (s_t_bg = s_t_bar = s_t_flush = 0)
/* A translucent bar repaints the wallpaper under itself (its backdrop): that time is
 * the wallpaper's, not the bar's. */
#define BG_MARK(v)          uint32_t v = s_t_bg
#define BAR_LESS_BG(bg0)    (s_t_bar -= s_t_bg - (bg0))
#else
#define PART_START(t)       (void)0
#define PART_END(acc, t)    (void)0
#define PARTS_RESET()       (void)0
#define BG_MARK(v)          (void)0
#define BAR_LESS_BG(bg0)    (void)0
#endif
static bool          s_first_logged;

/* Decoded pixels kept in RAM where the pool allows (TEMBED-UI-02): one slot per
 * (item, size) of the largest carousel. An item is an app index, or a category
 * number after the apps, so both screens find the same entries. */
#define ICON_CACHE_ITEMS LM_MAX_APPS
#define ICON_CACHE_SLOTS (ICON_CACHE_ITEMS + APPMETA_CAT_COUNT)
static ui_icon_cache_t *s_icons;
#ifndef UI_NO_PIXEL_CACHES
#define WARM_POLL_US 2000   /* how long the loop waits for input between warm-up steps */
static int  s_warm_next;
static bool s_warm_done = true;   /* until caches_init() has a cache to fill */
#endif

/* What the screen showed after the last frame, to tell a move inside it from a new one. */
static bool        s_painted;
static uint8_t     s_painted_screen;
static uint8_t     s_painted_cat;
static int         s_bar_h;
static uint8_t     s_st_field;    /* width of the "n/N" field the bottom bar shows, in glyphs */

/* Which candidate answered for each (app, slot size) and (category, slot size),
 * so a repaint formats a path instead of probing the card (ui_icon_path_cached).
 * A byte per entry; reset when iconcache may have written new images. */
static uint8_t     s_icon_src[MAX_APPS][UI_ICON_SIZES];
static uint8_t     s_cat_src[APPMETA_CAT_COUNT][UI_ICON_SIZES];
static int         s_slot_sizes[UI_ICON_SIZES];

static uint32_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u);
}

static ui_carousel_t s_car;
static lm_t          s_lm;

static void scan_apps(const input_topology_t *topo)
{
    lc_scan(&s_cat, topo);

    lm_nav_open(&s_lm, &s_cat.names[0][0], LM_NAME_LEN, s_cat.cats, s_cat.count);
    for (int k = 0; k < s_cat.count; k++) s_name_ptrs[k] = s_cat.names[s_lm.g.order[k]];
    for (int k = 0; k < s_lm.g.n_cats; k++)
        s_cat_labels[k] = lm_cat_label(s_lm.g.cat_id[k]);
}

/* ----- rendering --------------------------------------------------------- */

/* Carousel item idx of the open category, as an index into the app arrays. */
static int app_of(int idx)
{
    return s_lm.g.order[lm_cat_first(&s_lm.g, s_lm.cat) + idx];
}

static void icon_cache_reset(void)
{
    icon_pack_end();
    memset(s_icon_src, UI_ICON_UNRESOLVED, sizeof(s_icon_src));
    memset(s_cat_src, UI_ICON_UNRESOLVED, sizeof(s_cat_src));
    ui_icon_cache_reset(s_icons);
#ifndef UI_NO_PIXEL_CACHES
    s_warm_next = 0;
    s_warm_done = !s_icons;
#endif
}

static const char *icon_lookup(uint8_t *row, const char *name, int size)
{
    bool missed;
    uint8_t  once = UI_ICON_UNRESOLVED;
    uint8_t *entry = NULL;
    for (int i = 0; row && i < UI_ICON_SIZES; i++)
        if (s_slot_sizes[i] == size) entry = &row[i];   /* else: not remembered */
    bool found = ui_icon_path_theme(entry ? entry : &once, name, size,
                                    s_icon_scratch, sizeof(s_icon_scratch), icon_pack_has,
                                    &missed);
    if (missed) s_icon_miss = true;
    return found ? s_icon_scratch : NULL;
}

/* Carousel icon provider: resolve item idx's .dr of the slot's exact size lazily
 * (ADR 023 addendum) into one shared buffer — so per-app storage is just the icon
 * name. A miss answers with the generic icon and is remembered. */
static const char *launcher_icon(int idx, int size, void *ctx)
{
    (void)ctx;
    int a = app_of(idx);
    return icon_lookup(s_icon_src[a], s_cat.icons[a], size);
}

/* The same for the category screen: category idx → cat_id[idx] → its
 * cat_<slug> image. OTHER has none and shows the generic icon. */
static const char *category_icon(int idx, int size, void *ctx)
{
    (void)ctx;
    if (idx < 0 || idx >= s_lm.g.n_cats) return NULL;
    int c = s_lm.g.cat_id[idx];
    return icon_lookup(c < APPMETA_CAT_COUNT ? s_cat_src[c] : NULL,
                       lm_cat_icon_name(c), size);
}

#ifndef UI_NO_PIXEL_CACHES
static const uint16_t *launcher_pixels(int idx, int size, const char *path, void *ctx)
{
    (void)ctx;
    int item = s_lm.screen == LM_SCREEN_CATS ? ICON_CACHE_ITEMS + s_lm.g.cat_id[idx]
                                             : app_of(idx);
    return ui_icon_cache_get(s_icons, ui_icon_theme(), item, size, path);
}

/* The alpha plane of the picture launcher_pixels just returned. */
static const uint8_t *launcher_alpha(int idx, int size, void *ctx)
{
    (void)idx; (void)size; (void)ctx;
    return ui_icon_cache_alpha(s_icons);
}
#endif

/* ----- iconcache --------------------------------------------------------- */

static bool launcher_badge(int idx, void *ctx)
{
    (void)ctx;
    return (s_cat.kb_unmet >> app_of(idx)) & 1u;
}

/* One carousel serves both screens: the category screen draws its per-category
 * icon (initials where a category has no asset), the open category its apps. */
static void sync_view(void)
{
    if (s_lm.screen == LM_SCREEN_CATS) {
        ui_carousel_set_items(&s_car, s_cat_labels, s_lm.g.n_cats, category_icon, NULL);
        s_car.badge_fn = NULL;
        s_car.sel      = s_lm.cat;
    } else {
        ui_carousel_set_items(&s_car, &s_name_ptrs[lm_cat_first(&s_lm.g, s_lm.cat)],
                              lm_cat_count(&s_lm.g, s_lm.cat), launcher_icon, NULL);
        s_car.badge_fn = launcher_badge;
        s_car.sel      = s_lm.app;
    }
}

static const char *screen_title(void)
{
    return s_lm.screen == LM_SCREEN_CATS ? "DuneOS"
                                         : s_cat_labels[s_lm.cat];
}

/* Behind the carousel, and behind each bar when the bars are translucent (libui calls
 * it as the bars' backdrop): from the decoded picture where the heap held it, else
 * streamed from the card. The first failure — card gone, file deleted or truncated — is logged once
 * and the plain background is used for the rest of the process, so no repaint
 * retries a dead card. */
static void wallpaper_bg(ui_t *ui, int x, int y, int w, int h, void *ctx)
{
    (void)ctx;
    PART_START(t0);
    int rc = ui_wallpaper_draw(ui, x, y, w, h);
    PART_END(s_t_bg, t0);
    if (rc != 0) {
        DLOGW_SD("wallpaper unusable (%d), plain background", rc);
        s_car.bg_fn = NULL;
        s_over = false;
        ui_set_over(ui, false);
    }
}

/* The pref is read here, once, and the two caches are asked for once: noinline
 * keeps their frames out of app_main's, which sits under every draw path (ADR 029).
 * The wallpaper's buffer goes first: it is one fixed block, the one a frame cannot do
 * without (a streamed wallpaper re-reads the card on every frame), where the icon cache
 * is an LRU that works at any capacity. The icons then take as many slots as the pool
 * still holds, halving the request until it fits. A refusal leaves that picture on the
 * streamed path; the card is not touched here, the first draw decodes. */
static __attribute__((noinline)) void caches_init(ui_t *ui)
{
    int rc = -ENOMEM;
    s_car.blit_fn = icon_pack_blit;
    bool want_wall = ui_wallpaper_name()[0] != '\0';
    if (want_wall) {
        s_car.bg_fn = wallpaper_bg;
        s_over = true;
        ui_set_over(ui, true);
        rc = ui_wallpaper_cache(ui);
    }

    int slots = ICON_CACHE_SLOTS;
#ifndef UI_NO_PIXEL_CACHES
    while (!s_icons && slots >= 1) {
        s_icons = ui_icon_cache_new(s_slot_sizes, UI_ICON_SIZES, slots);
        if (!s_icons) slots /= 2;
    }
    if (s_icons) {
        s_car.pixels_fn = launcher_pixels;
        s_car.alpha_fn  = launcher_alpha;
    }
    /* Icons with alpha blend whether or not there is a wallpaper; the bars and labels
     * turn translucent only with one (above). A streaming board never gets here. */
    ui_set_blend(ui, &gfx_blend_ops, wallpaper_bg, NULL);
#else
    slots = 0;
#endif
    if (!s_icons) slots = 0;
    DLOGI_SD("icons: %s %lu B, %d of %d slots", s_icons ? "cached" : "streamed",
             (unsigned long)(s_icons ? ui_icon_cache_bytes(s_slot_sizes, UI_ICON_SIZES,
                                                           slots) : 0),
             slots, ICON_CACHE_SLOTS);
    if (!want_wall) return;
    DLOGI_SD("wallpaper: %s %lu B", rc == 0 ? "cached" : "streamed",
             (unsigned long)ui_wallpaper_cache_bytes());
#ifndef UI_NO_PIXEL_CACHES
    if (rc != 0)
        DLOGW_SD("wallpaper not cached (%d): no room in the pool, every frame will re-read "
                 "it from the card", rc);
#endif
}

static uint32_t files_opened(void)
{
    return ui_carousel_file_opens() + ui_wallpaper_opens() +
           (uint32_t)ui_icon_cache_opens(s_icons) + icon_pack_opens();
}

static __attribute__((noinline)) void frame_done(int screen, uint32_t us,
                                                 uint32_t px, uint32_t opens)
{
    frame_stats_t *f = &s_stats[screen];
    if (!s_first_logged)
        DLOGI_SD("frame: first %lu us code=0x%08lx", (unsigned long)us,
                 (unsigned long)(uintptr_t)&frame_done);
    s_first_logged = true;
    f->n++;
    f->sum_us += us;
    if (us > f->max_us) f->max_us = us;
    f->flush_px += px;
    f->sd_opens += opens;
    f->intents += s_intents_pending;
    s_intents_pending = 0;
#ifndef UI_NO_PIXEL_CACHES
    f->bg_us += s_t_bg;
    f->bar_us += s_t_bar;
    f->flush_us += s_t_flush;
    f->drain_us += s_t_drain;
    s_t_bg = s_t_bar = s_t_flush = s_t_drain = 0;
#endif
    if (f->n % FRAME_LOG_EVERY != 0) return;
#ifdef UI_NO_PIXEL_CACHES
    DLOGI_SD("frame: screen=%s n=%lu avg_us=%lu max_us=%lu flush_px=%lu "
             "sd_opens=%lu intents=%lu",
             k_screen_name[screen], (unsigned long)f->n,
             (unsigned long)(f->sum_us / f->n), (unsigned long)f->max_us,
             (unsigned long)(f->flush_px / f->n), (unsigned long)f->sd_opens,
             (unsigned long)f->intents);
#else
    uint32_t parts = f->bg_us + f->bar_us + f->flush_us;
    DLOGI_SD("frame: screen=%s n=%lu avg_us=%lu max_us=%lu flush_px=%lu "
             "sd_opens=%lu intents=%lu bg_us=%lu bar_us=%lu icon_us=%lu "
             "flush_us=%lu drain_us=%lu",
             k_screen_name[screen], (unsigned long)f->n,
             (unsigned long)(f->sum_us / f->n), (unsigned long)f->max_us,
             (unsigned long)(f->flush_px / f->n), (unsigned long)f->sd_opens,
             (unsigned long)f->intents, (unsigned long)(f->bg_us / f->n),
             (unsigned long)(f->bar_us / f->n),
             (unsigned long)((f->sum_us > parts ? f->sum_us - parts : 0) / f->n),
             (unsigned long)(f->flush_us / f->n), (unsigned long)(f->drain_us / f->n));
#endif
}

static uint32_t present(ui_t *ui, ui_carousel_dirty_t kind)
{
    ui_rect_t r[UI_CAROUSEL_DIRTY_MAX];
    int n = ui_carousel_dirty(&s_car, ui_screen_w(ui), ui_screen_h(ui), s_bar_h, kind, r);
    uint32_t px = 0;
    PART_START(t0);
    for (int i = 0; i < n; i++) {
        ui_flush_rect(ui, &r[i]);
        px += (uint32_t)(r[i].w * r[i].h);
    }
    PART_END(s_t_flush, t0);
    return px;
}

/* What the bottom bar says of the controls, after "n/N". */
#ifdef DUNEOS_HAVE_TOUCH
#define BAR_KEYS "   "
#elif defined(DUNEOS_HAVE_BOOT_KEY)
#define BAR_KEYS "   Press next Hold open 2x back"
#else
#define BAR_KEYS "   < >  Enter"
#endif

/* A moved selection repaints the icon band, the label and the bottom bar; a new
 * list, a repaint after a prompt or new icon images repaint the whole screen. Either
 * way only the rectangles that changed are presented, never the full frame. */
static void render_home(ui_t *ui, bool whole)
{
    uint32_t t0 = now_us(), o0 = files_opened();
    PARTS_RESET();
    s_icon_miss = false;
    sync_view();
    whole = whole || !s_painted || s_lm.screen != s_painted_screen ||
            (s_lm.screen == LM_SCREEN_APPS && s_lm.cat != s_painted_cat);
    if (whole) {
        if (!s_car.bg_fn) ui_clear(ui);
        PART_START(tb);
        BG_MARK(bg0);
        ui_statusbar_top(ui, screen_title());
        PART_END(s_t_bar, tb);
        BAR_LESS_BG(bg0);
        ui_carousel_draw(ui, &s_car);
    } else {
        ui_carousel_redraw(ui, &s_car);
    }
    icon_pack_end();
    char st[18 + sizeof(BAR_KEYS)];
    /* The bar is repainted whole only when the field changes width; a move rewrites it.
     * A trailing '+' on the total means the list hit MAX_APPS and more apps
     * exist than are shown (MAGIC-04) — the cap is visible, not silent. */
    snprintf(st, sizeof(st), "%d/%d%s" BAR_KEYS,
             s_car.sel + 1, s_car.n, s_cat.capped ? "+" : "");
    PART_START(tb2);
    BG_MARK(bg1);
    int field = (int)(strchr(st, ' ') - st);
    if (!whole && !ui_over(ui) && field == s_st_field) {
        const ui_theme_t *th = ui_theme(ui);
        ui_label(ui, UI_BAR_SIDE(ui, th), ui_screen_h(ui) - s_bar_h + th->pad,
                 field * ui_glyph_w(ui), st, UI_ALIGN_LEFT, th->bar_fg, th->bar_bg);
    } else {
        ui_statusbar(ui, st);
    }
    s_st_field = (uint8_t)field;
    PART_END(s_t_bar, tb2);
    BAR_LESS_BG(bg1);
    uint32_t px = present(ui, whole ? UI_CAROUSEL_DIRTY_SCREEN : UI_CAROUSEL_DIRTY_MOVE);
    s_painted = true;
    s_painted_screen = s_lm.screen;
    s_painted_cat = s_lm.cat;
    frame_done(s_lm.screen, now_us() - t0, px, files_opened() - o0);
    if (s_icon_miss) lc_iconcache_miss(&s_icc, ui_icon_theme());
}

/* Ask the cache for the next (item, size) nobody has displayed yet, so that what the
 * knob reaches later is already decoded: one entry per idle wake-up, categories first.
 * A picture that cannot be had is remembered as unusable too, so after this pass no
 * frame opens a file. It runs only while the input is quiet; the first key ends the
 * wait for it and is served at once. */
#ifndef UI_NO_PIXEL_CACHES
static __attribute__((noinline)) void warm_step(void)
{
    int per = UI_ICON_SIZES;
    int cats = s_lm.g.n_cats;
    int step = s_warm_next++;
    if (step >= (cats + s_cat.count) * per) { s_warm_done = true; return; }
    int k = step % per, i = step / per, size = s_slot_sizes[k];
    int item = i < cats ? ICON_CACHE_ITEMS + s_lm.g.cat_id[i] : i - cats;
    const char *path = i < cats ? category_icon(i, size, NULL) : icon_lookup(s_icon_src[item], s_cat.icons[item], size);
    if (path) (void)ui_icon_cache_get(s_icons, ui_icon_theme(), item, size, path);
    icon_pack_end();
    if (s_icon_miss) lc_iconcache_miss(&s_icc, ui_icon_theme());
    s_icon_miss = false;
}
#endif

#ifdef UI_NO_PIXEL_CACHES
#define WARMING     0
#define WARM_POLL_US 0
#define warm_step() ((void)0)
#else
#define WARMING     (!s_warm_done)
#endif

/* The idle tick repaints the top bar when an indicator changed; on /dev/fb0 that
 * reaches the panel only when the bar's rectangle is presented. */
static void poll_top(ui_t *ui)
{
    if (!ui_statusbar_top_poll(ui, screen_title())) return;
    present(ui, UI_CAROUSEL_DIRTY_TOPBAR);
}

/* ----- launch (navigation-stack handoff, ADR 031) ------------------------ */

static __attribute__((noinline)) bool ask_run_anyway(const lc_verdict_t *v,
                                                     ui_t *ui, duneos_input_t *in)
{
    ui_set_over(ui, false);   /* a prompt on the plain background, as it always was */
    ui_message(ui, "Run anyway?", v->body);
    ui_statusbar(ui, "OK: run   Back: cancel");
    ui_flush(ui);

    for (;;) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int n = duneos_input_read(in, it, INPUT_INTENT_BATCH_MAX);
        if (n < 0) { ui_set_over(ui, s_over); return false; }   /* a dead input would spin here forever */
        for (int i = 0; i < n; i++) {
            if (it[i].kind == INPUT_INTENT_VALIDATE) { ui_set_over(ui, s_over); return true; }
            if (it[i].kind == INPUT_INTENT_BACK)     { ui_set_over(ui, s_over); return false; }
        }
    }
}

/* Warn, never hide: an app whose requires the board does not meet stays in the
 * grid, and selecting it asks first. Returns true to launch. noinline keeps the
 * verdict's buffers out of app_main's frame, which sits under every draw path
 * (ADR 029). */
static __attribute__((noinline)) bool confirm_requires(int idx, ui_t *ui,
                                                       duneos_input_t *in)
{
    lc_verdict_t v;
    if (lc_verdict(&s_cat, idx, &in->topo, &v) != 0) return false;
    if (!v.unmet) return true;
    return ask_run_anyway(&v, ui, in);
}

/* Release the display + input, register the app as our successor, and exit.
 * The supervisor frees our RAM, runs the app in the freed space, and relaunches
 * us when it exits — so the launcher is never resident during a child, and a
 * RAM-hungry app (e.g. tetris' 32 KiB canvas) gets the contiguous block it needs. */
static __attribute__((noinline)) void launch(int idx, gfx_ctx_t *gfx, ui_t *ui,
                                             duneos_input_t *in)
{
    char path[LM_PATH_LEN];
    if (lc_launch_begin(&s_cat, idx, path, sizeof(path)) != 0) return;
    ui_destroy(ui);
    gfx_close(gfx);
    duneos_input_close(in);
    lc_launch_commit(path);
}

/* MEM-01: when a second task does not fit beside the launcher, it hands the device
 * to iconcache like it does to an app and is relaunched when it exits. */
static void handoff_to_iconcache(gfx_ctx_t *gfx, ui_t *ui, duneos_input_t *in,
                                 int selected)
{
    if (lc_iconcache_handoff(&s_icc) != 0) return;
    lc_sel_save(&s_cat, selected);
    ui_destroy(ui);
    gfx_close(gfx);
    duneos_input_close(in);
    duneos_exit(0);   /* does not return — supervisor takes over */
}

/* ----- main -------------------------------------------------------------- */

static bool input_ready(duneos_input_t *in, long usec)
{
    int ifd = duneos_input_fd(in);
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(ifd, &rfds);
    struct timeval tv = { 0, usec };
    return duneos_input_select(ifd + 1, &rfds, &tv) > 0;
}

#ifdef DUNEOS_HAVE_TOUCH
/* A tap opens the focused item; on another one it brings that one to the centre. */
static int aim_tap(duneos_input_t *in, duneos_intent_t *it, int n, int cap)
{
    duneos_touch_t *t = &in->st.touch;
    if (n != 1 || it[0].kind != INPUT_INTENT_VALIDATE || t->down || !t->has) return n;
    int s = ui_carousel_hit(&s_car, t->x);
    t->has = 0;
    if (s == 0) return n;
    for (n = 0; s != 0 && n < cap; n++, s += s < 0 ? 1 : -1)
        it[n] = (duneos_intent_t){ .kind = s < 0 ? INPUT_INTENT_ALT_PREV : INPUT_INTENT_ALT_NEXT };
    return n;
}

#define TOUCH_READS_MAX 32

static struct {
    uint32_t touch_ms;   /* which touch: the time it began */
    int      steps;      /* items it has moved             */
    bool     live;
} s_follow;

/* The row follows the finger, the item nearest the centre is the selected one, and on release the
 * row settles on it. A short flick moves one item. True when the screen changed. */
static __attribute__((noinline)) bool follow_touch(ui_t *ui, duneos_input_t *in)
{
    const duneos_touch_t *t = &in->st.touch;
    if (t->move != INPUT_TOUCH_HORIZONTAL) return false;
    if (t->since_ms != s_follow.touch_ms) {
        s_follow.touch_ms = t->since_ms;
        s_follow.steps    = 0;
        s_follow.live     = true;
    }
    if (!s_follow.live) return false;

    int pitch = ui_carousel_pitch(&s_car);
    int dx = t->x - t->x0;
    int steps = (dx < 0 ? pitch / 2 - dx : -(pitch / 2 + dx)) / pitch;
    if (!t->down && steps == 0 && (dx >= INPUT_TOUCH_SLOP_PX || dx <= -INPUT_TOUCH_SLOP_PX))
        steps = dx < 0 ? 1 : -1;
    while (s_follow.steps != steps) {
        int by = steps > s_follow.steps ? 1 : -1;
        duneos_intent_t it = { .kind = by > 0 ? INPUT_INTENT_ALT_NEXT : INPUT_INTENT_ALT_PREV };
        lm_intent(&s_lm, &it);
        s_follow.steps += by;
    }
    s_car.drag = dx + steps * pitch;
    s_follow.live = t->down;
    if (t->down) return true;
    for (; (s_car.drag > 3 || s_car.drag < -3) && !input_ready(in, 0); s_car.drag /= 2)
        render_home(ui, false);
    s_car.drag = 0;
    return true;
}
#endif

/* lm_input_t reader: only what is already queued, never a wait. */
static int queued_intents(void *ctx, duneos_intent_t *it, int cap)
{
    duneos_input_t *in = ctx;
#ifdef DUNEOS_HAVE_TOUCH
    /* Positions carry no intent: read on to the newest one, but not past the end of a swipe that
     * follow_touch() has not seen. */
    const duneos_touch_t *t = &in->st.touch;
    for (int k = 0; k < TOUCH_READS_MAX && input_ready(in, 0); k++) {
        int n = duneos_input_read(in, it, cap);
        if (n != 0) return aim_tap(in, it, n, cap);
        if (!t->down && t->move == INPUT_TOUCH_HORIZONTAL &&
            (s_follow.live || s_follow.touch_ms != t->since_ms))
            return 0;
    }
    return 0;
#else
    return input_ready(in, 0) ? duneos_input_read(in, it, cap) : 0;
#endif
}

#ifdef DUNEOS_LEDRING_DEV
/* The kernel lights the ring for the knob; this says whether and how, from the led.ring prefs
 * and the system theme (no pref set: comet in the theme's palette). The palettes are the
 * kernel's, so the launcher links no colour engine. */
static void ring_policy(void)
{
    led_ring_cfg_t cfg;
    led_ring_cfg_load(&cfg);
    (void)led_ring_apply(DUNEOS_LEDRING_DEV, &cfg, led_ring_theme_index());
}
#else
static void ring_policy(void) {}
#endif

void app_main(void)
{
    /* Diagnostic exit codes mirror g_shell's convention:
     *   10 = display open failed
     *   11 = /dev/input/event0 open failed                                  */
    dlog_open("launcher");

    gfx_ctx_t *gfx = NULL;
#ifndef UI_NO_PIXEL_CACHES
    /* Where the pool holds the caches it holds a back-buffer too: drawing into RAM
     * and sending only the dirty rows is a handful of writes, where streaming each
     * primitive to /dev/fb0 is one SET_POS + write per row drawn. */
    gfx = gfx_open_mode(GFX_MODE_BUFFERED);
#endif
    if (!gfx) gfx = gfx_open_mode(GFX_MODE_STREAM);
    if (!gfx) { DLOGE("display open failed"); duneos_exit(10); }

    /* Intents, not key codes: the T-Embed's rotary arrives as INPUT_EV_REL and
     * this loop used to drop it, so the board rendered a launcher it could not
     * navigate. State is on the stack — see the caller-owned note in input.h. */
    duneos_input_t in;
    if (duneos_input_open(&in) != 0) {
        DLOGE("/dev/input/event0 open failed"); gfx_close(gfx); duneos_exit(11);
    }

#ifdef DUNEOS_HAVE_TOUCH
    in.st.touch_follow = true;
#endif

    ui_t *ui = ui_create(gfx);
    if (!ui) { DLOGE("ui_create failed"); duneos_input_close(&in); gfx_close(gfx); duneos_exit(10); }

    ring_policy();
    scan_apps(&in.topo);
    if (s_cat.capped)
        DLOGW("app list truncated at %d — more apps installed than shown", MAX_APPS);

    /* Carousel fills the area between the title and status bars; sizes derive
     * from the screen (ADR 024 — responsive). */
#ifdef UI_TEXT_SCALE_FIXED_ONE
    s_bar_h = 8 + 2 * ui_theme(ui)->pad;
    ui_carousel_init(&s_car, 0, s_bar_h, ui_screen_w(ui), ui_screen_h(ui) - 2 * s_bar_h);
    ui_icon_sizes(s_car.h, s_slot_sizes);
#else
    const int text_scale = ui_text_scale(ui_short_side(ui_screen_w(ui), ui_screen_h(ui)));
    ui_set_text_scale(ui, text_scale);
    s_bar_h = ui_glyph_h(ui) + 2 * ui_theme(ui)->pad;
    ui_carousel_init(&s_car, 0, s_bar_h, ui_screen_w(ui), ui_screen_h(ui) - 2 * s_bar_h);
    ui_carousel_set_scale(&s_car, text_scale);
    ui_icon_sizes_scaled(s_car.h, text_scale, s_slot_sizes);
#endif
    caches_init(ui);
    icon_cache_reset();
    lm_restore(&s_lm, lc_sel_load(&s_cat));   /* reopen on the app we last handed off to (ADR 031) */

    if (s_cat.count == 0) {
        /* Diagnostic body: how the scan classified every dir it opened (/bin,
         * /sd/bin, /sd/apps). Lets us tell apart
         * "dirs empty / wrong paths" (0 dap), "manifests unreadable"
         * (dap>read), and "no graphical apps / stale builds without
         * capabilities" (read>0, gui 0) without a serial console. */
        char body[64];
        lc_empty_body(&s_cat, body, sizeof(body));
        ui_set_over(ui, false);
        ui_message(ui, "No apps found", body);
        ui_statusbar(ui, "Empty");
        ui_flush(ui);
    } else {
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        render_home(ui, true);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        DLOGI_SD("gfx: mode=STREAM frame: first %lld us",
              (long long)(t1.tv_sec - t0.tv_sec) * 1000000LL + (t1.tv_nsec - t0.tv_nsec) / 1000);
    }

    for (;;) {
        if (s_icc.handoff) handoff_to_iconcache(gfx, ui, &in, lm_selected_app(&s_lm));

        /* Block on input, but wake every ~150 ms to refresh the modifier
         * indicator: one-shot held modifiers arm silently on release (no key
         * event), so we can't rely on input alone to drive the status bar. */
        if (!input_ready(&in, WARMING ? WARM_POLL_US : 150000)) {
            if (WARMING) { warm_step(); continue; }
            if (lc_iconcache_finished(&s_icc)) {
                icon_cache_reset();
                if (s_cat.count > 0) render_home(ui, true);   /* the new images, now on the card */
            }
            poll_top(ui);
            continue;
        }

        /* Everything the knob queued while the last frame was drawing is applied
         * before the next one: N detents cost one frame, not N. */
        lm_input_t src = { .ctx = &in, .read = queued_intents };
        lm_drain_t dr;
        PART_START(td);
        lm_drain(&s_lm, &src, &dr);
        PART_END(s_t_drain, td);
#ifdef DUNEOS_HAVE_TOUCH
        if (!dr.launch && s_cat.count > 0 && follow_touch(ui, &in)) {
            dr.moved = true;
            dr.intents++;
        }
#endif
        s_intents_pending += (uint32_t)dr.intents;
        if (dr.intents == 0 || s_cat.count == 0) { poll_top(ui); continue; }

        bool moved = dr.moved;
        bool whole = false;
        if (dr.launch) {
            int sel = lm_selected_app(&s_lm);
            if (confirm_requires(sel, ui, &in))
                launch(sel, gfx, ui, &in);   /* hands off + exits */
            /* Cancelled: what was queued behind the launch stays in the input and
             * is read after the grid is back, not applied behind the prompt. */
            moved = whole = true;   /* repaint the grid over the prompt */
        }
        if (moved) render_home(ui, whole);
        else       poll_top(ui);
    }
}
