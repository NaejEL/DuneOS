/*
 * launcher — DuneOS graphical app launcher.
 *
 * Scans /bin, /sd/bin and /sd/apps for .dap apps, groups them by manifest category
 * (launcher_model.c), opens on a category screen and each category on its app
 * carousel, and launches the selected app in its own supervisor slot. Built on libui /
 * libgfx in STREAM mode (no back-buffer) so it leaves enough DRAM for the
 * app it spawns.
 *
 * Display ownership: the launcher releases /dev/disp0 before launching and
 * reacquires it on return. Two apps cannot share the display SPI CS at once
 * (see CLAUDE.md), and the launcher has nothing to draw while it blocks on
 * the child anyway.
 *
 * Discovery (lm_scan, launcher_model.c) lists flash and SD apps together in the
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
#include "duneos/appmeta.h"
#include "duneos/input.h"
#include "duneos/ambient.h"
#include <time.h>
#include "duneos/dlog.h"
#include "duneos/libdune.h"

#include "launcher_model.h"

extern void duneos_exit(int code);
extern int  duneos_supervisor_chain(const char *child_path);

/* Where we stash the highlighted app's name across a handoff, so the launcher
 * reopens on the same selection after the child exits (ADR 031). */
#define SEL_FILE "/tmp/.launcher_sel"

#define MAX_APPS      32
#define NAME_LEN      LM_NAME_LEN
#define PATH_LEN      LM_PATH_LEN
#define ICON_PATH_LEN 96    /* "/sd/share/icons/<theme>/<size>/<name>.dr" + margin */

/* The theme iconcache last ran for, in tmpfs: it survives the launcher's
 * relaunch after every app, so a miss that cannot be rendered (an app with an
 * icon name and no icon_svg) starts it once per boot and theme, not once per
 * return to the home screen. */
#define ICONCACHE_MARK   "/tmp/.iconcache"
#define ICONCACHE_NAME   "iconcache"
#define ICONCACHE_SLOTS  4
static const char *const k_iconcache_paths[] = {
    "/bin/iconcache.dap", "/sd/bin/iconcache.dap", "/sd/apps/iconcache.dap",
};

static char        s_names[MAX_APPS][NAME_LEN];
static uint8_t     s_dirs[MAX_APPS];                 /* lm_app_path() directory index */
static char        s_files[MAX_APPS][LM_FILE_LEN];   /* .dap file name in that directory */
static char        s_icon_names[MAX_APPS][NAME_LEN]; /* manifest icon name, or "" */
static uint8_t     s_cats[MAX_APPS];                 /* appmeta_category_t */
static const char *s_name_ptrs[MAX_APPS];            /* screen order, s_lm.order */
static const char *s_cat_labels[APPMETA_CAT_COUNT];  /* visible categories */
static char        s_icon_scratch[ICON_PATH_LEN];    /* reused by the icon callback */
static int         s_count;
static int         s_total_dap;   /* .dap files seen (before display filter) */
static int         s_meta_ok;     /* of those, manifests read successfully    */
static bool        s_capped;      /* MAX_APPS reached — list truncated (MAGIC-04) */
static bool        s_over;        /* a wallpaper shows through the bars and labels */
static bool        s_icon_miss;   /* a drawn icon fell back to the generic one */
static bool        s_cache_busy;  /* iconcache was started and has not exited   */
static const char *s_cache_handoff; /* background start failed: run it in our place */
static uint32_t    s_kb_unmet;    /* bit i: app i needs a keyboard the board lacks */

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

_Static_assert(MAX_APPS <= 32, "s_kb_unmet holds one bit per listed app");
_Static_assert(MAX_APPS == LM_MAX_APPS, "the model indexes these arrays");

static ui_carousel_t s_car;
static lm_t          s_lm;

static void copy_name(char *dst, const char *src)
{
    int i = 0;
    for (; src[i] && i < NAME_LEN - 1; i++) dst[i] = src[i];
    dst[i] = '\0';
}

/* Probe one .dap for the scan: the manifest read and the keyboard check stay
 * here, the merge rules live in launcher_model.c. */
static int probe_dap(void *ctx, const char *path, lm_probe_t *out)
{
    const input_topology_t *topo = ctx;
    appmeta_t meta;
    if (appmeta_read(path, &meta) != 0) return -1;
    out->has_display = meta.has_display;
    out->launchable  = meta.launchable;
    out->category    = meta.category;
    out->kb_unmet    = (appmeta_keyboard_check(&meta, topo) & APPMETA_UNMET_KEYBOARD) != 0;
    copy_name(out->name, meta.name);
    copy_name(out->icon, meta.icon);
    return 0;
}

static DIR *s_dir;

static int open_dir(void *ctx, const char *dir)
{
    (void)ctx;
    s_dir = opendir(dir);
    return s_dir ? 0 : -1;
}

static const char *next_entry(void *ctx)
{
    (void)ctx;
    struct dirent *e = readdir(s_dir);
    return e ? e->d_name : NULL;
}

static void close_dir(void *ctx)
{
    (void)ctx;
    closedir(s_dir);
    s_dir = NULL;
}

static void scan_apps(const input_topology_t *topo)
{
    lm_scan_t scan = {
        .names = s_names, .dirs = s_dirs, .files = s_files, .icons = s_icon_names, .cats = s_cats,
    };
    lm_fs_t fs = {
        .ctx = (void *)topo, .open_dir = open_dir, .next = next_entry,
        .close_dir = close_dir, .probe = probe_dap,
    };
    lm_scan(&scan, &fs);
    s_count     = scan.count;
    s_total_dap = scan.total_dap;
    s_meta_ok   = scan.meta_ok;
    s_capped    = scan.capped;
    s_kb_unmet  = scan.kb_unmet;

    lm_build(&s_lm, &s_names[0][0], NAME_LEN, s_cats, s_count);
    for (int k = 0; k < s_count; k++) s_name_ptrs[k] = s_names[s_lm.order[k]];
    for (int k = 0; k < s_lm.n_cats; k++)
        s_cat_labels[k] = lm_cat_label(s_lm.cat_id[k]);
}

/* ----- rendering --------------------------------------------------------- */

/* Carousel item idx of the open category, as an index into the app arrays. */
static int app_of(int idx)
{
    return s_lm.order[lm_cat_first(&s_lm, s_lm.cat) + idx];
}

static void icon_cache_reset(void)
{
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
                                    s_icon_scratch, sizeof(s_icon_scratch), &missed);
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
    return icon_lookup(s_icon_src[a], s_icon_names[a], size);
}

/* The same for the category screen: category idx → cat_id[idx] → its
 * cat_<slug> image. OTHER has none and shows the generic icon. */
static const char *category_icon(int idx, int size, void *ctx)
{
    (void)ctx;
    if (idx < 0 || idx >= s_lm.n_cats) return NULL;
    int c = s_lm.cat_id[idx];
    return icon_lookup(c < APPMETA_CAT_COUNT ? s_cat_src[c] : NULL,
                       lm_cat_icon_name(c), size);
}

#ifndef UI_NO_PIXEL_CACHES
static const uint16_t *launcher_pixels(int idx, int size, const char *path, void *ctx)
{
    (void)ctx;
    int item = s_lm.screen == LM_SCREEN_CATS ? ICON_CACHE_ITEMS + s_lm.cat_id[idx]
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

static bool theme_already_cached(const char *theme)
{
    char seen[32];
    int fd = open(ICONCACHE_MARK, O_RDONLY);
    if (fd < 0) return false;
    int n = (int)read(fd, seen, sizeof(seen) - 1);
    close(fd);
    if (n <= 0) return false;
    seen[n] = '\0';
    return strcmp(seen, theme) == 0;
}

static __attribute__((noinline)) bool iconcache_running(void)
{
    duneos_slot_info_t slots[ICONCACHE_SLOTS];
    int n = duneos_supervisor_list_slots(slots, ICONCACHE_SLOTS);
    for (int i = 0; i < n; i++)
        if (slots[i].active && strcmp(slots[i].name, ICONCACHE_NAME) == 0) return true;
    return false;
}

/* The cache lives under /sd; an unmounted card registers no mount point, so
 * opening it fails. Without one iconcache has nowhere to write and would only
 * take the home screen away for a run that exits 1. */
static bool icon_storage_present(void)
{
    DIR *d = opendir("/sd");
    if (!d) return false;
    closedir(d);
    return true;
}

/* Start iconcache in its own slot so the home screen stays up with the generic
 * icon until the image appears. When that launch fails (no RAM for a second
 * task), s_cache_handoff is set and the launcher hands off to iconcache instead;
 * a failure is logged, never fatal. */
static void start_iconcache(void)
{
    const char *theme = ui_icon_theme();
    if (theme_already_cached(theme)) return;
    if (!icon_storage_present()) {
        static bool logged;
        if (!logged) DLOGI_SD("no /sd — generic icons stay, iconcache not started");
        logged = true;
        return;
    }

    int fd = open(ICONCACHE_MARK, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        write(fd, theme, (int)strlen(theme));
        close(fd);
    }
    for (size_t i = 0; i < sizeof(k_iconcache_paths) / sizeof(k_iconcache_paths[0]); i++) {
        int have = open(k_iconcache_paths[i], O_RDONLY);
        if (have < 0) continue;
        close(have);
        int rc = duneos_supervisor_launch(k_iconcache_paths[i]);
        if (rc < 0) {
            DLOGW("iconcache not started in the background (%d) — handing off to it", rc);
            s_cache_handoff = k_iconcache_paths[i];
        } else {
            s_cache_busy = true;
        }
        return;
    }
    DLOGW("icons missing for theme %s and no %s to render them", theme, ICONCACHE_NAME);
}

static bool launcher_badge(int idx, void *ctx)
{
    (void)ctx;
    return (s_kb_unmet >> app_of(idx)) & 1u;
}

/* One carousel serves both screens: the category screen draws its per-category
 * icon (initials where a category has no asset), the open category its apps. */
static void sync_view(void)
{
    if (s_lm.screen == LM_SCREEN_CATS) {
        ui_carousel_set_items(&s_car, s_cat_labels, s_lm.n_cats, category_icon, NULL);
        s_car.badge_fn = NULL;
        s_car.sel      = s_lm.cat;
    } else {
        ui_carousel_set_items(&s_car, &s_name_ptrs[lm_cat_first(&s_lm, s_lm.cat)],
                              lm_cat_count(&s_lm, s_lm.cat), launcher_icon, NULL);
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
           (uint32_t)ui_icon_cache_opens(s_icons);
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
    char st[32];
    /* A trailing '+' on the total means the list hit MAX_APPS and more apps
     * exist than are shown (MAGIC-04) — the cap is visible, not silent. */
    snprintf(st, sizeof(st), "%d/%d%s   < >  Enter",
             s_car.sel + 1, s_car.n, s_capped ? "+" : "");
    PART_START(tb2);
    BG_MARK(bg1);
    ui_statusbar(ui, st);
    PART_END(s_t_bar, tb2);
    BAR_LESS_BG(bg1);
    uint32_t px = present(ui, whole ? UI_CAROUSEL_DIRTY_SCREEN : UI_CAROUSEL_DIRTY_MOVE);
    s_painted = true;
    s_painted_screen = s_lm.screen;
    s_painted_cat = s_lm.cat;
    frame_done(s_lm.screen, now_us() - t0, px, files_opened() - o0);
    if (s_icon_miss && !s_cache_busy) start_iconcache();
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
    int cats = s_lm.n_cats;
    int step = s_warm_next++;
    if (step >= (cats + s_count) * per) { s_warm_done = true; return; }
    int k = step % per, i = step / per, size = s_slot_sizes[k];
    int item = i < cats ? ICON_CACHE_ITEMS + s_lm.cat_id[i] : i - cats;
    const char *path = i < cats ? category_icon(i, size, NULL) : icon_lookup(s_icon_src[item], s_icon_names[item], size);
    if (path) (void)ui_icon_cache_get(s_icons, ui_icon_theme(), item, size, path);
    if (s_icon_miss && !s_cache_busy) start_iconcache();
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

/* ----- selection persistence (survives a handoff) ------------------------ */

static void save_sel(void)
{
    int a = lm_selected_app(&s_lm);
    if (a < 0) return;
    int fd = open(SEL_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    write(fd, s_names[a], (int)strlen(s_names[a]));
    close(fd);
}

/* Reopen on the app we handed off to, in its category's carousel, so
 * launcher→game→launcher feels seamless. */
static void restore_sel(void)
{
    char buf[NAME_LEN];
    int fd = open(SEL_FILE, O_RDONLY);
    if (fd < 0) return;
    int n = (int)read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return;
    buf[n] = '\0';
    lm_restore(&s_lm, &s_names[0][0], NAME_LEN, buf);
}

/* ----- requires check (ADR 045) ----------------------------------------- */

/* The kernel writes psram: and heap: right after board:, so the head of the
 * file is all the check needs; reading the display lines too would cost stack. */
#define BOARD_INFO      "/board.info"
#define BOARD_INFO_HEAD 160

/* Read the head of /board.info into buf, dropping a line the read cut short.
 * Returns buf, or NULL when the file is absent or empty. */
static const char *board_info_head(char *buf, int size)
{
    int fd = open(BOARD_INFO, O_RDONLY);
    if (fd < 0) return NULL;
    int n = (int)read(fd, buf, size - 1);
    close(fd);
    if (n <= 0) return NULL;
    buf[n] = '\0';
    char *last_nl = strrchr(buf, '\n');
    if (last_nl) last_nl[1] = '\0';
    return buf;
}

/* The three steps are noinline so their buffers never share a frame with
 * app_main (whose frame sits under every draw path) or with appmeta_read()'s
 * ELF walk: the launcher's stack is computed from the worst case (ADR 029),
 * so stacking them would cost DRAM on a board with no PSRAM. */
static __attribute__((noinline)) unsigned board_verdict(const appmeta_t *meta,
                                                         const char *path,
                                                         const input_topology_t *topo)
{
    char info[BOARD_INFO_HEAD];
    unsigned verdict = appmeta_requires_check(meta,
                                              board_info_head(info, sizeof(info))) |
                       appmeta_keyboard_check(meta, topo);
    if (verdict & APPMETA_FACT_UNKNOWN)
        DLOGW("%s: the board does not report a fact it requires — not checked", path);
    return verdict;
}

static __attribute__((noinline)) bool ask_run_anyway(const appmeta_t *meta,
                                                     unsigned verdict,
                                                     ui_t *ui, duneos_input_t *in)
{
    char body[64];
    if (verdict & APPMETA_UNMET_PSRAM)
        snprintf(body, sizeof(body), "%s needs PSRAM", meta->name);
    else if (verdict & APPMETA_UNMET_HEAP)
        snprintf(body, sizeof(body), "%s needs %u KiB heap", meta->name,
                 (unsigned)(meta->req_min_heap / 1024u));
    else
        snprintf(body, sizeof(body), "%s needs a keyboard", meta->name);

    ui_set_over(ui, false);   /* a prompt on the plain background, as it always was */
    ui_message(ui, "Run anyway?", body);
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
 * grid, and selecting it asks first. Returns true to launch. */
static __attribute__((noinline)) bool confirm_requires(const char *path, ui_t *ui,
                                                       duneos_input_t *in)
{
    appmeta_t meta;
    if (appmeta_read(path, &meta) != 0) return true;

    unsigned verdict = board_verdict(&meta, path, &in->topo);
    if (!(verdict & APPMETA_UNMET_MASK)) return true;

    DLOGW("%s: requires not met (0x%x) — asking", path, verdict);
    return ask_run_anyway(&meta, verdict, ui, in);
}

/* ----- launch (navigation-stack handoff, ADR 031) ------------------------ */

/* Release the display + input, register the app as our successor, and exit.
 * The supervisor frees our RAM, runs the app in the freed space, and relaunches
 * us when it exits — so the launcher is never resident during a child, and a
 * RAM-hungry app (e.g. tetris' 32 KiB canvas) gets the contiguous block it needs. */
static void launch(const char *path, gfx_ctx_t *gfx, ui_t *ui, duneos_input_t *in)
{
    DLOGI_SD("launching %s", path);
    save_sel();
    ui_destroy(ui);
    gfx_close(gfx);
    duneos_input_close(in);
    duneos_supervisor_chain(path);
    duneos_exit(0);   /* does not return — supervisor takes over */
}

/* MEM-01: when a second task does not fit beside the launcher, the launcher hands
 * the device to iconcache like it does to an app and is relaunched when it exits.
 * The mark written before the first attempt keeps this to once per boot and theme,
 * so a refused handoff cannot loop. */
static void handoff_to_iconcache(gfx_ctx_t *gfx, ui_t *ui, duneos_input_t *in)
{
    const char *path = s_cache_handoff;
    s_cache_handoff = NULL;
    if (duneos_supervisor_chain(path) != 0) {
        DLOGW("handoff to %s refused — generic icons stay", path);
        return;
    }
    DLOGI_SD("handing off to %s", path);
    save_sel();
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

/* lm_input_t reader: only what is already queued, never a wait. */
static int queued_intents(void *ctx, duneos_intent_t *it, int cap)
{
    duneos_input_t *in = ctx;
    return input_ready(in, 0) ? duneos_input_read(in, it, cap) : 0;
}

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

    ui_t *ui = ui_create(gfx);
    if (!ui) { DLOGE("ui_create failed"); duneos_input_close(&in); gfx_close(gfx); duneos_exit(10); }

    scan_apps(&in.topo);
    if (s_capped)
        DLOGW("app list truncated at %d — more apps installed than shown", MAX_APPS);

    /* Carousel fills the area between the title and status bars; sizes derive
     * from the screen (ADR 024 — responsive). */
    s_bar_h = 8 + 2 * ui_theme(ui)->pad;
    ui_carousel_init(&s_car, 0, s_bar_h, ui_screen_w(ui), ui_screen_h(ui) - 2 * s_bar_h);
    ui_icon_sizes(s_car.h, s_slot_sizes);
    caches_init(ui);
    icon_cache_reset();
    restore_sel();   /* reopen on the app we last handed off to (ADR 031) */

    if (s_count == 0) {
        /* Diagnostic body: how the scan classified every dir it opened (/bin,
         * /sd/bin, /sd/apps). Lets us tell apart
         * "dirs empty / wrong paths" (0 dap), "manifests unreadable"
         * (dap>read), and "no graphical apps / stale builds without
         * capabilities" (read>0, gui 0) without a serial console. */
        char body[64];
        snprintf(body, sizeof(body), "sd+flash: %d dap, %d read, %d gui",
                 s_total_dap, s_meta_ok, s_count);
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
        if (s_cache_handoff) handoff_to_iconcache(gfx, ui, &in);

        /* Block on input, but wake every ~150 ms to refresh the modifier
         * indicator: one-shot held modifiers arm silently on release (no key
         * event), so we can't rely on input alone to drive the status bar. */
        if (!input_ready(&in, WARMING ? WARM_POLL_US : 150000)) {
            if (WARMING) { warm_step(); continue; }
            if (s_cache_busy && !iconcache_running()) {
                s_cache_busy = false;
                icon_cache_reset();
                if (s_count > 0) render_home(ui, true);   /* the new images, now on the card */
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
        s_intents_pending += (uint32_t)dr.intents;
        if (dr.intents == 0 || s_count == 0) { poll_top(ui); continue; }

        bool moved = dr.moved;
        bool whole = false;
        if (dr.launch) {
            int sel = lm_selected_app(&s_lm);
            char path[PATH_LEN];
            if (lm_app_path(s_dirs[sel], s_files[sel], path, sizeof(path)) != 0) {
                DLOGW("%s: path does not fit — not launched", s_files[sel]);
            } else if (confirm_requires(path, ui, &in)) {
                launch(path, gfx, ui, &in);   /* hands off + exits */
            }
            /* Cancelled: what was queued behind the launch stays in the input and
             * is read after the grid is back, not applied behind the prompt. */
            moved = whole = true;   /* repaint the grid over the prompt */
        }
        if (moved) render_home(ui, whole);
        else       poll_top(ui);
    }
}
