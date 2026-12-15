/*
 * settings — what the running board reports about itself (SETTINGS-01). Every
 * panel is fed by a runtime source, never by a compiled-in board fact, so one
 * .dap serves every board (ADR 024). What it does rather than shows: hand off
 * to wifi.dap (ADR 031), restart, and save the system theme (SETTINGS-02).
 *
 * The panel list reuses ui_action_menu, which does not scroll, so the app
 * passes it a window over the items (sm_window_top) instead.
 */

#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/select.h>
#include <sys/time.h>

#include "duneos/gfx.h"
#include "duneos/ui.h"
#include "duneos/input.h"
#include "duneos/ui_action_menu.h"
#include "duneos/ui_themes.h"
#include "duneos/ambient.h"
#include "duneos/battery_ioctl.h"
#include "duneos/known_yaml.h"
#include "duneos/meminfo.h"
#include "duneos/libdune.h"

#include "settings_model.h"

extern int duneos_fs_info(const char *path, uint64_t *total, uint64_t *freeb);

#define APP_NAME     "settings"

#define CELL         8          /* glyph cell, px */
#define TICK_US      250000
#define ROWS_MAX     16
#define KEY_LEN      12
#define VAL_LEN      34
#define PATH_LEN     40
#define INFO_CAP     768        /* vfs.c writes board.info from a 768 B buffer */
#define MOUNTS_MAX   8
#define STATUS_LEN   32

#define BOARD_INFO   "/board.info"

enum { MODE_LIST, MODE_PANEL, MODE_MENU, MODE_THEME, MODE_INPUT };
enum { ACT_OPEN_WIFI, ACT_RESTART };

typedef struct {
    char k[KEY_LEN];
    char v[VAL_LEN];
} row_t;

typedef struct {
    gfx_ctx_t     *g;
    ui_t          *ui;
    duneos_input_t in;
    uint16_t       sw, sh;
    int            bar_h, body_h, row_h;
    int            cols;        /* glyph cells across a row */

    sm_caps_t      caps;
    char           wifi_path[PATH_LEN];
    char           info[INFO_CAP];

    int            ids[SM_PANEL_COUNT];
    ui_action_t    items[SM_PANEL_COUNT];
    int            n;
    int            sel, top;

    int            mode, back_mode;
    int            panel, scroll;
    int            known;       /* remembered networks, read on panel entry */
    int            tsel, ttop;  /* Theme panel cursor and window */
    int            isel, itop;  /* Input panel cursor and window */
    int            cur[SM_IN_GROUPS];   /* stored choice of each input pref */
    input_topology_t board;     /* the board's own, before the input prefs */
    char           status[STATUS_LEN];
    row_t          rows[ROWS_MAX];
    int            nrows;

    ui_action_t      acts[1];
    ui_action_menu_t menu;
} app_t;

/* Scan order of the loader (loader.c s_scan_dirs). */
static const char *const k_app_dirs[] = { "/bin", "/sd/bin", "/sd/apps" };

/* ----- runtime sources ------------------------------------------------------ */

static int exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

static int find_app(const char *name, char *out, int cap)
{
    for (unsigned i = 0; i < sizeof(k_app_dirs) / sizeof(k_app_dirs[0]); i++) {
        snprintf(out, (size_t)cap, "%s/%s.dap", k_app_dirs[i], name);
        if (exists(out)) return 0;
    }
    out[0] = '\0';
    return -1;
}

static void read_info(app_t *a)
{
    int fd = open(BOARD_INFO, O_RDONLY);
    int n  = fd < 0 ? 0 : (int)read(fd, a->info, INFO_CAP - 1);
    if (fd >= 0) close(fd);
    a->info[n > 0 ? n : 0] = '\0';
}

static void read_caps(app_t *a)
{
    a->caps.battery      = exists(AMBIENT_BATTERY_PATH);
    a->caps.wifi_state   = exists(AMBIENT_WIFI_PATH);
    a->caps.sd_available = duneos_vfs_sd_available();
    a->caps.wifi_app     = find_app("wifi", a->wifi_path, PATH_LEN) == 0;
}

static int read_blob(const char *path, void *out, int len)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    int r = (int)read(fd, out, (size_t)len);
    close(fd);
    return r == len ? 0 : -1;
}

static uint32_t uptime_s(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint32_t)ts.tv_sec;
}

/* 3.6 KiB of scratch, taken from the heap pool for the duration of the call
 * rather than added to the task's worst-case stack. */
typedef struct {
    char        buf[KNOWN_YAML_BUF_SIZE];
    known_net_t nets[KNOWN_YAML_MAX_NETS];
} known_scratch_t;

static int known_count(void)
{
    known_scratch_t *k = malloc(sizeof(*k));
    if (!k) return -1;
    /* known_yaml_store_load() would put the read buffer on the stack. */
    char path[KNOWN_YAML_PATH_CAP];
    int rc = known_yaml_store_lookup(path, sizeof(path));
    const char *p;
    int n = -1;
    for (int i = 0; n < 0 && (p = known_yaml_store_read(rc, path, i)); i++)
        n = known_yaml_read(p, k->buf, sizeof(k->buf));
    if (n > 0) n = known_yaml_parse(k->buf, k->nets, KNOWN_YAML_MAX_NETS);
    free(k);
    return n < 0 ? 0 : n;
}

/* ----- panel contents ------------------------------------------------------- */

typedef struct {
    row_t *rows;
    int    n;
} rows_t;

static char *add(rows_t *r, const char *k)
{
    if (r->n >= ROWS_MAX) return NULL;
    row_t *row = &r->rows[r->n++];
    snprintf(row->k, KEY_LEN, "%s", k);
    row->v[0] = '\0';
    return row->v;
}

static void addf(rows_t *r, const char *k, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));
static void addf(rows_t *r, const char *k, const char *fmt, ...)
{
    char *v = add(r, k);
    if (!v) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(v, VAL_LEN, fmt, ap);
    va_end(ap);
}

/* An SSID is up to 32 characters and the CardPuter row is 29: it gets the rows
 * under its key, split at the row width, rather than the space beside it. */
static void add_long(rows_t *r, int cols, const char *k, const char *s)
{
    add(r, k);
    int len = (int)strlen(s);
    for (int off = 0; off < len; off += cols)
        addf(r, "", "%.*s", cols, s + off);
}

/* sm_fmt_bytes writes at most 17 characters (2^64 B in GiB), so `sfx` fits. */
static void add_bytes(rows_t *r, const char *k, uint64_t b, const char *sfx)
{
    char *v = add(r, k);
    if (!v) return;
    sm_fmt_bytes(b, v, VAL_LEN);
    strcat(v, sfx);
}

static void info_row(rows_t *r, const app_t *a, const char *k, const char *key)
{
    char *v = add(r, k);
    if (v && sm_info_get(a->info, key, v, VAL_LEN) < 0)
        snprintf(v, VAL_LEN, "unknown");
}

static void fill_about(const app_t *a, rows_t *r)
{
    info_row(r, a, "board", "board");
    addf(r, "ABI", "%u", (unsigned)__duneos_api_ptr->version);
    addf(r, "Settings", "%s", SM_APP_VERSION);
    char *v = add(r, "uptime");
    if (v) sm_fmt_uptime(uptime_s(), v, VAL_LEN);
}

static void fill_memory(rows_t *r)
{
    duneos_meminfo_t mi;
    duneos_meminfo(&mi);    /* fails only on a NULL argument */
    add_bytes(r, "free", mi.internal_free, "");
    add_bytes(r, "largest", mi.internal_largest, "");
    add_bytes(r, "low-water", mi.internal_min_free, "");
    if (mi.arena_size) {
        add_bytes(r, "arena free", mi.arena_free, "");
        add_bytes(r, "arena big", mi.arena_largest, "");
    }
    add_bytes(r, "exec free", mi.exec_free, "");
}

static void fill_display(const app_t *a, rows_t *r)
{
    info_row(r, a, "driver", "display");
    info_row(r, a, "width", "width");
    info_row(r, a, "height", "height");
    info_row(r, a, "rotation", "display_rotation");
}

static void fill_storage(const app_t *a, rows_t *r)
{
    char mounts[MOUNTS_MAX][32];
    int n = duneos_vfs_list_mounts(mounts, MOUNTS_MAX);
    for (int i = 0; i < n; i++) {
        if (!sm_mount_visible(mounts[i], &a->caps)) continue;
        uint64_t total = 0, freeb = 0;
        if (duneos_fs_info(mounts[i], &total, &freeb) != 0) {
            addf(r, mounts[i], "no accounting");
            continue;
        }
        add_bytes(r, mounts[i], total > freeb ? total - freeb : 0, " used");
        add_bytes(r, " ", freeb, " free");
    }
}

static void fill_battery(rows_t *r)
{
    battery_info_t b;
    if (read_blob(AMBIENT_BATTERY_PATH, &b, (int)sizeof(b)) != 0) {
        addf(r, "battery", "no reading");
        return;
    }
    addf(r, "level", "%u%%", (unsigned)b.percent);
    addf(r, "voltage", "%u mV", (unsigned)b.voltage_mv);
    addf(r, "status", "%s", b.status == BATTERY_CHARGING ? "charging" :
                            b.status == BATTERY_FULL     ? "full" : "on battery");
}

static void fill_network(const app_t *a, rows_t *r)
{
    ambient_wifi_t w;
    if (read_blob(AMBIENT_WIFI_PATH, &w, (int)sizeof(w)) != 0) {
        addf(r, "Wi-Fi", "not running");
    } else {
        w.ssid[sizeof(w.ssid) - 1] = '\0';
        addf(r, "Wi-Fi", "%s", w.state == AMBIENT_WIFI_UP ? "connected" :
                               w.state == AMBIENT_WIFI_CONNECTING ? "connecting" :
                               "disconnected");
        if (w.state != AMBIENT_WIFI_DOWN) add_long(r, a->cols, "SSID", w.ssid);
        if (w.state == AMBIENT_WIFI_UP)   addf(r, "RSSI", "%d dBm", (int)w.rssi_dbm);
    }
    if (a->known >= 0) addf(r, "known", "%d", a->known);
    if (a->caps.wifi_app) addf(r, "app", "%s", a->wifi_path);
}

static void fill_input(const app_t *a, rows_t *r)
{
    static const struct { uint8_t intent; char name[8]; } k_intents[] = {
        { INPUT_INTENT_PREV,     "up"     },
        { INPUT_INTENT_NEXT,     "down"   },
        { INPUT_INTENT_VALIDATE, "select" },
        { INPUT_INTENT_BACK,     "back"   },
        { INPUT_INTENT_MENU,     "menu"   },
        { INPUT_INTENT_ERASE,    "erase"  },
    };
    const input_topology_t *t = &a->in.topo;
    addf(r, "keyboard", "%s", duneos_input_has_keyboard(t) ? "yes" : "no");
    addf(r, "buttons", "%u", (unsigned)t->n_keys);
    addf(r, "wheels", "%u", (unsigned)t->n_axes);
    for (unsigned i = 0; i < sizeof(k_intents) / sizeof(k_intents[0]); i++) {
        const char *s = duneos_input_intent_label(t, k_intents[i].intent);
        addf(r, k_intents[i].name, "%s", s ? s : "none");
    }
}

static void fill_time(rows_t *r)
{
    struct timeval tv;
    int64_t epoch = gettimeofday(&tv, NULL) == 0 ? (int64_t)tv.tv_sec : 0;
    char *v = add(r, "UTC");
    if (v) sm_fmt_utc(epoch, v, VAL_LEN);
}

static int fill(const app_t *a, int panel, row_t *rows)
{
    rows_t r = { rows, 0 };
    memset(rows, 0, sizeof(row_t) * ROWS_MAX);
    switch (panel) {
    case SM_ABOUT:   fill_about(a, &r);   break;
    case SM_MEMORY:  fill_memory(&r);     break;
    case SM_DISPLAY: fill_display(a, &r); break;
    case SM_STORAGE: fill_storage(a, &r); break;
    case SM_BATTERY: fill_battery(&r);    break;
    case SM_NETWORK: fill_network(a, &r); break;
    case SM_INPUT:   fill_input(a, &r);   break;
    case SM_TIME:    fill_time(&r);       break;
    default:                              break;
    }
    return r.n;
}

static int panel_has_action(const app_t *a, int panel)
{
    return panel == SM_NETWORK && a->caps.wifi_app;
}

/* ----- input preferences ---------------------------------------------------- */

static int input_has_group(const app_t *a, int group)
{
    return group == SM_IN_WHEEL ? a->in.topo.n_axes > 0
                                : duneos_input_has_long_key(&a->in.topo);
}

static int input_editable(const app_t *a)
{
    return input_has_group(a, SM_IN_WHEEL) || input_has_group(a, SM_IN_HOLD);
}

static int input_rows(const app_t *a)
{
    int n = 0;
    for (int g = 0; g < SM_IN_GROUPS; g++)
        if (input_has_group(a, g)) n += sm_in_count(g);
    return n;
}

static void input_row_at(const app_t *a, int idx, int *group, int *choice)
{
    for (int g = 0; g < SM_IN_GROUPS; g++) {
        if (!input_has_group(a, g)) continue;
        if (idx < sm_in_count(g)) { *group = g; *choice = idx; return; }
        idx -= sm_in_count(g);
    }
    *group = SM_IN_WHEEL;
    *choice = 0;
}

static unsigned board_hold_ms(const app_t *a)
{
    for (int i = 0; i < a->board.n_keys && i < INPUT_MAP_MAX_KEYS; i++)
        if (a->board.keys[i].intent_long != INPUT_INTENT_NONE && a->board.keys[i].long_ms > 0)
            return a->board.keys[i].long_ms;
    return 0;
}

static void input_load(app_t *a)
{
    for (int g = 0; g < SM_IN_GROUPS; g++) {
        char v[8] = "";
        if (duneos_pref_get(sm_in_key(g), v, sizeof(v)) != 0) v[0] = '\0';
        a->cur[g] = sm_in_index(g, v);
    }
}

static void input_reapply(app_t *a)
{
    a->in.topo = a->board;
    duneos_input_apply_prefs(&a->in.topo, sm_in_value(SM_IN_WHEEL, a->cur[SM_IN_WHEEL]),
                             sm_in_value(SM_IN_HOLD, a->cur[SM_IN_HOLD]));
}

/* ----- drawing ---------------------------------------------------------------- */

/* Names the board's own controls (INPUT-02). `verb` NULL leaves VALIDATE out. */
static void hint(app_t *a, const char *verb, const char *back)
{
    const char *ok = duneos_input_intent_label(&a->in.topo, INPUT_INTENT_VALIDATE);
    const char *bk = duneos_input_intent_label(&a->in.topo, INPUT_INTENT_BACK);
    char s[48];
    if (verb)
        snprintf(s, sizeof(s), "%s=%s  %s=%s", ok ? ok : "?", verb, bk ? bk : "?", back);
    else
        snprintf(s, sizeof(s), "%s=%s", bk ? bk : "?", back);
    ui_statusbar(a->ui, s);
}

static const char *title_of(const app_t *a)
{
    return a->mode == MODE_LIST ? "Settings" : sm_panel_title(a->panel);
}

static int list_rows(const app_t *a)
{
    return (a->body_h - 2 * ui_theme(a->ui)->pad) / UI_ACTION_MENU_ROW_H;
}

static int panel_rows(const app_t *a)
{
    return (a->body_h - 2 * ui_theme(a->ui)->pad) / a->row_h;
}

static void draw_list(app_t *a)
{
    int vis = list_rows(a);
    a->top = sm_window_top(a->sel, a->top, a->n, vis);
    int n = a->n - a->top;
    if (n > vis) n = vis;
    ui_action_menu_init(&a->menu, 0, a->bar_h, a->sw, a->body_h, NULL,
                        a->items + a->top, n);
    a->menu.sel = a->sel - a->top;
    ui_action_menu_draw(a->ui, &a->menu);

    hint(a, "open", "exit");
}

static void draw_body(app_t *a)
{
    const ui_theme_t *th = ui_theme(a->ui);
    int pad = th->pad;
    gfx_rect(a->g, 0, a->bar_h, a->sw, a->body_h, th->bg);

    int vis = panel_rows(a);
    for (int i = 0; i < vis && a->scroll + i < a->nrows; i++) {
        const row_t *r = &a->rows[a->scroll + i];
        int y  = a->bar_h + pad + i * a->row_h;
        /* An empty key marks the continuation of a long value (add_long). */
        int kw = r->k[0] ? ((int)strlen(r->k) + 1) * CELL : 0;
        ui_label(a->ui, pad, y, kw, r->k, UI_ALIGN_LEFT, th->fg, th->bg);
        ui_label(a->ui, pad + kw, y, a->sw - 2 * pad - kw, r->v,
                 r->k[0] ? UI_ALIGN_RIGHT : UI_ALIGN_LEFT, th->accent, th->bg);
    }
}

/* A panel taller than the screen scrolls with up/down; the hint leaves that
 * out, as the list it came from moved with the same controls. */
static void draw_panel(app_t *a)
{
    draw_body(a);
    hint(a, panel_has_action(a, a->panel) ? "actions"
            : a->panel == SM_INPUT && input_editable(a) ? "edit" : NULL, "back");
}

static void draw_input(app_t *a)
{
    const ui_theme_t *th = ui_theme(a->ui);
    int pad = th->pad;
    gfx_rect(a->g, 0, a->bar_h, a->sw, a->body_h, th->bg);

    int vis = panel_rows(a);
    int cnt = input_rows(a);
    a->itop = sm_window_top(a->isel, a->itop, cnt, vis);
    for (int i = 0; i < vis && a->itop + i < cnt; i++) {
        int idx = a->itop + i, g, c;
        input_row_at(a, idx, &g, &c);
        char line[VAL_LEN];
        sm_in_row(g, c, a->cur[g], board_hold_ms(a), line, sizeof(line));
        int sel = idx == a->isel;
        ui_label(a->ui, pad, a->bar_h + pad + i * a->row_h, a->sw - 2 * pad, line,
                 UI_ALIGN_LEFT, sel ? th->accent_fg : th->fg, sel ? th->accent : th->bg);
    }
    if (a->status[0]) ui_statusbar(a->ui, a->status);
    else              hint(a, "save", "back");
}

static void draw_theme(app_t *a)
{
    const ui_theme_t *th = ui_theme(a->ui);
    int pad = th->pad;
    gfx_rect(a->g, 0, a->bar_h, a->sw, a->body_h, th->bg);

    int vis = panel_rows(a);
    int cnt = sm_theme_count();
    a->ttop = sm_window_top(a->tsel, a->ttop, cnt, vis);
    const char *active = ui_icon_theme();
    for (int i = 0; i < vis && a->ttop + i < cnt; i++) {
        int idx = a->ttop + i;
        char line[VAL_LEN];
        sm_theme_row(idx, active, line, sizeof(line));
        int sel = idx == a->tsel;
        ui_label(a->ui, pad, a->bar_h + pad + i * a->row_h, a->sw - 2 * pad, line,
                 UI_ALIGN_LEFT, sel ? th->accent_fg : th->fg, sel ? th->accent : th->bg);
    }
    if (a->status[0]) ui_statusbar(a->ui, a->status);
    else              hint(a, "save", "back");
}

static void draw_menu(app_t *a)
{
    ui_action_menu_draw(a->ui, &a->menu);
    hint(a, "ok", "cancel");
}

static void draw_all(app_t *a)
{
    ui_clear(a->ui);
    ui_statusbar_top(a->ui, title_of(a));
    if (a->mode == MODE_LIST) {
        draw_list(a);
    } else if (a->mode == MODE_PANEL) {
        draw_panel(a);
    } else if (a->mode == MODE_THEME) {
        draw_theme(a);
    } else if (a->mode == MODE_INPUT) {
        draw_input(a);
    } else {
        if (a->back_mode == MODE_PANEL) draw_body(a);
        draw_menu(a);
    }
    ui_flush(a->ui);
}

/* ----- navigation --------------------------------------------------------------- */

static void release(app_t *a)
{
    ui_destroy(a->ui);
    duneos_input_close(&a->in);
    gfx_close(a->g);
}

/* A parent relaunched by the ADR 031 watch comes back with restart: always,
 * and the watch is depth-1: once Settings has handed off to wifi, the launcher
 * that opened Settings is no longer armed to come back. A plain exit would then
 * restart Settings forever, so hand off to the launcher instead. */
static int relaunched_by_watch(void)
{
    duneos_slot_info_t slots[8];
    int n = duneos_supervisor_list_slots(slots, 8);
    for (int i = 0; i < n; i++)
        if (slots[i].active && strcmp(slots[i].name, APP_NAME) == 0)
            return slots[i].restart_policy == DUNEOS_RESTART_ALWAYS;
    return 0;
}

static void leave(app_t *a) __attribute__((noreturn));
static void leave(app_t *a)
{
    char home[PATH_LEN];
    int chain = relaunched_by_watch() && find_app("launcher", home, PATH_LEN) == 0;
    release(a);
    if (chain) duneos_supervisor_chain(home);
    duneos_exit(0);
}

static void open_wifi(app_t *a) __attribute__((noreturn));
static void open_wifi(app_t *a)
{
    release(a);
    duneos_supervisor_chain(a->wifi_path);
    duneos_exit(0);
}

static void open_menu(app_t *a, int id, const char *title, const char *label)
{
    a->acts[0] = (ui_action_t){ id, label };
    int pad = ui_theme(a->ui)->pad;
    int h = 2 * UI_ACTION_MENU_ROW_H + 2 * pad;
    int w = a->sw / 2;
    ui_action_menu_init(&a->menu, (a->sw - w) / 2, a->bar_h + (a->body_h - h) / 2,
                        w, h, title, a->acts, 1);
    a->back_mode = a->mode;
    a->mode = MODE_MENU;
    draw_all(a);
}

static void open_panel(app_t *a, int panel)
{
    a->panel = panel;
    if (panel == SM_RESTART) {
        open_menu(a, ACT_RESTART, "Restart?", "Restart now");
        return;
    }
    if (panel == SM_THEME) {
        int cur = sm_theme_index(ui_icon_theme());
        a->tsel = cur < 0 ? 0 : cur;
        a->status[0] = '\0';
        a->mode = MODE_THEME;
        draw_all(a);
        return;
    }
    a->scroll = 0;
    if (panel == SM_NETWORK) a->known = known_count();
    a->nrows  = fill(a, panel, a->rows);
    a->mode   = MODE_PANEL;
    draw_all(a);
}

static int is_move(const duneos_intent_t *it, int *step)
{
    switch (it->kind) {
    case INPUT_INTENT_PREV:
    case INPUT_INTENT_ALT_PREV: *step = -1; return 1;
    case INPUT_INTENT_NEXT:
    case INPUT_INTENT_ALT_NEXT: *step = +1; return 1;
    default:                    return 0;
    }
}

/* Moves are handled here, not by the menu: it holds only the visible window,
 * so its own clamp would stop at the window's edge. */
static void list_intent(app_t *a, const duneos_intent_t *it)
{
    int step;
    if (is_move(it, &step)) {
        int to = a->sel + step;
        if (to < 0 || to >= a->n) return;
        a->sel = to;
        draw_list(a);
        ui_flush(a->ui);
        return;
    }
    int r = ui_action_menu_intent(&a->menu, it);
    if (r == UI_ACTION_MENU_CANCEL) leave(a);
    if (r >= 0) open_panel(a, r);
}

static void panel_intent(app_t *a, const duneos_intent_t *it)
{
    int step;
    if (it->kind == INPUT_INTENT_BACK) {
        a->mode = MODE_LIST;
        draw_all(a);
    } else if (it->kind == INPUT_INTENT_VALIDATE && a->panel == SM_INPUT &&
               input_editable(a)) {
        input_load(a);
        a->isel = 0;
        a->itop = 0;
        a->status[0] = '\0';
        a->mode = MODE_INPUT;
        draw_all(a);
    } else if ((it->kind == INPUT_INTENT_VALIDATE || it->kind == INPUT_INTENT_MENU) &&
               panel_has_action(a, a->panel)) {
        open_menu(a, ACT_OPEN_WIFI, "Actions", "Open Wi-Fi");
    } else if (is_move(it, &step)) {
        int to = a->scroll + step;
        if (to < 0 || to + panel_rows(a) > a->nrows) return;
        a->scroll = to;
        draw_body(a);
        ui_flush(a->ui);
    }
}

static void theme_intent(app_t *a, const duneos_intent_t *it)
{
    int step;
    if (it->kind == INPUT_INTENT_BACK) {
        a->mode = MODE_LIST;
        draw_all(a);
    } else if (it->kind == INPUT_INTENT_VALIDATE) {
        const ui_theme_def_t *def = ui_theme_def_at(a->tsel);
        int rc = ui_theme_save(def->name);
        sm_save_status(rc, a->status, STATUS_LEN);
        if (rc == 0) {
            ui_theme_t t = ui_theme_from_def(def);
            ui_set_theme(a->ui, &t);
        }
        draw_all(a);
    } else if (is_move(it, &step)) {
        int to = a->tsel + step;
        if (to < 0 || to >= sm_theme_count()) return;
        a->tsel = to;
        a->status[0] = '\0';
        draw_theme(a);
        ui_flush(a->ui);
    }
}

static void input_intent(app_t *a, const duneos_intent_t *it)
{
    int step;
    if (it->kind == INPUT_INTENT_BACK) {
        a->mode = MODE_PANEL;
        draw_all(a);
    } else if (it->kind == INPUT_INTENT_VALIDATE) {
        int g, c;
        input_row_at(a, a->isel, &g, &c);
        int rc = duneos_pref_set(sm_in_key(g), sm_in_value(g, c));
        sm_save_status(rc, a->status, STATUS_LEN);
        if (rc == 0) {
            a->cur[g] = c;
            input_reapply(a);
        }
        draw_all(a);
    } else if (is_move(it, &step)) {
        int to = a->isel + step;
        if (to < 0 || to >= input_rows(a)) return;
        a->isel = to;
        a->status[0] = '\0';
        draw_input(a);
        ui_flush(a->ui);
    }
}

static void menu_intent(app_t *a, const duneos_intent_t *it)
{
    int r = ui_action_menu_intent(&a->menu, it);
    if (r == ACT_RESTART) {
        release(a);
        duneos_sys_restart();
        duneos_exit(0);
    }
    if (r == ACT_OPEN_WIFI) open_wifi(a);
    if (r == UI_ACTION_MENU_CANCEL) {
        a->mode = a->back_mode;
        draw_all(a);
    }
}

/* Storage is left out: duneos_fs_info on the T-Embed's shared SPI2 is slow, so
 * it is read once when the panel opens. */
static void refresh(app_t *a)
{
    if (a->mode != MODE_PANEL || a->panel == SM_STORAGE) return;
    row_t now[ROWS_MAX];
    int n = fill(a, a->panel, now);
    if (n == a->nrows && memcmp(now, a->rows, sizeof(now)) == 0) return;
    memcpy(a->rows, now, sizeof(now));
    a->nrows = n;
    if (a->scroll + panel_rows(a) > n)
        a->scroll = n > panel_rows(a) ? n - panel_rows(a) : 0;
    draw_body(a);
    ui_flush(a->ui);
}

/* ----- main ----------------------------------------------------------------------- */

/* The state lives in the heap pool, which heap_size reserves anyway, rather
 * than adding ~2 KiB to the stack dbt sizes on top of it. */
void app_main(void)
{
    app_t *a = calloc(1, sizeof(*a));
    if (!a) duneos_exit(12);

    a->g = gfx_open_mode(GFX_MODE_STREAM);
    if (!a->g) duneos_exit(10);
    if (duneos_input_open(&a->in) != 0) { gfx_close(a->g); duneos_exit(11); }
    if (duneos_input_board_topology(&a->in, &a->board) != 0) a->board = a->in.topo;
    a->ui = ui_create(a->g);
    if (!a->ui) { duneos_input_close(&a->in); gfx_close(a->g); duneos_exit(10); }

    int pad = ui_theme(a->ui)->pad;
    ui_size(a->ui, &a->sw, &a->sh);
    a->bar_h  = CELL + 2 * pad;
    a->body_h = a->sh - 2 * a->bar_h;
    a->row_h  = CELL + pad;
    a->cols   = (a->sw - 2 * pad) / CELL;
    if (a->cols > VAL_LEN - 1) a->cols = VAL_LEN - 1;

    read_info(a);
    read_caps(a);
    a->n = sm_visible_panels(&a->caps, a->ids);
    for (int i = 0; i < a->n; i++)
        a->items[i] = (ui_action_t){ a->ids[i], sm_panel_title(a->ids[i]) };

    a->mode = MODE_LIST;
    draw_all(a);

    for (;;) {
        int ifd = duneos_input_fd(&a->in);
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(ifd, &rf);
        struct timeval tv = { 0, TICK_US };
        if (select(ifd + 1, &rf, NULL, NULL, &tv) <= 0) {
            refresh(a);
            ui_statusbar_top_poll(a->ui, title_of(a));
            continue;
        }

        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int n = duneos_input_read(&a->in, it, INPUT_INTENT_BATCH_MAX);
        if (n <= 0) {
            ui_statusbar_top_poll(a->ui, title_of(a));
            continue;
        }
        for (int i = 0; i < n; i++) {
            if (a->mode == MODE_LIST)       list_intent(a, &it[i]);
            else if (a->mode == MODE_PANEL) panel_intent(a, &it[i]);
            else if (a->mode == MODE_THEME) theme_intent(a, &it[i]);
            else if (a->mode == MODE_INPUT) input_intent(a, &it[i]);
            else                           menu_intent(a, &it[i]);
        }
    }
}
