/*
 * wifiscan — read-only WiFi scanner and 2.4 GHz channel analyser (WIFISCAN-01).
 *
 * wifi_daemon owns the radio (ADR 044). This app only sends it the SURVEY verb
 * and reads what it publishes in /tmp/state/wifi_survey, so it needs no NET
 * permission and never competes with the daemon's link. Delivery is
 * fire-and-forget: one verb at most is outstanding, and one that brought no new
 * seq within RESEND_MS is sent again.
 *
 * Views: AP list (one row per BSSID), channel view (AP count and strongest RSSI
 * per channel 1-13) and detail (one AP in full). Everything is reachable by
 * intents through the action menu; keyboard letters are shortcuts only.
 */

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/select.h>
#include <sys/time.h>

#include "duneos/gfx.h"
#include "duneos/input.h"
#include "duneos/libdune.h"
#include "duneos/net_exclusive.h"
#include "duneos/ui.h"
#include "duneos/ui_action_menu.h"

#include "wifiscan_hint.h"
#include "wifiscan_model.h"

extern int usleep(unsigned int usec);

#define APP_TITLE    "WiFi scan"
#define DAEMON_NAME  "wifi_daemon"
#define SURVEY_PATH  "/tmp/state/wifi_survey"

#define CELL         8           /* glyph cell, px */
#define TICK_US      150000
#define REFRESH_MS   10000       /* auto-refresh: next verb after a result */
#define RESEND_MS    15000       /* a verb with no new seq is sent again   */
#define ROW_LEN      48
#define RSSI_FLOOR   (-100)
#define RSSI_CEIL    (-30)

#define SC_MENU      'm'
#define SC_REFRESH   'r'
#define SC_SORT      's'
#define SC_CHANNELS  'c'
#define SC_AUTO      'a'
#define SC_PASSIVE   'p'

enum { VIEW_LIST, VIEW_CHAN, VIEW_DETAIL };
enum { ACT_REFRESH, ACT_VIEW, ACT_SORT, ACT_AUTO, ACT_PASSIVE, ACT_COUNT };

static gfx_ctx_t     *g;
static ui_t          *ui;
/* File scope because quit() and the draw helpers need them. Safe: the manifest
 * declares heap_size, so this app always runs spawned and its BSS sits inside
 * its own slot's bounds, which read() checks. */
static duneos_input_t s_dev;
static uint16_t       s_sw, s_sh;
static int            s_bar_h;

static uint8_t           s_blob[2 + WS_MAX_AP * sizeof(duneos_wifi_bss_t)];
static duneos_wifi_bss_t s_ap[WS_MAX_AP];
static int               s_nap;
static uint8_t           s_seq;
static bool              s_have_seq;

static char         s_rows[WS_MAX_AP][ROW_LEN];
static const char  *s_row_ptrs[WS_MAX_AP];
static ui_list_t    s_list;
static uint8_t      s_sel_bssid[6];
static bool         s_sel_valid;

static int  s_view = VIEW_LIST;
static bool s_menu_open;
static int  s_sort = WS_SORT_RSSI;
static int  s_chan_sel = 5;          /* channel 6, the usual busy one */

static duneos_wifi_bss_t s_detail;
static bool              s_detail_present;

static bool     s_auto = true;
static bool     s_passive;
static bool     s_pending;
static uint64_t s_sent_ms;
static uint64_t s_result_ms;
static char     s_note[40];          /* replaces the header status while set */

static ui_action_t      s_acts[ACT_COUNT];
static char             s_act_lbl[ACT_COUNT][24];
static ui_action_menu_t s_menu;

static void quit(void) __attribute__((noreturn));
static void quit(void)
{
    if (ui) ui_destroy(ui);
    duneos_input_close(&s_dev);
    if (g) gfx_close(g);
    duneos_exit(0);
}

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

/* ----- daemon control ----------------------------------------------------- */

static int daemon_running(void)
{
    duneos_slot_info_t slots[8];
    int n = duneos_supervisor_list_slots(slots, 8);
    for (int i = 0; i < n; i++)
        if (slots[i].active && strcmp(slots[i].name, DAEMON_NAME) == 0)
            return 1;
    return 0;
}

/* Started on demand like the wifi app does, and never stopped here: another
 * app may hold its link (ADR 030 counts its RAM, not this app). */
static void draw_header(void);

static void netx_note(const char *msg, void *ctx)
{
    (void)ctx;
    snprintf(s_note, sizeof(s_note), "%s", msg);
    draw_header();
    ui_flush(ui);
}

static int ensure_daemon(void)
{
    if (daemon_running()) return 0;
    netx_ops_t ops;
    netx_sys_ops(&ops, netx_note, NULL);
    if (netx_start(&ops, NETX_STATION) != 0) return -1;
    for (int i = 0; i < 20; i++) {
        if (daemon_running()) return 0;
        usleep(TICK_US);
    }
    return -1;
}

static void send_survey(void)
{
    s_pending = true;
    s_sent_ms = now_ms();
    if (ensure_daemon() != 0) {
        snprintf(s_note, sizeof(s_note), "wifi_daemon did not start");
        return;
    }
    const char *verb = s_passive ? "SURVEY PASSIVE" : "SURVEY";
    if (duneos_send(DAEMON_NAME, verb, strlen(verb) + 1) != 0)
        snprintf(s_note, sizeof(s_note), "wifi_daemon unreachable");
}

/* ----- published state ----------------------------------------------------- */

static int read_survey(uint8_t *seq, duneos_wifi_bss_t *out)
{
    int fd = open(SURVEY_PATH, O_RDONLY);
    if (fd < 0) return -1;
    int len = (int)read(fd, s_blob, sizeof(s_blob));
    close(fd);
    if (len < 0) return -1;
    return ws_parse(s_blob, (size_t)len, seq, out, WS_MAX_AP);
}

/* ----- rendering ------------------------------------------------------------ */

static const char *ctl(uint8_t intent)
{
    const char *s = duneos_input_intent_label(&s_dev.topo, intent);
    return s ? s : "?";
}

static bool has_kbd(void)
{
    return duneos_input_has_keyboard(&s_dev.topo);
}

static const char *menu_hint(void)
{
    static const char k_m[] = { SC_MENU, '\0' };
    const char *s = duneos_input_intent_label(&s_dev.topo, INPUT_INTENT_MENU);
    return s ? s : k_m;
}

static void build_rows(void)
{
    int cols = s_sw / CELL - 1;
    int ssid_w = cols - 24;
    if (ssid_w < 4) ssid_w = 4;
    for (int i = 0; i < s_nap; i++) {
        const duneos_wifi_bss_t *a = &s_ap[i];
        snprintf(s_rows[i], ROW_LEN, "%-*.*s %02x:%02x:%02x %4d %2u %s",
                 ssid_w, ssid_w, ws_ssid_label(a->ssid),
                 a->bssid[3], a->bssid[4], a->bssid[5],
                 (int)a->rssi, (unsigned)a->channel, ws_auth_label(a->auth));
        s_row_ptrs[i] = s_rows[i];
    }
    int sel = s_list.sel, top = s_list.top;
    ui_list_set_items(&s_list, s_row_ptrs, s_nap);
    s_list.sel = ws_reselect(s_ap, s_nap, s_sel_valid ? s_sel_bssid : NULL, sel);
    int rh = s_list.row_h > 0 ? s_list.row_h : 1;
    s_list.top = ws_reveal(s_list.sel, top, s_list.h / rh, s_nap);
}

/* Taken before s_ap is replaced or re-sorted: afterwards s_list.sel indexes a
 * different access point. */
static void remember_sel(void)
{
    s_sel_valid = s_nap > 0 && s_list.sel < s_nap;
    if (s_sel_valid) memcpy(s_sel_bssid, s_ap[s_list.sel].bssid, sizeof(s_sel_bssid));
}

static void draw_header(void)
{
    char h[64];
    if (s_note[0])
        snprintf(h, sizeof(h), "%s", s_note);
    else
        snprintf(h, sizeof(h), "%d AP  %s  %s  auto %s%s", s_nap,
                 ws_sort_label(s_sort), s_passive ? "passive" : "active",
                 s_auto ? "on" : "off", s_pending ? "  ..." : "");
    ui_label(ui, 2, s_bar_h + 2, s_sw - 4, h, UI_ALIGN_LEFT,
             ui_theme(ui)->accent, ui_theme(ui)->bg);
}

static void draw_hint(void)
{
    char h[64];
    if (s_view == VIEW_LIST && has_kbd())
        wifiscan_keys_hint(h, sizeof(h), ui_hint_cols(s_sw, ui_theme(ui)->pad),
                           ctl(INPUT_INTENT_VALIDATE), SC_MENU, SC_SORT,
                           SC_CHANNELS);
    else if (s_view == VIEW_LIST)
        snprintf(h, sizeof(h), "%s=info  %s=menu  %s=quit",
                 ctl(INPUT_INTENT_VALIDATE), menu_hint(), ctl(INPUT_INTENT_BACK));
    else
        snprintf(h, sizeof(h), "%s=menu  %s=list",
                 menu_hint(), ctl(INPUT_INTENT_BACK));
    ui_statusbar(ui, h);
}

static int body_top(void)
{
    return s_bar_h + 14;
}

static void draw_list(void)
{
    if (s_nap == 0) {
        ui_label(ui, 2, body_top() + 4, s_sw - 4,
                 s_have_seq ? "No AP seen" : "Scanning...", UI_ALIGN_LEFT,
                 ui_theme(ui)->fg, ui_theme(ui)->bg);
        return;
    }
    ui_list_draw(ui, &s_list);
}

static void draw_chan(void)
{
    const ui_theme_t *t = ui_theme(ui);
    ws_chan_t ch[WS_CHANNELS];
    ws_channels(s_ap, s_nap, ch);

    int top = body_top();
    int bottom = s_sh - s_bar_h - 2 * CELL - 4;   /* channel numbers + summary */
    int col_w = s_sw / WS_CHANNELS;
    int x0 = (s_sw - col_w * WS_CHANNELS) / 2;
    int span = bottom - (top + CELL + 2);

    for (int i = 0; i < WS_CHANNELS; i++) {
        int x = x0 + i * col_w;
        uint16_t col = (i == s_chan_sel) ? t->accent : t->fg;
        char s[4];
        if (ch[i].count > 0) {
            int r = ch[i].max_rssi;
            if (r < RSSI_FLOOR) r = RSSI_FLOOR;
            if (r > RSSI_CEIL) r = RSSI_CEIL;
            int h = 2 + (span - 2) * (r - RSSI_FLOOR) / (RSSI_CEIL - RSSI_FLOOR);
            gfx_rect(g, x + 2, bottom - h, col_w - 4, h, col);
            snprintf(s, sizeof(s), "%d", ch[i].count);
            ui_label(ui, x, bottom - h - CELL - 1, col_w, s, UI_ALIGN_CENTER,
                     col, t->bg);
        }
        snprintf(s, sizeof(s), "%d", i + 1);
        ui_label(ui, x, bottom + 2, col_w, s, UI_ALIGN_CENTER, col, t->bg);
    }

    char line[48];
    const ws_chan_t *c = &ch[s_chan_sel];
    if (c->count > 0)
        snprintf(line, sizeof(line), "ch %d: %d AP, best %d dBm",
                 s_chan_sel + 1, c->count, (int)c->max_rssi);
    else
        snprintf(line, sizeof(line), "ch %d: no AP", s_chan_sel + 1);
    ui_label(ui, 2, bottom + CELL + 4, s_sw - 4, line, UI_ALIGN_LEFT,
             t->fg, t->bg);
}

static void draw_detail(void)
{
    const ui_theme_t *t = ui_theme(ui);
    char b[WS_BSSID_STR], line[5][48];
    ws_format_bssid(s_detail.bssid, b);
    snprintf(line[0], sizeof(line[0]), "%s", ws_ssid_label(s_detail.ssid));
    snprintf(line[1], sizeof(line[1]), "BSSID %s", b);
    snprintf(line[2], sizeof(line[2]), "RSSI  %d dBm", (int)s_detail.rssi);
    snprintf(line[3], sizeof(line[3]), "Chan  %u", (unsigned)s_detail.channel);
    snprintf(line[4], sizeof(line[4]), "Auth  %s", ws_auth_label(s_detail.auth));

    int y = body_top();
    for (int i = 0; i < 5; i++, y += CELL + 4)
        ui_label(ui, 2, y, s_sw - 4, line[i], UI_ALIGN_LEFT,
                 i == 0 ? t->accent : t->fg, t->bg);
    if (!s_detail_present)
        ui_label(ui, 2, y + 2, s_sw - 4, "Not in latest scan", UI_ALIGN_LEFT,
                 t->accent, t->bg);
}

static void draw_menu(void)
{
    ui_action_menu_draw(ui, &s_menu);
    char h[40];
    snprintf(h, sizeof(h), "%s=run  %s=close",
             ctl(INPUT_INTENT_VALIDATE), ctl(INPUT_INTENT_BACK));
    ui_statusbar(ui, h);
    ui_flush(ui);
}

static void redraw(void)
{
    ui_clear(ui);
    ui_statusbar_top(ui, APP_TITLE);
    draw_header();
    if (s_view == VIEW_LIST)      draw_list();
    else if (s_view == VIEW_CHAN) draw_chan();
    else                          draw_detail();
    draw_hint();
    if (s_menu_open) draw_menu();
    ui_flush(ui);
}

/* ----- state changes --------------------------------------------------------- */

static void resort(void)
{
    ws_sort(s_ap, s_nap, s_sort);
    build_rows();
}

static void take_result(int n, uint8_t seq)
{
    s_nap = n;
    s_seq = seq;
    s_have_seq = true;
    s_pending = false;
    s_result_ms = now_ms();
    s_note[0] = '\0';
    resort();
    int k = ws_find_bssid(s_ap, s_nap, s_detail.bssid);
    s_detail_present = k >= 0;
    if (k >= 0) s_detail = s_ap[k];
}

static void poll_survey(void)
{
    static duneos_wifi_bss_t fresh[WS_MAX_AP];
    uint8_t seq;
    int n = read_survey(&seq, fresh);
    if (n < 0 || (s_have_seq && !ws_is_new(s_seq, seq))) return;
    remember_sel();
    memcpy(s_ap, fresh, (size_t)n * sizeof(fresh[0]));
    take_result(n, seq);
    if (!s_menu_open) redraw();
}

static void schedule(void)
{
    uint64_t now = now_ms();
    if (s_pending) {
        if (now - s_sent_ms < RESEND_MS) return;
        if (!s_note[0])
            snprintf(s_note, sizeof(s_note), "No answer, retrying");
        send_survey();
    } else if (s_auto && now - s_result_ms >= REFRESH_MS) {
        send_survey();
    } else {
        return;
    }
    if (!s_menu_open) redraw();
}

static void refresh_now(void)
{
    if (!s_pending) send_survey();
}

static void cycle_sort(void)
{
    s_sort = (s_sort + 1) % WS_SORT_COUNT;
    remember_sel();
    resort();
}

static void toggle_channels(void)
{
    s_view = (s_view == VIEW_CHAN) ? VIEW_LIST : VIEW_CHAN;
}

static void open_detail(void)
{
    if (s_nap == 0) return;
    s_detail = s_ap[s_list.sel];
    s_detail_present = true;
    s_view = VIEW_DETAIL;
}

static void open_menu(void)
{
    int n = 0;
    snprintf(s_act_lbl[n], sizeof(s_act_lbl[n]), "Refresh now");
    s_acts[n] = (ui_action_t){ ACT_REFRESH, s_act_lbl[n] }; n++;
    snprintf(s_act_lbl[n], sizeof(s_act_lbl[n]), "%s",
             s_view == VIEW_CHAN ? "AP list" : "Channel view");
    s_acts[n] = (ui_action_t){ ACT_VIEW, s_act_lbl[n] }; n++;
    snprintf(s_act_lbl[n], sizeof(s_act_lbl[n]), "Sort by %s",
             ws_sort_label((s_sort + 1) % WS_SORT_COUNT));
    s_acts[n] = (ui_action_t){ ACT_SORT, s_act_lbl[n] }; n++;
    snprintf(s_act_lbl[n], sizeof(s_act_lbl[n]), "Auto-refresh %s",
             s_auto ? "off" : "on");
    s_acts[n] = (ui_action_t){ ACT_AUTO, s_act_lbl[n] }; n++;
    snprintf(s_act_lbl[n], sizeof(s_act_lbl[n]), "%s scan",
             s_passive ? "Active" : "Passive");
    s_acts[n] = (ui_action_t){ ACT_PASSIVE, s_act_lbl[n] }; n++;

    int h = (n + 1) * UI_ACTION_MENU_ROW_H + 2 * ui_theme(ui)->pad;
    int w = s_sw * 2 / 3;
    ui_action_menu_init(&s_menu, (s_sw - w) / 2, (s_sh - h) / 2, w, h,
                        "Actions", s_acts, n);
    s_menu_open = true;
    draw_menu();
}

static void run_action(int act)
{
    switch (act) {
    case ACT_REFRESH: refresh_now();                 break;
    case ACT_VIEW:    toggle_channels();             break;
    case ACT_SORT:    cycle_sort();                  break;
    case ACT_AUTO:    s_auto = !s_auto;              break;
    case ACT_PASSIVE: s_passive = !s_passive;        break;
    default:                                         break;
    }
}

static void menu_intent(const duneos_intent_t *it)
{
    int r = ui_action_menu_intent(&s_menu, it);
    if (r == UI_ACTION_MENU_NONE) return;
    if (r == UI_ACTION_MENU_MOVED) {
        draw_menu();
        return;
    }
    s_menu_open = false;
    if (r >= 0) run_action(r);
    redraw();
}

/* Letters are the keyboard's shortcuts; every one of them is also an entry of
 * the action menu, which is how a board without letters gets there. */
static bool letter(const duneos_intent_t *it)
{
    if (it->kind != INPUT_INTENT_TEXT) return false;
    switch (it->ch) {
    case SC_MENU:     open_menu();          return true;
    case SC_REFRESH:  refresh_now();        break;
    case SC_SORT:     cycle_sort();         break;
    case SC_CHANNELS: toggle_channels();    break;
    case SC_AUTO:     s_auto = !s_auto;     break;
    case SC_PASSIVE:  s_passive = !s_passive; break;
    default:          return false;
    }
    redraw();
    return true;
}

static void list_intent(const duneos_intent_t *it)
{
    if (s_nap == 0) {
        if (it->kind == INPUT_INTENT_BACK) quit();
        return;
    }
    switch (ui_list_intent(&s_list, it)) {
    case UI_LIST_MOVED:
        ui_list_draw(ui, &s_list);
        ui_flush(ui);
        break;
    case UI_LIST_SELECT:
        open_detail();
        redraw();
        break;
    case UI_LIST_CANCEL:
        quit();
    case UI_LIST_NONE:
        break;
    }
}

static void chan_intent(const duneos_intent_t *it)
{
    switch (it->kind) {
    case INPUT_INTENT_PREV:
    case INPUT_INTENT_ALT_PREV:
        s_chan_sel = (s_chan_sel + WS_CHANNELS - 1) % WS_CHANNELS;
        redraw();
        break;
    case INPUT_INTENT_NEXT:
    case INPUT_INTENT_ALT_NEXT:
        s_chan_sel = (s_chan_sel + 1) % WS_CHANNELS;
        redraw();
        break;
    case INPUT_INTENT_BACK:
        s_view = VIEW_LIST;
        redraw();
        break;
    default:
        break;
    }
}

static void dispatch(const duneos_intent_t *it)
{
    if (s_menu_open) {
        menu_intent(it);
        return;
    }
    if (it->kind == INPUT_INTENT_MENU) {
        open_menu();
        return;
    }
    if (letter(it)) return;

    if (s_view == VIEW_LIST) {
        list_intent(it);
    } else if (s_view == VIEW_CHAN) {
        chan_intent(it);
    } else if (it->kind == INPUT_INTENT_BACK) {
        s_view = VIEW_LIST;
        redraw();
    }
}

/* ----- main ------------------------------------------------------------------ */

void app_main(void)
{
    g = gfx_open_mode(GFX_MODE_STREAM);
    if (!g) duneos_exit(10);
    if (duneos_input_open(&s_dev) != 0) { gfx_close(g); duneos_exit(11); }
    ui = ui_create(g);
    if (!ui) { duneos_input_close(&s_dev); gfx_close(g); duneos_exit(10); }

    ui_size(ui, &s_sw, &s_sh);
    s_bar_h = CELL + 2 * ui_theme(ui)->pad;
    ui_list_init(&s_list, 0, body_top(), s_sw, s_sh - body_top() - s_bar_h);

    /* A survey left by an earlier run is shown at once and only marks the
     * baseline seq: the verb sent below is what makes the next one new. */
    uint8_t seq;
    int n = read_survey(&seq, s_ap);
    if (n >= 0) take_result(n, seq);
    redraw();
    send_survey();
    redraw();

    for (;;) {
        /* Polled on every pass, not only on idle ticks: a held key or a
         * spinning wheel must not starve the result or the resend timer. */
        poll_survey();
        schedule();

        int ifd = duneos_input_fd(&s_dev);
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(ifd, &rf);
        struct timeval tv = { 0, TICK_US };
        if (duneos_input_select(ifd + 1, &rf, &tv) <= 0) {
            if (!s_menu_open) ui_statusbar_top_poll(ui, APP_TITLE);
            continue;
        }

        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int k = duneos_input_read(&s_dev, it, INPUT_INTENT_BATCH_MAX);
        if (k <= 0) {
            if (!s_menu_open) ui_statusbar_top_poll(ui, APP_TITLE);
            continue;
        }
        for (int i = 0; i < k; i++) dispatch(&it[i]);
    }
}
