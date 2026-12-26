/*
 * settings — what the running board reports about itself (SETTINGS-01). Every
 * panel is fed by a runtime source, never by a compiled-in board fact, so one
 * .dap serves every board (ADR 024). What it does rather than shows: hand off
 * to wifi.dap (ADR 031), restart, save the system theme (SETTINGS-02) and the
 * backlight brightness (SETTINGS-04), eject, remount or format the SD card
 * through /dev/sdctl (SETTINGS-05, ADR 055), and deep-sleep the board through
 * /dev/power (ADR 067).
 *
 * The panel list reuses ui_action_menu, which does not scroll, so the app
 * passes it a window over the items (sm_window_top) instead.
 */

#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/select.h>
#include <sys/time.h>

#include "duneos/backlight.h"
#include "duneos/board.h"
#include "duneos/gfx.h"
#include "duneos/ui.h"
#include "duneos/ui_step.h"
#include "duneos/dlog.h"
#include "duneos/input.h"
#include "duneos/ui_action_menu.h"
#include "duneos/ui_text_entry.h"
#include "duneos/ui_themes.h"
#include "duneos/ui_wallpaper.h"
#include "duneos/ambient.h"
#include "duneos/battery_ioctl.h"
#include "duneos/wpa_conf.h"
#include "duneos/net_exclusive.h"
#include "duneos/meminfo.h"
#include "duneos/pm_ioctl.h"
#include "duneos/sd_ioctl.h"
#include "duneos/libdune.h"

#include "settings_menu.h"
#include "settings_model.h"

extern int duneos_fs_info(const char *path, uint64_t *total, uint64_t *freeb);

#define APP_NAME     "settings"

#define CELL         8          /* glyph cell, px */
#define TICK_US      250000
#define ROWS_MAX     16
#define KEY_LEN      12
#define VAL_LEN      34
#define PATH_LEN     40
#define INFO_CAP     768        /* board.info stays under this (test_board_info) */
#define MOUNTS_MAX   8

#define BOARD_INFO   "/board.info"
#define SDCTL_PATH   "/dev/sdctl"
#define POWER_PATH   "/dev/power"
#define STATUS_LEN   72
#define TITLE_LEN    40

enum { MODE_LIST, MODE_PANEL, MODE_MENU, MODE_THEME, MODE_WALL, MODE_BRIGHTNESS, MODE_INPUT,
       MODE_LEDRING, MODE_TEXT };
enum { ACT_OPEN_WIFI, ACT_RESTART, ACT_SLEEP, ACT_SLEEP_FORCE, ACT_SD_EJECT, ACT_SD_REMOUNT, ACT_SD_FORMAT,
       ACT_SD_FORMAT_GO, ACT_AP_SSID, ACT_AP_PSK, ACT_AP_TOGGLE,
       ACT_AP_CONFIRM };
enum { TEXT_AP_SSID, TEXT_AP_PSK };

#define AP_TEXT_CAP  (SM_AP_PSK_MAX + 1)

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
    int            tcnt;        /* themes in /share/themes.bin, read when the panel opens */
    int            isel, itop;  /* Input panel cursor and window */
    int            cur[SM_IN_GROUPS];   /* stored choice of each input pref */
    input_topology_t board;     /* the board's own, before the input prefs */
    int            lsel;        /* LED ring panel cursor */
    led_ring_cfg_t lr;          /* its settings, read from the prefs when the panel opens */
    int            wsel, wtop;  /* Wallpaper panel cursor and window */
    int            nwall;
    char         (*wall)[SM_WALL_NAME_MAX]; /* heap, only while the panel is open */
    int            bfd;         /* the brightness attribute while its panel is open, else -1 */
    uint32_t       bentry, bcur;
    char           status[STATUS_LEN];
    row_t          rows[ROWS_MAX];
    int            nrows;

    sdctl_info_t   sd;          /* read on panel entry and after each action */
    char           sd_status[STATUS_LEN];
    char           fmt_title[TITLE_LEN];

    ui_action_t      acts[4];
    ui_action_menu_t menu;

    sm_ap_view_t     ap;        /* the access-point row, read with the Network panel */
    int              text_kind; /* what the text entry in MODE_TEXT edits */
    ui_text_entry_t  te;
    char             te_buf[AP_TEXT_CAP];
    char             te_render[AP_TEXT_CAP];
    sm_apf_t         apf;                          /* the access point's name and passphrase entries */
    uint32_t         ap_started_s;                 /* uptime of the start still being waited on */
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
    a->caps.battery      = exists(BATTERY_SYS_DIR "capacity");
    a->caps.wifi_state   = exists(AMBIENT_WIFI_PATH);
    a->caps.sd_available = duneos_vfs_sd_available();
    a->caps.sdctl        = exists(SDCTL_PATH);
#ifdef DUNEOS_LEDRING_DEV
    a->caps.led_ring     = true;
#endif
    a->caps.wifi_app     = find_app("wifi", a->wifi_path, PATH_LEN) == 0;
    int fd = backlight_open();
    if (fd >= 0) {
        a->caps.backlight_dimmable = backlight_dimmable(fd) > 0;
        close(fd);
    }
    sm_caps_facts(a->info, &a->caps);

    pm_status_t *pm = malloc(sizeof(*pm));
    int pfd = pm ? open(POWER_PATH, O_RDWR) : -1;
    if (pfd >= 0) {
        a->caps.can_sleep = ioctl(pfd, PM_GET_STATUS, pm) == 0 && pm->wake_pin >= 0;
        close(pfd);
    }
    free(pm);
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

/* The saved networks of wpa_supplicant.conf (the board's copy until there is a data one). The
 * list is 2 KiB: taken from the heap pool for the call rather than added to the stack. */
static int known_count(void)
{
    wpa_conf_t *c = malloc(sizeof(*c));
    if (!c) return -1;
    char path[64];
    int n = 0;
    wpa_conf_err_t err;
    if (duneos_conf_find("wpa_supplicant", "wpa_supplicant.conf",
                         "/etc/wpa_supplicant/wpa_supplicant.conf", path, sizeof(path)) == 0 &&
        wpa_conf_load(path, c, &err) == 0)
        n = wpa_conf_count(c);
    free(c);
    return n;
}

/* ----- the access point ------------------------------------------------------ */

static int read_text(const char *path, char *buf, int cap)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    int n = (int)read(fd, buf, (size_t)cap - 1);
    close(fd);
    if (n < 0) return -1;
    buf[n] = '\0';
    return n;
}

static bool ap_alive(void)
{
    return duneos_app_running("hostapd");
}

static void ap_reload(app_t *a, bool probe_installed)
{
    char path[PATH_LEN];
    bool installed = probe_installed ? find_app("hostapd", path, PATH_LEN) == 0 : a->ap.installed;
    char buf[320];
    sm_ap_parse(read_text(SM_AP_STATE_PATH, buf, sizeof(buf)) >= 0 ? buf : NULL, installed,
                ap_alive(), &a->ap);
}

static int ap_send(const char *verb)
{
    return duneos_send("hostapd", verb, strlen(verb) + 1);
}

/* Writes hostapd.conf with the new SSID and passphrase, then tells a running hostapd to
 * reload. The file and the passphrase are held in the heap pool only for the call, and
 * wiped. */
static int ap_save(app_t *a, const char *ssid, const char *psk)
{
    if (sm_ap_check_ssid(ssid) != 0 || sm_ap_check_psk(psk) != 0) return -EINVAL;
    char *old = malloc(SM_AP_CONF_CAP);
    char *out = malloc(SM_AP_CONF_CAP);
    int rc = -ENOMEM;
    if (old && out) {
        bool have = read_text(SM_AP_CONF_PATH, old, SM_AP_CONF_CAP) >= 0;
        int n = sm_ap_conf_rewrite(have ? old : NULL, ssid, psk, out, SM_AP_CONF_CAP);
        rc = n;
        if (n > 0) {
            mkdir("/data", 0755);
            mkdir(SM_AP_CONF_DIR, 0755);
            int fd = open(SM_AP_CONF_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0600);
            rc = fd < 0 ? -errno : 0;
            if (fd >= 0) {
                if (write(fd, out, (size_t)n) != n) rc = -EIO;
                close(fd);
            }
        }
    }
    volatile char *w;
    if (old) {
        for (w = old; w < old + SM_AP_CONF_CAP; w++) *w = 0;
        free(old);
    }
    if (out) {
        for (w = out; w < out + SM_AP_CONF_CAP; w++) *w = 0;
        free(out);
    }
    if (rc == 0) {
        ap_reload(a, false);
        if (a->ap.running) ap_send("RELOAD");
    }
    return rc;
}

static void wipe(void *p, size_t n);
static void open_text(app_t *a, int kind, const char *prefill);

static void netx_status(const char *msg, void *ctx)
{
    app_t *a = ctx;
    snprintf(a->status, STATUS_LEN, "%s", msg);
    ui_statusbar(a->ui, a->status);
    ui_flush(a->ui);
}

static bool ap_name_saved(void)
{
    char *data = malloc(SM_AP_CONF_CAP);
    char *etc  = malloc(SM_AP_CONF_CAP);
    bool saved = false;
    if (data && etc) {
        bool d = read_text(SM_AP_CONF_PATH, data, SM_AP_CONF_CAP) >= 0;
        bool e = read_text(SM_AP_CONF_ETC_PATH, etc, SM_AP_CONF_CAP) >= 0;
        saved = sm_ap_has_name(d ? data : NULL, e ? etc : NULL);
    }
    if (data) { wipe(data, SM_AP_CONF_CAP); free(data); }
    if (etc)  { wipe(etc, SM_AP_CONF_CAP);  free(etc); }
    return saved;
}

static void ap_start(app_t *a)
{
    netx_ops_t ops;
    netx_sys_ops(&ops, netx_status, a);
    int rc = netx_start(&ops, NETX_ACCESS_POINT);
    if (rc == 0) {
        a->ap_started_s = uptime_s() ? uptime_s() : 1;
        snprintf(a->status, STATUS_LEN, "Access point starting");
    } else if (rc != -ETIMEDOUT) {
        snprintf(a->status, STATUS_LEN, "Cannot start hostapd");
    }
}

static void open_menu(app_t *a, int id, const char *title, const char *label);

/* Asks first when starting would stop the station: the person may be on that link.
 * True when the confirmation opened (it draws itself). */
static bool ap_start_or_confirm(app_t *a)
{
    netx_ops_t ops;
    netx_sys_ops(&ops, netx_status, a);
    if (netx_would_stop(&ops, NETX_ACCESS_POINT)) {
        open_menu(a, ACT_AP_CONFIRM, "Stops Wi-Fi", "Turn on the AP");
        return true;
    }
    ap_start(a);
    return false;
}

/* True when it opened the name entry instead: the caller must not draw the panel over it. */
static bool ap_toggle(app_t *a)
{
    ap_reload(a, false);
    a->status[0] = '\0';
    switch (sm_ap_toggle_named(&a->ap, ap_name_saved())) {
    case SM_AP_ASK_NAME:
        sm_apf_begin(&a->apf, SM_APF_SSID, true);
        open_text(a, TEXT_AP_SSID, NULL);
        return true;
    case SM_AP_START:
        return ap_start_or_confirm(a);
    case SM_AP_ENABLE:
        snprintf(a->status, STATUS_LEN, "%s",
                 ap_send("ENABLE") == 0 ? "Access point on" : "hostapd not reachable");
        break;
    default: {
        int sent = ap_send("DISABLE");
        netx_ops_t ops;
        netx_sys_ops(&ops, netx_status, a);
        int stopped = netx_release_access_point(&ops);
        snprintf(a->status, STATUS_LEN, "%s",
                 stopped != 0 ? "hostapd did not stop"
                 : sent == 0  ? "Access point off" : "hostapd not reachable");
        break;
    }
    }
    return false;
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
    info_row(r, a, "kernel", "version");
    addf(r, "ABI", "%u", (unsigned)__duneos_api_ptr->version);
    addf(r, "Settings", "%s", SM_APP_VERSION);
    char *v = add(r, "uptime");
    if (v) sm_fmt_uptime(uptime_s(), v, VAL_LEN);
}

static void fill_memory(const app_t *a, rows_t *r)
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
    char *v = add(r, "PSRAM");
    if (v) sm_fmt_psram(a->info, v, VAL_LEN);
}

static void fill_display(const app_t *a, rows_t *r)
{
    info_row(r, a, "driver", "display");
    info_row(r, a, "width", "width");
    info_row(r, a, "height", "height");
    info_row(r, a, "rotation", "display_rotation");
    addf(r, "backlight", "%s", sm_fact_word(sm_fact_get(a->info, "backlight")));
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
    if (sm_sd_state(&a->caps) == SM_SD_NO_CARD) addf(r, "/sd", "no card");
}

static void sd_reload(app_t *a)
{
    memset(&a->sd, 0, sizeof(a->sd));
    int fd = open(SDCTL_PATH, O_RDWR);
    if (fd < 0) return;
    if (ioctl(fd, SDCTL_GET_INFO, &a->sd) != 0) memset(&a->sd, 0, sizeof(a->sd));
    close(fd);
}

/* A failure from the last action leads the panel, split at the row width. */
static void fill_sdcard(const app_t *a, rows_t *r)
{
    int len = (int)strlen(a->sd_status);
    for (int off = 0; off < len; off += a->cols)
        addf(r, "", "%.*s", a->cols, a->sd_status + off);

    const sdctl_info_t *i = &a->sd;
    addf(r, "State", "%s", sm_sd_state_text(i->state));
    if (i->state == SDCTL_STATE_MOUNTED) {
        char name[SDCTL_NAME_MAX];
        memcpy(name, i->card_name, sizeof(name));
        name[sizeof(name) - 1] = '\0';
        addf(r, "Card", "%s", name[0] ? name : "?");
        add_bytes(r, "Size", i->card_bytes, "");
        if (i->fs_total) add_bytes(r, "Free", i->fs_free, "");
        addf(r, "Type", "%s", sm_fat_text(i->fat_type));
        addf(r, "Label", "%s", i->label[0] ? i->label : "none");
    } else if (i->state == SDCTL_STATE_UNMOUNTABLE && i->card_bytes) {
        add_bytes(r, "Size", i->card_bytes, "");
    }
    addf(r, "Open files", "%u", (unsigned)i->open_handles);
    addf(r, "USB", "%s", sm_sd_usb_text(i->usb));
}

static void fill_battery(const app_t *a, rows_t *r)
{
    battery_info_t b;
    if (sm_battery_service_off(&a->caps)) {
        addf(r, "status", "service off");
        return;
    }
    if (battery_sys_read(&b) != 0) {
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
        addf(r, "Wi-Fi", "service off");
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
    char *v = add(r, "AP");
    if (v) sm_ap_row(&a->ap, v, VAL_LEN);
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
    case SM_MEMORY:  fill_memory(a, &r);  break;
    case SM_DISPLAY: fill_display(a, &r); break;
    case SM_STORAGE: fill_storage(a, &r); break;
    case SM_SDCARD:  fill_sdcard(a, &r);  break;
    case SM_BATTERY: fill_battery(a, &r); break;
    case SM_NETWORK: fill_network(a, &r); break;
    case SM_INPUT:   fill_input(a, &r);   break;
    case SM_TIME:    fill_time(&r);       break;
    default:                              break;
    }
    return r.n;
}

static int panel_has_action(const app_t *a, int panel)
{
    return (panel == SM_NETWORK && (a->caps.wifi_app || a->ap.installed)) || panel == SM_SDCARD;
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

/* ----- LED ring ---------------------------------------------------------------- */

#ifdef DUNEOS_LEDRING_DEV
static void lr_load(app_t *a)
{
    led_ring_cfg_load(&a->lr);
}

/* The kernel holds every theme's palette: this app names the theme and links no colour engine. */
static void lr_apply(app_t *a)
{
    (void)led_ring_apply(DUNEOS_LEDRING_DEV, &a->lr, led_ring_theme_index());
}
#else
static void lr_load(app_t *a) { (void)a; }
static void lr_apply(app_t *a) { (void)a; }
#endif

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
    if (a->status[0]) {
        ui_statusbar(a->ui, a->status);
        return;
    }
    hint(a, panel_has_action(a, a->panel) ? "actions"
            : a->panel == SM_INPUT && input_editable(a) ? "edit" : NULL, "back");
}

/* The pick lists (input, theme, wallpaper, brightness) share one frame: cleared body, rows, foot. */
static __attribute__((noinline)) void pick_clear(app_t *a)
{
    gfx_rect(a->g, 0, a->bar_h, a->sw, a->body_h, ui_theme(a->ui)->bg);
}

static __attribute__((noinline)) void pick_row(app_t *a, int i, const char *line, int sel)
{
    const ui_theme_t *th = ui_theme(a->ui);
    ui_label(a->ui, th->pad, a->bar_h + th->pad + i * a->row_h, a->sw - 2 * th->pad, line,
             UI_ALIGN_LEFT, sel ? th->accent_fg : th->fg, sel ? th->accent : th->bg);
}

static __attribute__((noinline)) void pick_foot(app_t *a)
{
    if (a->status[0]) ui_statusbar(a->ui, a->status);
    else              hint(a, "save", "back");
}

static void draw_input(app_t *a)
{
    pick_clear(a);
    int vis = panel_rows(a);
    int cnt = input_rows(a);
    a->itop = sm_window_top(a->isel, a->itop, cnt, vis);
    for (int i = 0; i < vis && a->itop + i < cnt; i++) {
        int idx = a->itop + i, g, c;
        input_row_at(a, idx, &g, &c);
        char line[VAL_LEN];
        sm_in_row(g, c, a->cur[g], board_hold_ms(a), line, sizeof(line));
        int sel = idx == a->isel;
        pick_row(a, i, line, sel);
    }
    pick_foot(a);
}

static void draw_theme(app_t *a)
{
    pick_clear(a);
    int vis = panel_rows(a);
    int cnt = a->tcnt;
    a->ttop = sm_window_top(a->tsel, a->ttop, cnt, vis);
    const char *active = ui_icon_theme();
    for (int i = 0; i < vis && a->ttop + i < cnt; i++) {
        int idx = a->ttop + i;
        char line[VAL_LEN];
        sm_theme_row(idx, active, line, sizeof(line));
        int sel = idx == a->tsel;
        pick_row(a, i, line, sel);
    }
    pick_foot(a);
}

static void draw_wall(app_t *a)
{
    pick_clear(a);
    char none[1][SM_WALL_NAME_MAX];
    char (*rows)[SM_WALL_NAME_MAX] = a->wall;
    if (!rows) { sm_wall_init(none); rows = none; }

    int vis = panel_rows(a);
    a->wtop = sm_window_top(a->wsel, a->wtop, a->nwall, vis);
    const char *active = ui_wallpaper_name();
    for (int i = 0; i < vis && a->wtop + i < a->nwall; i++) {
        int idx = a->wtop + i;
        char line[SM_WALL_NAME_MAX + 2];
        sm_wall_row(rows, idx, active, line, sizeof(line));
        int sel = idx == a->wsel;
        pick_row(a, i, line, sel);
    }
    pick_foot(a);
}

static void draw_brightness(app_t *a)
{
    pick_clear(a);
    char line[VAL_LEN];
    sm_brightness_row(a->bcur, line, sizeof(line));
    pick_row(a, 0, line, 1);
    pick_foot(a);
}

#ifdef DUNEOS_LEDRING_DEV
static void draw_ledring(app_t *a)
{
    const ui_theme_t *th = ui_theme(a->ui);
    int pad = th->pad;
    gfx_rect(a->g, 0, a->bar_h, a->sw, a->body_h, th->bg);

    int ids[SM_LR_ROWS];
    int cnt = sm_lr_rows(&a->lr, ids);
    for (int i = 0; i < cnt && i < panel_rows(a); i++) {
        char line[VAL_LEN];
        sm_lr_row(ids[i], &a->lr, line, sizeof(line));
        int sel = i == a->lsel;
        ui_label(a->ui, pad, a->bar_h + pad + i * a->row_h, a->sw - 2 * pad, line,
                 UI_ALIGN_LEFT, sel ? th->accent_fg : th->fg, sel ? th->accent : th->bg);
    }
    if (a->status[0]) ui_statusbar(a->ui, a->status);
    else              hint(a, "change", "back");
}

#else
static void draw_ledring(app_t *a) { (void)a; }
#endif

static void draw_menu(app_t *a)
{
    ui_action_menu_draw(a->ui, &a->menu);
    hint(a, "ok", "cancel");
}

static void draw_text(app_t *a);

static void draw_screen(gfx_ctx_t *g, void *user)
{
    (void)g;
    app_t *a = user;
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
    } else if (a->mode == MODE_LEDRING) {
        draw_ledring(a);
    } else if (a->mode == MODE_WALL) {
        draw_wall(a);
    } else if (a->mode == MODE_BRIGHTNESS) {
        draw_brightness(a);
    } else if (a->mode == MODE_TEXT) {
        draw_text(a);
    } else {
        if (a->back_mode == MODE_PANEL) draw_body(a);
        draw_menu(a);
    }
}

static void draw_all(app_t *a)
{
    gfx_frame(a->g, draw_screen, a);
}

/* ----- navigation --------------------------------------------------------------- */

static void wall_free(app_t *a)
{
    free(a->wall);
    a->wall = NULL;
}

static void release(app_t *a)
{
    wall_free(a);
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
    duneos_slot_info_t me;
    if (duneos_app_slot(APP_NAME, &me) != 0) return 0;
    return me.restart_policy == DUNEOS_RESTART_ALWAYS;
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

static void show_menu(app_t *a, int w, const char *title, int n)
{
    int pad = ui_theme(a->ui)->pad;
    int h = (n + 1) * UI_ACTION_MENU_ROW_H + 2 * pad;
    ui_action_menu_init(&a->menu, (a->sw - w) / 2, a->bar_h + (a->body_h - h) / 2,
                        w, h, title, a->acts, n);
    if (a->mode != MODE_MENU) a->back_mode = a->mode;
    a->mode = MODE_MENU;
    draw_all(a);
}

static void open_menu(app_t *a, int id, const char *title, const char *label)
{
    a->acts[0] = (ui_action_t){ id, label };
    show_menu(a, a->sw / 2, title, 1);
}

static void open_net_menu(app_t *a)
{
    int n = 0;
    if (a->caps.wifi_app) a->acts[n++] = (ui_action_t){ ACT_OPEN_WIFI, "Open Wi-Fi" };
    if (a->ap.installed) {
        a->acts[n++] = (ui_action_t){ ACT_AP_SSID, "AP: SSID" };
        a->acts[n++] = (ui_action_t){ ACT_AP_PSK, "AP: passphrase" };
        a->acts[n++] = (ui_action_t){ ACT_AP_TOGGLE,
                                      a->ap.enabled ? "AP: turn off" : "AP: turn on" };
    }
    show_menu(a, a->sw * 3 / 4, "Network", n);
}

static void open_sd_menu(app_t *a)
{
    static const int k_ids[] = { ACT_SD_EJECT, ACT_SD_FORMAT, ACT_SD_REMOUNT };
    int actions[2];
    int n = sm_sd_actions(a->sd.state, actions);
    for (int i = 0; i < n; i++)
        a->acts[i] = (ui_action_t){ k_ids[actions[i]], sm_sd_action_label(actions[i]) };
    show_menu(a, a->sw / 2, "SD card", n);
}

/* The confirmation spans the screen: its title carries the size and the warning. */
static void open_format_menu(app_t *a)
{
    sm_sd_format_title(a->sd.card_bytes, a->fmt_title, TITLE_LEN);
    a->acts[0] = (ui_action_t){ ACT_SD_FORMAT_GO, "Format now" };
    show_menu(a, a->sw, a->fmt_title, 1);
}

static void open_panel(app_t *a, int panel)
{
    a->panel = panel;
    if (panel == SM_RESTART) {
        open_menu(a, ACT_RESTART, "Restart?", "Restart now");
        return;
    }
    if (panel == SM_SLEEP) {
        open_menu(a, ACT_SLEEP, "Sleep?", "Sleep now");
        return;
    }
    if (panel == SM_THEME) {
        a->tcnt = ui_theme_count();
        int cur = sm_theme_index(ui_icon_theme());
        a->tsel = cur < 0 ? 0 : cur;
        a->status[0] = '\0';
        a->mode = MODE_THEME;
        draw_all(a);
        return;
    }
    if (panel == SM_LEDRING) {
        lr_load(a);
        a->lsel = 0;
        a->status[0] = '\0';
        lr_apply(a);
        a->mode = MODE_LEDRING;
        draw_all(a);
        return;
    }
    if (panel == SM_WALLPAPER) {
        wall_free(a);
        a->wall = malloc(sizeof(char[SM_WALL_MAX][SM_WALL_NAME_MAX]));
        a->nwall = 1;
        DIR *d = a->wall ? opendir(UI_WALLPAPER_DIR) : NULL;
        if (a->wall) a->nwall = sm_wall_init(a->wall);
        struct dirent *e;
        while (d && (e = readdir(d)))
            a->nwall = sm_wall_add(a->wall, a->nwall, e->d_name);
        if (d) closedir(d);
        a->wsel = 0;
        for (int i = 1; i < a->nwall; i++)
            if (strcmp(a->wall[i], ui_wallpaper_name()) == 0) a->wsel = i;
        a->wtop = 0;
        a->status[0] = '\0';
        a->mode = MODE_WALL;
        draw_all(a);
        return;
    }
    if (panel == SM_BRIGHTNESS) {
        a->bfd = backlight_open();
        uint32_t level = BACKLIGHT_PREF_MAX;
        if (a->bfd < 0 || backlight_get(a->bfd, &level) != 0) {
            if (a->bfd >= 0) close(a->bfd);
            a->bfd = -1;
            return;
        }
        a->bentry = level;
        a->bcur   = sm_brightness_snap(level);
        a->status[0] = '\0';
        a->mode = MODE_BRIGHTNESS;
        draw_all(a);
        return;
    }
    a->scroll = 0;
    if (panel == SM_NETWORK) {
        a->known = known_count();
        a->status[0] = '\0';
        ap_reload(a, true);
    }
    if (panel == SM_SDCARD) {
        a->sd_status[0] = '\0';
        sd_reload(a);
    }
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
        int to = ui_step(a->sel, step, a->n);
        if (to == a->sel) return;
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
        if (a->panel == SM_SDCARD) open_sd_menu(a);
        else                       open_net_menu(a);
    } else if (is_move(it, &step)) {
        int to = ui_step(a->scroll, step, a->nrows - panel_rows(a) + 1);
        if (to == a->scroll) return;
        a->scroll = to;
        draw_body(a);
        ui_flush(a->ui);
    }
}

static void sd_show(app_t *a)
{
    a->scroll = 0;
    a->nrows  = fill(a, SM_SDCARD, a->rows);
    a->mode   = MODE_PANEL;
    draw_all(a);
}

static void sd_run(app_t *a, int cmd, const char *name)
{
    if (cmd == SDCTL_FORMAT) {
        snprintf(a->sd_status, STATUS_LEN, "Formatting...");
        sd_show(a);
    }
    int fd  = open(SDCTL_PATH, O_RDWR);
    int rc  = fd < 0 ? -1 : ioctl(fd, cmd, 0);
    int err = errno;
    if (fd >= 0) close(fd);

    sd_reload(a);
    a->sd_status[0] = '\0';
    if (rc != 0)
        sm_sd_fail_msg(name, err, strerror(err), a->sd.open_handles, a->sd_status,
                       STATUS_LEN);
    sd_show(a);
}

/* Does not return when the board goes to sleep: the next thing that runs is a boot. A
 * refusal stays on screen as a confirmation titled with the reason, which offers
 * "Sleep anyway" when forcing could help. */
static void sleep_run(app_t *a, uint32_t flags)
{
    pm_status_t *pm = malloc(sizeof(*pm));
    int fd = pm ? open(POWER_PATH, O_RDWR) : -1;
    pm_suspend_t req = { .flags = flags, .timer_s = 0 };
    int rc = fd < 0 ? -1 : ioctl(fd, PM_SUSPEND, &req);
    int err = fd < 0 ? (pm ? errno : ENOMEM) : errno;
    uint32_t cpu = 0;
    if (rc != 0 && fd >= 0 && ioctl(fd, PM_GET_STATUS, pm) == 0)
        cpu = pm->cpu_count;
    if (fd >= 0) close(fd);
    free(pm);

    const bool forced = (flags & PM_SUSPEND_FORCE) != 0;
    sm_sleep_fail_msg(err, forced, cpu, strerror(err), a->fmt_title, TITLE_LEN);
    int n = 0;
    if (sm_sleep_can_force(err, forced, cpu))
        a->acts[n++] = (ui_action_t){ ACT_SLEEP_FORCE, "Sleep anyway" };
    show_menu(a, a->sw, a->fmt_title, n);
}

static void theme_intent(app_t *a, const duneos_intent_t *it)
{
    int step;
    if (it->kind == INPUT_INTENT_BACK) {
        a->mode = MODE_LIST;
        draw_all(a);
    } else if (it->kind == INPUT_INTENT_VALIDATE) {
        ui_theme_def_t def;
        int rc = ui_theme_def_at(a->tsel, &def);
        if (rc == 0) rc = ui_theme_save(def.name);
        sm_save_status(rc, a->status, STATUS_LEN);
        if (rc == 0) {
            ui_theme_t t = ui_theme_from_def(&def);
            ui_set_theme(a->ui, &t);
            if (a->caps.led_ring) {
                lr_load(a);
                lr_apply(a);
            }
        }
        draw_all(a);
    } else if (is_move(it, &step)) {
        int to = ui_step(a->tsel, step, a->tcnt);
        if (to == a->tsel) return;
        a->tsel = to;
        a->status[0] = '\0';
        draw_theme(a);
        ui_flush(a->ui);
    }
}

#ifdef DUNEOS_LEDRING_DEV
static void ledring_intent(app_t *a, const duneos_intent_t *it)
{
    int step;
    int ids[SM_LR_ROWS];
    int cnt = sm_lr_rows(&a->lr, ids);
    if (it->kind == INPUT_INTENT_BACK) {
        a->mode = MODE_LIST;
        draw_all(a);
    } else if (it->kind == INPUT_INTENT_VALIDATE) {
        int row = ids[a->lsel < cnt ? a->lsel : 0];
        sm_lr_step(row, &a->lr);
        char val[32];
        const char *key = sm_lr_pref(row, &a->lr, val, sizeof(val));
        sm_save_status(duneos_pref_set(key, val), a->status, STATUS_LEN);
        lr_apply(a);
        cnt = sm_lr_rows(&a->lr, ids);
        if (a->lsel >= cnt) a->lsel = cnt - 1;
        draw_all(a);
    } else if (is_move(it, &step)) {
        int to = ui_step(a->lsel, step, cnt);
        if (to == a->lsel) return;
        a->lsel = to;
        a->status[0] = '\0';
        draw_ledring(a);
        ui_flush(a->ui);
    }
}
#else
static void ledring_intent(app_t *a, const duneos_intent_t *it) { (void)a; (void)it; }
#endif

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
        int to = ui_step(a->isel, step, input_rows(a));
        if (to == a->isel) return;
        a->isel = to;
        a->status[0] = '\0';
        draw_input(a);
        ui_flush(a->ui);
    }
}

static void wall_intent(app_t *a, const duneos_intent_t *it)
{
    int step;
    if (it->kind == INPUT_INTENT_BACK) {
        wall_free(a);
        a->mode = MODE_LIST;
        draw_all(a);
    } else if (it->kind == INPUT_INTENT_VALIDATE) {
        int rc = ui_wallpaper_save(a->wsel == 0 ? NULL : a->wall[a->wsel]);
        sm_save_status(rc, a->status, STATUS_LEN);
        draw_all(a);
    } else if (is_move(it, &step)) {
        int to = ui_step(a->wsel, step, a->nwall);
        if (to == a->wsel) return;
        a->wsel = to;
        a->status[0] = '\0';
        draw_wall(a);
        ui_flush(a->ui);
    }
}

static void brightness_leave(app_t *a)
{
    if (a->bcur != a->bentry) backlight_set(a->bfd, a->bentry);
    close(a->bfd);
    a->bfd = -1;
    a->mode = MODE_LIST;
    draw_all(a);
}

static void brightness_intent(app_t *a, const duneos_intent_t *it)
{
    int step;
    if (it->kind == INPUT_INTENT_BACK) {
        brightness_leave(a);
    } else if (it->kind == INPUT_INTENT_VALIDATE) {
        char val[8];
        sm_brightness_value(a->bcur, val, sizeof(val));
        int rc = duneos_pref_set(BACKLIGHT_PREF_KEY, val);
        sm_save_status(rc, a->status, STATUS_LEN);
        if (rc == 0) a->bentry = a->bcur;
        draw_all(a);
    } else if (is_move(it, &step)) {
        uint32_t to = sm_brightness_step(a->bcur, step);
        if (to == a->bcur) return;
        if (backlight_set(a->bfd, to) != 0) return;
        a->bcur = to;
        a->status[0] = '\0';
        draw_brightness(a);
        ui_flush(a->ui);
    }
}

/* ----- the access-point text entries -------------------------------------------- */

static void wipe(void *p, size_t n)
{
    volatile char *w = p;
    while (n--) *w++ = 0;
}

static bool ap_conf_value(const char *key, char *out, size_t cap)
{
    char *buf = malloc(SM_AP_CONF_CAP);
    bool found = false;
    out[0] = '\0';
    if (buf) {
        if (read_text(SM_AP_CONF_PATH, buf, SM_AP_CONF_CAP) >= 0)
            found = sm_ap_value(buf, key, out, cap);
        wipe(buf, SM_AP_CONF_CAP);
        free(buf);
    }
    return found;
}

static void open_text(app_t *a, int kind, const char *prefill)
{
    int top = a->bar_h + 14;
    a->text_kind = kind;
    a->status[0] = '\0';
    ui_text_entry_init(&a->te, 2, top, a->sw - 4, a->sh - top - a->bar_h, a->te_buf,
                       a->te_render, AP_TEXT_CAP, kind == TEXT_AP_SSID ? "ssid " : "psk ",
                       kind == TEXT_AP_PSK, duneos_input_has_keyboard(&a->in.topo),
                       ui_vkbd_backend());
    if (prefill) ui_text_entry_prefill(&a->te, prefill);
    a->mode = MODE_TEXT;
    draw_all(a);
}

static void text_close(app_t *a, const char *status)
{
    wipe(a->te_buf, sizeof(a->te_buf));
    wipe(a->te_render, sizeof(a->te_render));
    wipe(&a->te, sizeof(a->te));
    a->mode = MODE_PANEL;
    ap_reload(a, false);
    a->nrows = fill(a, SM_NETWORK, a->rows);
    snprintf(a->status, STATUS_LEN, "%s", status);
    draw_all(a);
}

static void text_save(app_t *a, const char *ssid, const char *psk)
{
    int rc = ap_save(a, ssid, psk);
    const bool start = sm_apf_saved(&a->apf, rc);
    char msg[STATUS_LEN];
    if (rc == 0) snprintf(msg, sizeof(msg), "Saved");
    else         snprintf(msg, sizeof(msg), "Not saved (%d)", -rc);
    text_close(a, msg);
    if (start && !ap_start_or_confirm(a)) {
        a->nrows = fill(a, SM_NETWORK, a->rows);
        draw_all(a);
    }
}

static void text_submit(app_t *a)
{
    char saved[AP_TEXT_CAP], ssid[SM_AP_SSID_MAX + 1], psk[AP_TEXT_CAP];
    const bool was_ssid = a->apf.step == SM_APF_SSID;
    ap_conf_value(was_ssid ? "wpa_passphrase" : "ssid", saved, sizeof(saved));
    sm_apf_out_t out = sm_apf_submit(&a->apf, a->te_buf, saved, ssid, psk, sizeof(psk));
    switch (out) {
    case SM_APF_REJECT:
        if (was_ssid) snprintf(a->status, STATUS_LEN, "SSID: 1 to %d characters", SM_AP_SSID_MAX);
        else snprintf(a->status, STATUS_LEN, "Passphrase: %d to %d characters", SM_AP_PSK_MIN,
                      SM_AP_PSK_MAX);
        draw_all(a);
        break;
    case SM_APF_NEXT:
        wipe(a->te_buf, sizeof(a->te_buf));
        open_text(a, TEXT_AP_PSK, NULL);
        break;
    case SM_APF_NO_NAME:
        text_close(a, "Set the SSID first");
        break;
    default:
        text_close(a, "");
        text_save(a, ssid, psk);
        break;
    }
    wipe(psk, sizeof(psk));
    wipe(saved, sizeof(saved));
}

static void draw_text(app_t *a)
{
    const ui_theme_t *th = ui_theme(a->ui);
    char t[40];
    snprintf(t, sizeof(t), "Access point %s", a->text_kind == TEXT_AP_SSID ? "SSID" : "passphrase");
    ui_label(a->ui, 2, a->te.line.y - 10, a->sw - 4, t, UI_ALIGN_LEFT, th->accent, th->bg);
    ui_text_entry_draw(a->ui, &a->te);
    if (a->status[0]) {
        ui_statusbar(a->ui, a->status);
        return;
    }
    const char *ok = duneos_input_intent_label(&a->in.topo, INPUT_INTENT_VALIDATE);
    const char *bk = duneos_input_intent_label(&a->in.topo, INPUT_INTENT_BACK);
    char s[48];
    snprintf(s, sizeof(s), "%s=ok  %s=cancel", ok ? ok : "?", bk ? bk : "?");
    ui_statusbar(a->ui, s);
}

static void text_intent(app_t *a, const duneos_intent_t *it)
{
    switch (ui_text_entry_intent(&a->te, it)) {
    case UI_TEXT_ENTRY_CHANGED:
        a->status[0] = '\0';
        draw_all(a);
        break;
    case UI_TEXT_ENTRY_SUBMIT:
        text_submit(a);
        break;
    case UI_TEXT_ENTRY_CANCEL:
        sm_apf_cancel(&a->apf);
        text_close(a, "");
        break;
    default:
        break;
    }
}

static void menu_intent(app_t *a, const duneos_intent_t *it)
{
    bool redraw;
    int r = sm_menu_feed(&a->menu, it, &redraw);
    if (redraw) { draw_all(a); return; }
    if (r == ACT_SD_EJECT)    { sd_run(a, SDCTL_EJECT, "Eject");     return; }
    if (r == ACT_SD_REMOUNT)  { sd_run(a, SDCTL_REMOUNT, "Remount"); return; }
    if (r == ACT_SD_FORMAT)   { open_format_menu(a);                 return; }
    if (r == ACT_SD_FORMAT_GO) { sd_run(a, SDCTL_FORMAT, "Format");  return; }
    if (r == ACT_RESTART) {
        release(a);
        duneos_sys_restart();
        duneos_exit(0);
    }
    if (r == ACT_SLEEP)       { sleep_run(a, 0);                     return; }
    if (r == ACT_SLEEP_FORCE) { sleep_run(a, PM_SUSPEND_FORCE);      return; }
    if (r == ACT_OPEN_WIFI) open_wifi(a);
    if (r == ACT_AP_SSID) {
        char ssid[SM_AP_SSID_MAX + 1];
        ap_conf_value("ssid", ssid, sizeof(ssid));
        sm_apf_begin(&a->apf, SM_APF_SSID, false);
        open_text(a, TEXT_AP_SSID, ssid[0] ? ssid : NULL);
        return;
    }
    if (r == ACT_AP_PSK) {
        sm_apf_begin(&a->apf, SM_APF_PSK, false);
        open_text(a, TEXT_AP_PSK, NULL);
        return;
    }
    if (r == ACT_AP_CONFIRM || r == ACT_AP_TOGGLE) {
        if (r == ACT_AP_CONFIRM) ap_start(a);
        else if (ap_toggle(a)) return;
        a->mode = MODE_PANEL;
        a->nrows = fill(a, SM_NETWORK, a->rows);
        draw_all(a);
        return;
    }
    if (r == UI_ACTION_MENU_CANCEL) {
        a->mode = a->back_mode;
        draw_all(a);
    }
}

/* Storage and the SD card are left out: duneos_fs_info and the card's FAT scan on
 * the T-Embed's shared SPI2 are slow, so they are read once when the panel opens
 * and after an action. */
static void refresh(app_t *a)
{
    if (a->mode != MODE_PANEL || a->panel == SM_STORAGE || a->panel == SM_SDCARD) return;
    row_t now[ROWS_MAX];
    if (a->panel == SM_NETWORK) ap_reload(a, false);
    bool status_moved = false;
    if (a->panel == SM_NETWORK && a->ap_started_s) {
        char line[STATUS_LEN];
        bool pending = sm_ap_start_status(&a->ap, uptime_s() - a->ap_started_s, line, sizeof(line));
        status_moved = strcmp(line, a->status) != 0;
        memcpy(a->status, line, STATUS_LEN);
        if (!pending) a->ap_started_s = 0;
    }
    int n = fill(a, a->panel, now);
    if (!status_moved && n == a->nrows && memcmp(now, a->rows, sizeof(now)) == 0) return;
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
    a->bfd = -1;

    dlog_open("settings");
    a->g = gfx_open_mode(GFX_MODE_AUTO);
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
    {
        char l[128];
        gfx_describe(a->g, l, sizeof(l));
        DLOGI("%s", l);
    }

    for (;;) {
        int ifd = duneos_input_fd(&a->in);
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(ifd, &rf);
        struct timeval tv = { 0, TICK_US };
        if (duneos_input_select(ifd + 1, &rf, &tv) <= 0) {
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
            else if (a->mode == MODE_LEDRING) ledring_intent(a, &it[i]);
            else if (a->mode == MODE_WALL)  wall_intent(a, &it[i]);
            else if (a->mode == MODE_BRIGHTNESS) brightness_intent(a, &it[i]);
            else if (a->mode == MODE_TEXT) text_intent(a, &it[i]);
            else                           menu_intent(a, &it[i]);
        }
    }
}
