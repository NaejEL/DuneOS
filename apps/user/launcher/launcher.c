/*
 * launcher — DuneOS graphical app launcher (contest 2026 centrepiece).
 *
 * Scans the install dirs for .dap apps, groups them by manifest category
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
 * Discovery scans the SD app dirs (where user apps land via deploy / USB-MSC
 * drag & drop), falling back to flash /bin only when those are empty — see
 * k_sd_dirs below for why the order is not the loader's. Each .dap's embedded
 * manifest is read with libappmeta: only apps that
 * declare the `display` capability are shown — that filters out CLI tools and
 * daemons that happen to sit in the same dir. The grid label is the manifest
 * `name`, not the bare filename. Per-app icons come with the Phase 25 pipeline
 * (libappmeta already exposes the icon field for it).
 */

#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/select.h>

#include "duneos/gfx.h"
#include "duneos/ui.h"
#include "duneos/ui_carousel.h"
#include "duneos/appmeta.h"
#include "duneos/input.h"
#include "duneos/ambient.h"
#include "duneos/dlog.h"

#include "launcher_model.h"

extern void duneos_exit(int code);
extern int  duneos_supervisor_chain(const char *child_path);

/* Where we stash the highlighted app's name across a handoff, so the launcher
 * reopens on the same selection after the child exits (ADR 031). */
#define SEL_FILE "/tmp/.launcher_sel"

#define MAX_APPS      32
#define NAME_LEN      32
#define PATH_LEN      288
#define ICON_PATH_LEN 96    /* "/share/icons/<name>.dr" + margin */

static char        s_names[MAX_APPS][NAME_LEN];
static char        s_paths[MAX_APPS][PATH_LEN];
static char        s_icon_names[MAX_APPS][NAME_LEN]; /* manifest icon name, or "" */
static uint8_t     s_cats[MAX_APPS];                 /* appmeta_category_t */
static const char *s_name_ptrs[MAX_APPS];            /* screen order, s_lm.order */
static const char *s_cat_labels[APPMETA_CAT_COUNT];  /* visible categories */
static char        s_icon_scratch[ICON_PATH_LEN];    /* reused by the icon callback */
static int         s_count;
static int         s_total_dap;   /* .dap files seen (before display filter) */
static int         s_meta_ok;     /* of those, manifests read successfully    */
static bool        s_capped;      /* MAX_APPS reached — list truncated (MAGIC-04) */
static uint32_t    s_kb_unmet;    /* bit i: app i needs a keyboard the board lacks */

_Static_assert(MAX_APPS <= 32, "s_kb_unmet holds one bit per listed app");
_Static_assert(MAX_APPS == LM_MAX_APPS, "the model indexes these arrays");

static ui_carousel_t s_car;
static lm_t          s_lm;

/* Removable storage first; flash only when it yielded nothing.
 *
 * Not the loader's order (loader.c s_scan_dirs, /bin first) and deliberately
 * so: the loader resolves a name to anything runnable, while the carousel is
 * a menu of what a human chose to install. Those are different sets. Scanning
 * /bin unconditionally put the boot splash and the launcher itself on the
 * home screen, because the only membership test is the display capability
 * (see below) and both of them declare it.
 *
 * Flash is still scanned when the SD dirs come up empty — that is what makes
 * the launcher usable on a board with no card, which is why /bin was added in
 * the first place. Boot assets are now told apart from launchable apps by the
 * manifest `launchable` flag (LAUNCH-01): splash and the launcher itself
 * declare `launchable: false` and the scan filter drops them, so scanning /bin
 * no longer puts them on the home screen. The SD-first ordering is kept for
 * now; scanning every dir in the loader's own order is the follow-on the flag
 * unlocks, pending a hardware pass. See ROADMAP 4quinquies. */
static const char *const k_sd_dirs[]    = { "/sd/apps", "/sd/bin" };
static const char *const k_flash_dirs[] = { "/bin" };

/* ----- discovery --------------------------------------------------------- */

/* Case-insensitive ".dap" suffix test. strcasecmp is not in the kernel export
 * table, and FAT returns 8.3 names uppercased, so compare by hand. */
static bool has_dap_ext(const char *name, int *base_len)
{
    int len = (int)strlen(name);
    if (len < 4) return false;
    const char *e = name + len - 4;
    char c1 = e[1] | 0x20, c2 = e[2] | 0x20, c3 = e[3] | 0x20;
    if (e[0] != '.' || c1 != 'd' || c2 != 'a' || c3 != 'p') return false;
    *base_len = len - 4;
    return true;
}

static bool already_listed(const char *name)
{
    for (int i = 0; i < s_count; i++)
        if (strcmp(s_names[i], name) == 0) return true;
    return false;
}

static void copy_name(char *dst, const char *src)
{
    int i = 0;
    for (; src[i] && i < NAME_LEN - 1; i++) dst[i] = src[i];
    dst[i] = '\0';
}

static void scan_dir(const char *dir, const input_topology_t *topo)
{
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        int base_len;
        if (!has_dap_ext(e->d_name, &base_len)) continue;
        s_total_dap++;

        char path[PATH_LEN];
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);

        appmeta_t meta;
        if (appmeta_read(path, &meta) != 0) continue;   /* unreadable / not a dap */
        s_meta_ok++;
        if (!meta.has_display) continue;                /* CLI / daemon — hide    */
        if (!meta.launchable) continue;                 /* boot asset / launcher  */

        /* Display name: manifest name, falling back to the filename base. */
        char name[NAME_LEN];
        if (meta.name[0]) {
            copy_name(name, meta.name);
        } else {
            if (base_len >= NAME_LEN) base_len = NAME_LEN - 1;
            memcpy(name, e->d_name, base_len);
            name[base_len] = '\0';
        }
        if (already_listed(name)) continue;

        /* The list is full, but keep scanning so s_total_dap stays honest and
         * the cap is reported rather than hiding apps in silence (MAGIC-04). */
        if (s_count >= MAX_APPS) { s_capped = true; continue; }

        copy_name(s_names[s_count], name);
        memcpy(s_paths[s_count], path, sizeof(s_paths[s_count]));
        copy_name(s_icon_names[s_count], meta.icon);   /* "" if none */
        s_cats[s_count] = meta.category;
        if (appmeta_keyboard_check(&meta, topo) & APPMETA_UNMET_KEYBOARD)
            s_kb_unmet |= 1u << s_count;
        s_count++;
    }
    closedir(d);
}

static void scan_list(const char *const *dirs, size_t n,
                      const input_topology_t *topo)
{
    for (size_t i = 0; i < n; i++) scan_dir(dirs[i], topo);
}

static void scan_apps(const input_topology_t *topo)
{
    s_count = 0;
    s_total_dap = 0;
    s_meta_ok = 0;
    s_capped = false;
    s_kb_unmet = 0;

    scan_list(k_sd_dirs, sizeof(k_sd_dirs) / sizeof(k_sd_dirs[0]), topo);
    if (s_count == 0) {
        scan_list(k_flash_dirs, sizeof(k_flash_dirs) / sizeof(k_flash_dirs[0]),
                  topo);
    }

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

/* Carousel icon provider: resolve item idx's .dr path lazily (ADR 023 search
 * path) into one shared buffer — so per-app storage is just the icon name. */
static const char *launcher_icon(int idx, void *ctx)
{
    (void)ctx;
    int a = app_of(idx);
    return ui_app_icon_path(s_paths[a], s_icon_names[a],
                            s_icon_scratch, sizeof(s_icon_scratch))
               ? s_icon_scratch : NULL;
}

/* Carousel icon provider for the category screen: visible category idx →
 * cat_id[idx] → its /share/icons/cat_<slug>.dr, into the shared buffer; NULL
 * when the category has no asset (OTHER / out-of-range), so the carousel draws
 * placeholder initials — same fallback it uses for an unreadable .dr. */
static const char *category_icon(int idx, void *ctx)
{
    (void)ctx;
    if (idx < 0 || idx >= s_lm.n_cats) return NULL;
    const char *name = lm_cat_icon_name(s_lm.cat_id[idx]);
    if (!name) return NULL;
    snprintf(s_icon_scratch, sizeof(s_icon_scratch), "/share/icons/%s.dr", name);
    return s_icon_scratch;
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

/* Title + reusable libui coverflow carousel + position hint. The carousel owns
 * the icon/label area; the launcher only frames it. */
static void render_home(ui_t *ui)
{
    sync_view();
    ui_clear(ui);
    ui_statusbar_top(ui, screen_title());
    ui_carousel_draw(ui, &s_car);
    char st[32];
    /* A trailing '+' on the total means the list hit MAX_APPS and more apps
     * exist than are shown (MAGIC-04) — the cap is visible, not silent. */
    snprintf(st, sizeof(st), "%d/%d%s   < >  Enter",
             s_car.sel + 1, s_car.n, s_capped ? "+" : "");
    ui_statusbar(ui, st);
    ui_flush(ui);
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

    ui_message(ui, "Run anyway?", body);
    ui_statusbar(ui, "OK: run   Back: cancel");
    ui_flush(ui);

    for (;;) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int n = duneos_input_read(in, it, INPUT_INTENT_BATCH_MAX);
        if (n < 0) return false;   /* a dead input would spin here forever */
        for (int i = 0; i < n; i++) {
            if (it[i].kind == INPUT_INTENT_VALIDATE) return true;
            if (it[i].kind == INPUT_INTENT_BACK)     return false;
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
    DLOGI("launching %s", path);
    save_sel();
    ui_destroy(ui);
    gfx_close(gfx);
    duneos_input_close(in);
    duneos_supervisor_chain(path);
    duneos_exit(0);   /* does not return — supervisor takes over */
}

/* ----- main -------------------------------------------------------------- */

void app_main(void)
{
    /* Diagnostic exit codes mirror g_shell's convention:
     *   10 = display open failed
     *   11 = /dev/input/event0 open failed                                  */
    dlog_open("launcher");

    gfx_ctx_t *gfx = gfx_open_mode(GFX_MODE_STREAM);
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
    int bar_h = 8 + 2 * ui_theme(ui)->pad;
    ui_carousel_init(&s_car, 0, bar_h, ui_screen_w(ui), ui_screen_h(ui) - 2 * bar_h);
    restore_sel();   /* reopen on the app we last handed off to (ADR 031) */

    if (s_count == 0) {
        /* Diagnostic body: how the scan classified every dir it opened — the
         * SD app dirs, plus the /bin fallback, which by construction was
         * always tried if we are here (scan_apps falls back on exactly the
         * s_count == 0 that got us into this branch). Lets us tell apart
         * "dirs empty / wrong paths" (0 dap), "manifests unreadable"
         * (dap>read), and "no graphical apps / stale builds without
         * capabilities" (read>0, gui 0) without a serial console. */
        char body[64];
        snprintf(body, sizeof(body), "sd+flash: %d dap, %d read, %d gui",
                 s_total_dap, s_meta_ok, s_count);
        ui_message(ui, "No apps found", body);
        ui_statusbar(ui, "Empty");
        ui_flush(ui);
    } else {
        render_home(ui);
    }

    for (;;) {
        /* Block on input, but wake every ~150 ms to refresh the modifier
         * indicator: one-shot held modifiers arm silently on release (no key
         * event), so we can't rely on input alone to drive the status bar. */
        int ifd = duneos_input_fd(&in);
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(ifd, &rfds);
        struct timeval tv = { 0, 150000 };
        if (select(ifd + 1, &rfds, NULL, NULL, &tv) <= 0) {
            ui_statusbar_top_poll(ui, screen_title());
            continue;
        }

        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int n = duneos_input_read(&in, it, INPUT_INTENT_BATCH_MAX);
        if (n <= 0 || s_count == 0) { ui_statusbar_top_poll(ui, screen_title()); continue; }

        /* A fast spin yields several intents at once. Move through all of them
         * and repaint once: one redraw per notch over SPI would lag behind the
         * knob. */
        bool moved = false;
        for (int i = 0; i < n; i++) {
            switch (lm_intent(&s_lm, &it[i])) {
            case LM_MOVED:
            case LM_SCREEN:
                moved = true;
                break;
            case LM_LAUNCH: {
                const char *path = s_paths[lm_selected_app(&s_lm)];
                if (confirm_requires(path, ui, &in))
                    launch(path, gfx, ui, &in);   /* hands off + exits */
                /* Cancelled: the rest of this batch was queued before the
                 * prompt, so it must not move the grid behind the user's back. */
                n = i + 1;
                moved = true;   /* repaint the grid over the prompt */
                break;
            }
            case LM_NONE:   /* incl. BACK on the category screen: home does not quit */
                break;
            }
        }
        if (moved) render_home(ui);
        else       ui_statusbar_top_poll(ui, screen_title());
    }
}
