/*
 * wifi — scan list + join UI (the wpa_gui of wpa_supplicant).
 *
 * The daemon owns the link and the network list. This app only sends it
 * wpa_cli's requests (SCAN_RESULTS, LIST_NETWORKS, ADD_NETWORK, SET_NETWORK,
 * SELECT_NETWORK, REMOVE_NETWORK, SAVE_CONFIG, DISCONNECT; <duneos/wpa_client.h>)
 * and watches the files it publishes: /run/wifi (ambient link state) and
 * /run/net_status (text, for the IP). The list is saved by the daemon in
 * wpa_supplicant.conf — so no NET permission is needed here. Without /data
 * the save is refused and the bottom bar says why.
 */

#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/select.h>
#include <sys/time.h>

#include "duneos/gfx.h"
#include "duneos/ui.h"
#include "duneos/input.h"
#include "duneos/ui_text_entry.h"
#include "duneos/ui_action_menu.h"
#include "duneos/ambient.h"
#include "duneos/net_exclusive.h"
#include "duneos/libdune.h"
#include "duneos/wifi.h"      /* duneos_wifi_ap_t */
#include "duneos/wpa_client.h"
#include "duneos/wpa_scan.h"
#include "wifi_hint.h"

/* Not exposed by the toolchain's headers under default feature macros. */
extern int usleep(unsigned int usec);

#define DAEMON_NAME  WPA_DAEMON_NAME
#define NET_STATUS   "/run/net_status"

#define MAX_AP     16
#define MAX_KNOWN  16
#define ROW_LEN    48
#define PSK_CAP    64        /* what the prompt accepts: a 63-char WPA2
                             * passphrase + NUL. */
#define TICK_US      150000
#define SCAN_WAIT_MS 8000

/* Keyboard letter shortcuts. A board without a keyboard reaches the same
 * actions through the action menu (INPUT_INTENT_MENU). */
#define SC_RESCAN      'r'
#define SC_DISCONNECT  'd'
#define SC_FORGET      'f'

enum { MODE_LIST, MODE_PROMPT, MODE_MENU };
enum { ACT_RESCAN, ACT_DISCONNECT, ACT_FORGET, ACT_COUNT };

typedef struct {
    ambient_wifi_t w;
    char           ip[20];
} link_t;

static gfx_ctx_t *g;
static ui_t      *ui;
/* File scope because quit() and the scan-wait loop both need it. Safe here:
 * the manifest declares heap_size, so this app always runs spawned — its BSS
 * is inside its own slot's bounds, unlike a captured app's. */
static duneos_input_t s_dev;
static uint16_t   s_sw, s_sh;
static int        s_bar_h;

static duneos_wifi_ap_t s_ap[MAX_AP];
static int              s_nap;
static char             s_rows[MAX_AP][ROW_LEN];
static const char      *s_row_ptrs[MAX_AP];
static ui_list_t        s_list;

static link_t s_link;
static int    s_mode;

static char        s_kssid[MAX_KNOWN][33];   /* the saved networks, from LIST_NETWORKS */
static int         s_kid[MAX_KNOWN];
static int         s_kn;
static char        s_reply[WPA_REPLY_MAX + 1];
static wpa_bss_row_t s_bss[MAX_AP];
static char        s_save_note[48];   /* replaces the key hints while set */

static ui_text_entry_t s_te;
static char       s_mask[PSK_CAP];    /* the '*' the widget draws           */
static char       s_psk[PSK_CAP];     /* the real passphrase                */
static char       s_join_ssid[33];

static ui_action_t      s_acts[ACT_COUNT];
static ui_action_menu_t s_menu;

static void quit(void) __attribute__((noreturn));
static void quit(void)
{
    if (ui) ui_destroy(ui);
    duneos_input_close(&s_dev);
    if (g) gfx_close(g);
    duneos_exit(0);
}

/* ----- daemon control ----------------------------------------------------- */

static int send_cmd(const char *cmd)
{
    return wpa_client_send(cmd);
}

static int ask(const char *cmd, int ms)
{
    return wpa_client_request(cmd, s_reply, sizeof(s_reply), ms);
}

static int daemon_running(void)
{
    return duneos_app_running(DAEMON_NAME);
}

static void netx_note(const char *msg, void *ctx)
{
    (void)ctx;
    ui_message(ui, "WiFi", msg);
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

/* ----- saved networks (the daemon's list) ---------------------------------- */

static void load_known(void)
{
    s_kn = 0;
    if (ask("LIST_NETWORKS", 3000) != 0) return;
    char *line = strchr(s_reply, '\n');
    while (line && *line && s_kn < MAX_KNOWN) {
        line++;
        char *nl = strchr(line, '\n');
        char *t1 = strchr(line, '\t');
        char *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
        if (t2 && (!nl || t2 < nl)) {
            *t2 = '\0';
            snprintf(s_kssid[s_kn], sizeof(s_kssid[s_kn]), "%s", t1 + 1);
            s_kid[s_kn] = atoi(line);
            s_kn++;
        }
        line = nl;
    }
}

static int find_known(const char *ssid)
{
    for (int i = 0; i < s_kn; i++)
        if (strcmp(s_kssid[i], ssid) == 0) return i;
    return -1;
}

static int ask_ok(const char *cmd)
{
    return ask(cmd, 5000) == 0 && strncmp(s_reply, "OK", 2) == 0 ? 0 : -EIO;
}

static void wipe(void *buf, size_t len)
{
    volatile unsigned char *p = buf;
    for (size_t i = 0; i < len; i++) p[i] = 0;
}

static int set_known(const char *ssid, const char *psk)
{
    load_known();
    int i = find_known(ssid);
    int id;
    char line[WPA_MAILBOX_MAX + 96];
    if (i >= 0) {
        id = s_kid[i];
        /* A session-only join (`iw ... connect`) lists like a saved network but SAVE_CONFIG skips it. */
        snprintf(line, sizeof(line), "SET_NETWORK %d duneos_temp 0", id);
        if (ask_ok(line) != 0) return -EIO;
    } else {
        if (ask("ADD_NETWORK", 5000) != 0 || strncmp(s_reply, "FAIL", 4) == 0) return -ENOSPC;
        id = atoi(s_reply);
        snprintf(line, sizeof(line), "SET_NETWORK %d ssid \"%s\"", id, ssid);
        if (ask_ok(line) != 0) return -EIO;
    }

    if (psk[0]) {
        snprintf(line, sizeof(line), "SET_NETWORK %d psk \"%s\"", id, psk);
        int rc = ask_ok(line);
        wipe(line, sizeof(line));
        if (rc != 0) return rc;
        snprintf(line, sizeof(line), "SET_NETWORK %d key_mgmt WPA-PSK", id);
    } else {
        snprintf(line, sizeof(line), "SET_NETWORK %d key_mgmt NONE", id);
    }
    if (ask_ok(line) != 0) return -EIO;
    return ask_ok("SAVE_CONFIG") == 0 ? 0 : -ENODEV;
}

static int remove_known(const char *ssid)
{
    load_known();
    int i = find_known(ssid);
    if (i < 0) return 0;
    char line[32];
    snprintf(line, sizeof(line), "REMOVE_NETWORK %d", s_kid[i]);
    if (ask_ok(line) != 0) return -EIO;
    return ask_ok("SAVE_CONFIG") == 0 ? 0 : -ENODEV;
}

/* ----- daemon-published state ---------------------------------------------- */

static void read_link(link_t *out)
{
    memset(out, 0, sizeof(*out));
    int fd = open(AMBIENT_WIFI_PATH, O_RDONLY);
    if (fd >= 0) {
        if (read(fd, &out->w, sizeof(out->w)) != (int)sizeof(out->w))
            memset(&out->w, 0, sizeof(out->w));
        close(fd);
    }
    fd = open(NET_STATUS, O_RDONLY);
    if (fd < 0) return;
    char buf[256];
    int n = (int)read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return;
    buf[n] = '\0';
    char *p = strstr(buf, "ip=");
    if (p && (p == buf || p[-1] == '\n')) {
        p += 3;
        int i = 0;
        while (p[i] && p[i] != '\n' && i < (int)sizeof(out->ip) - 1) {
            out->ip[i] = p[i];
            i++;
        }
        out->ip[i] = '\0';
    }
}

/* ----- rendering ------------------------------------------------------------ */

/* Hints name the board's own controls: "?" only if a board cannot produce an
 * intent this app still mentions, which keeps the line readable. */
static const char *ctl(uint8_t intent)
{
    const char *s = duneos_input_intent_label(&s_dev.topo, intent);
    return s ? s : "?";
}

static const char *menu_ctl(void)
{
    return duneos_input_intent_label(&s_dev.topo, INPUT_INTENT_MENU);
}

static void retry_hint(char *out, int cap)
{
    if (duneos_input_has_keyboard(&s_dev.topo) || !menu_ctl())
        snprintf(out, (size_t)cap, "%c=retry  %s=quit",
                 SC_RESCAN, ctl(INPUT_INTENT_BACK));
    else
        snprintf(out, (size_t)cap, "%s=menu  %s=quit",
                 menu_ctl(), ctl(INPUT_INTENT_BACK));
}

static void build_rows(void)
{
    for (int i = 0; i < s_nap; i++) {
        const duneos_wifi_ap_t *ap = &s_ap[i];
        int bars = ap->rssi >= -55 ? 4 : ap->rssi >= -67 ? 3 :
                   ap->rssi >= -78 ? 2 : 1;
        char pfx = (s_link.w.state == AMBIENT_WIFI_UP &&
                    strcmp(s_link.w.ssid, ap->ssid) == 0) ? '>' : ' ';
        snprintf(s_rows[i], ROW_LEN, "%c%s  %.*s%s",
                 pfx, ap->ssid, bars, "||||", ap->authmode ? "  *" : "");
        s_row_ptrs[i] = s_rows[i];
    }
}

static void header_text(char *out, int cap)
{
    if (s_link.w.state == AMBIENT_WIFI_UP)
        snprintf(out, (size_t)cap, "Connected %s  %s  %d dBm",
                 s_link.w.ssid, s_link.ip, (int)s_link.w.rssi_dbm);
    else if (s_link.w.state == AMBIENT_WIFI_CONNECTING)
        snprintf(out, (size_t)cap, "Connecting %s... (%s=retype psk)",
                 s_link.w.ssid, ctl(INPUT_INTENT_VALIDATE));
    else
        snprintf(out, (size_t)cap, "Disconnected");
}

static void draw_header(void)
{
    char hdr[64];
    header_text(hdr, sizeof(hdr));
    ui_label(ui, 2, s_bar_h + 2, s_sw - 4, hdr, UI_ALIGN_LEFT,
             ui_theme(ui)->accent, ui_theme(ui)->bg);
}

static void draw_main(void)
{
    ui_clear(ui);
    ui_statusbar_top(ui, "WiFi");
    draw_header();
    ui_list_draw(ui, &s_list);

    char hint[56];
    if (duneos_input_has_keyboard(&s_dev.topo))
        wifi_keys_hint(hint, sizeof(hint), ui_hint_cols(s_sw, ui_theme(ui)->pad),
                       ctl(INPUT_INTENT_VALIDATE), SC_RESCAN, SC_DISCONNECT,
                       SC_FORGET);
    else if (menu_ctl())
        snprintf(hint, sizeof(hint), "%s=join  %s=menu  %s=quit",
                 ctl(INPUT_INTENT_VALIDATE), menu_ctl(), ctl(INPUT_INTENT_BACK));
    else
        snprintf(hint, sizeof(hint), "%s=join  %s=quit",
                 ctl(INPUT_INTENT_VALIDATE), ctl(INPUT_INTENT_BACK));
    ui_statusbar(ui, s_save_note[0] ? s_save_note : hint);
    ui_flush(ui);
}

/* A failed save leaves the list as it was, so the bar is the only place the
 * user can learn that the network will be forgotten. */
static void note_save(int rc)
{
    if (rc < 0)
        snprintf(s_save_note, sizeof(s_save_note), "Not saved: %s",
                 strerror(-rc));
    else
        s_save_note[0] = '\0';
}

static void draw_prompt(void)
{
    char t[48];
    snprintf(t, sizeof(t), "Join %s", s_join_ssid);
    ui_label(ui, 2, s_te.line.y - 10, s_sw - 4, t, UI_ALIGN_LEFT,
             ui_theme(ui)->accent, ui_theme(ui)->bg);
    ui_text_entry_draw(ui, &s_te);

    char hint[48];
    if (s_te.use_vkbd)
        snprintf(hint, sizeof(hint), "%s=move  %s=pick  %s=cancel",
                 ctl(INPUT_INTENT_NEXT), ctl(INPUT_INTENT_VALIDATE),
                 ctl(INPUT_INTENT_BACK));
    else
        snprintf(hint, sizeof(hint), "%s=ok  %s=cancel",
                 ctl(INPUT_INTENT_VALIDATE), ctl(INPUT_INTENT_BACK));
    ui_statusbar(ui, hint);
    ui_flush(ui);
}

static void draw_menu(void)
{
    ui_action_menu_draw(ui, &s_menu);
    char hint[40];
    snprintf(hint, sizeof(hint), "%s=run  %s=close",
             ctl(INPUT_INTENT_VALIDATE), ctl(INPUT_INTENT_BACK));
    ui_statusbar(ui, hint);
    ui_flush(ui);
}

/* ----- actions --------------------------------------------------------------- */

static void join(const char *ssid)
{
    load_known();
    int i = find_known(ssid);
    if (i < 0) return;
    char cmd[32];
    snprintf(cmd, sizeof(cmd), "SELECT_NETWORK %d", s_kid[i]);
    send_cmd(cmd);
}

static void poll_link(void)
{
    link_t cur;
    read_link(&cur);
    if (memcmp(&cur, &s_link, sizeof(cur)) == 0) return;
    s_link = cur;
    if (s_mode == MODE_LIST) {
        build_rows();
        draw_main();
    }
}

/* Blocking scan wait: SCAN_RESULTS then poll the reply file for a fresh seq. ESC
 * still exits during the wait; the send retries in case the daemon just launched
 * and its mailbox wasn't up yet. */
static uint64_t now_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000u + (uint64_t)tv.tv_usec / 1000u;
}

static void rescan(void)
{
    int old_seq = wpa_client_reply_seq();
    int sent = send_cmd("SCAN_RESULTS") == 0;

    ui_message(ui, "WiFi", "Scanning...");
    ui_flush(ui);

    uint64_t deadline    = now_ms() + SCAN_WAIT_MS;
    uint64_t next_resend = 0;
    while (now_ms() < deadline) {
        if (!sent && now_ms() >= next_resend) {
            sent = send_cmd("SCAN_RESULTS") == 0;
            next_resend = now_ms() + 1000;
        }

        /* One paced wait, then drain every pending input event without
         * sleeping again — key repeat must not starve the scan poll. */
        int wait_us = TICK_US;
        int ifd = duneos_input_fd(&s_dev);
        for (;;) {
            fd_set rf;
            FD_ZERO(&rf);
            FD_SET(ifd, &rf);
            struct timeval tv = { 0, wait_us };
            if (duneos_input_select(ifd + 1, &rf, &tv) <= 0) break;
            duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
            int n = duneos_input_read(&s_dev, it, INPUT_INTENT_BATCH_MAX);
            if (n < 0) break;
            for (int i = 0; i < n; i++)
                if (it[i].kind == INPUT_INTENT_BACK) quit();
            wait_us = 0;
        }

        int seq = sent ? wpa_client_reply_seq() : -1;
        if (seq >= 0 && seq != old_seq) {
            wpa_client_reply(s_reply, sizeof(s_reply));
            if (strncmp(s_reply, "FAIL", 4) == 0) break;
            int n = wpa_scan_parse(s_reply, s_bss, MAX_AP, 1);
            for (int i = 0; i < n; i++) {
                snprintf(s_ap[i].ssid, sizeof(s_ap[i].ssid), "%s", s_bss[i].ssid);
                s_ap[i].rssi = s_bss[i].rssi;
                s_ap[i].channel = s_bss[i].channel;
                s_ap[i].authmode = s_bss[i].auth != 0;
            }
            s_nap = n;
            build_rows();
            ui_list_set_items(&s_list, s_row_ptrs, s_nap);
            read_link(&s_link);
            draw_main();
            return;
        }
    }
    char hint[40];
    retry_hint(hint, sizeof(hint));
    ui_message(ui, "Scan failed", hint);
    ui_flush(ui);
}

static void start_scan(void)
{
    if (ensure_daemon() != 0) {
        char hint[40], body[64];
        retry_hint(hint, sizeof(hint));
        snprintf(body, sizeof(body), "wpa_supplicant not found\n%s", hint);
        ui_message(ui, "WiFi error", body);
        ui_flush(ui);
        return;
    }
    ask("STATUS", 2000);
    rescan();
}

/* The text entry picks the line editor or the on-screen keyboard from the
 * board's own answer about its hardware. On a keyboard board this is the same
 * single line as before; on the T-Embed the grid fills the area below it. */
static void open_prompt(const char *ssid)
{
    snprintf(s_join_ssid, sizeof(s_join_ssid), "%s", ssid);
    int top = s_bar_h + 14;
    ui_text_entry_init(&s_te, 2, top, s_sw - 4, s_sh - top - s_bar_h,
                       s_psk, s_mask, PSK_CAP, "psk ", true,
                       duneos_input_has_keyboard(&s_dev.topo),
                       ui_vkbd_backend());
    s_mode = MODE_PROMPT;
    draw_prompt();
}

/* The widget edits s_psk directly and masks only at draw time, so there is no
 * edit to reconstruct from the key that caused it. */
static void prompt_intent(const duneos_intent_t *it)
{
    switch (ui_text_entry_intent(&s_te, it)) {
    case UI_TEXT_ENTRY_CHANGED:
        draw_prompt();
        break;
    case UI_TEXT_ENTRY_SUBMIT:
        note_save(set_known(s_join_ssid, s_psk));
        join(s_join_ssid);
        s_mode = MODE_LIST;
        draw_main();
        break;
    case UI_TEXT_ENTRY_CANCEL:
        s_mode = MODE_LIST;
        draw_main();
        break;
    default:
        break;
    }
}

static void select_ap(void)
{
    if (s_nap == 0) return;
    const duneos_wifi_ap_t *ap = &s_ap[s_list.sel];

    if (s_link.w.state == AMBIENT_WIFI_UP &&
        strcmp(s_link.w.ssid, ap->ssid) == 0)
        return;                            /* already connected to it */

    load_known();
    int k = find_known(ap->ssid);
    if (k >= 0 && ap->authmode != 0 &&
        s_link.w.state == AMBIENT_WIFI_CONNECTING &&
        strcmp(s_link.w.ssid, ap->ssid) == 0) {
        /* The stored psk is already failing (daemon stuck retrying this
         * ssid) — a second Enter means "let me retype it", not "send the
         * same wrong password again". */
        open_prompt(ap->ssid);
        return;
    }
    if (k >= 0) {
        join(ap->ssid);
        draw_main();
    } else if (ap->authmode == 0) {
        note_save(set_known(ap->ssid, ""));
        join(ap->ssid);
        draw_main();
    } else {
        open_prompt(ap->ssid);
    }
}

static void forget_ap(void)
{
    if (s_nap == 0) return;
    const char *ssid = s_ap[s_list.sel].ssid;
    load_known();
    if (find_known(ssid) < 0) return;
    note_save(remove_known(ssid));
    draw_main();
    if (s_link.w.state != AMBIENT_WIFI_DOWN &&
        strcmp(s_link.w.ssid, ssid) == 0)
        send_cmd("DISCONNECT");
}

/* Offers only what would do something now: Disconnect with a link that is not
 * down, Forget on a remembered SSID. Rescan is always there — it is also the
 * retry after a failed scan or a missing daemon, when the list is empty. */
static void open_menu(void)
{
    int n = 0;
    s_acts[n++] = (ui_action_t){ ACT_RESCAN, "Rescan" };
    if (s_link.w.state != AMBIENT_WIFI_DOWN)
        s_acts[n++] = (ui_action_t){ ACT_DISCONNECT, "Disconnect" };
    if (s_nap > 0) {
        load_known();
        if (find_known(s_ap[s_list.sel].ssid) >= 0)
            s_acts[n++] = (ui_action_t){ ACT_FORGET, "Forget" };
    }

    int h = (n + 1) * UI_ACTION_MENU_ROW_H + 2 * ui_theme(ui)->pad;
    int w = s_sw / 2;
    ui_action_menu_init(&s_menu, (s_sw - w) / 2, (s_sh - h) / 2, w, h,
                        "Actions", s_acts, n);
    s_mode = MODE_MENU;
    draw_menu();
}

static void menu_intent(const duneos_intent_t *it)
{
    int r = ui_action_menu_intent(&s_menu, it);
    if (r == UI_ACTION_MENU_NONE) return;
    if (r == UI_ACTION_MENU_MOVED) {
        draw_menu();
        return;
    }

    s_mode = MODE_LIST;
    switch (r) {
    case ACT_RESCAN:
        start_scan();
        return;
    case ACT_DISCONNECT:
        send_cmd("DISCONNECT");
        break;
    case ACT_FORGET:
        forget_ap();
        break;
    default:
        break;
    }
    draw_main();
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
    s_bar_h = 8 + 2 * ui_theme(ui)->pad;
    ui_list_init(&s_list, 0, s_bar_h + 14, s_sw,
                 s_sh - (s_bar_h + 14) - s_bar_h);

    read_link(&s_link);
    start_scan();

    for (;;) {
        int ifd = duneos_input_fd(&s_dev);
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(ifd, &rf);
        struct timeval tv = { 0, TICK_US };
        if (duneos_input_select(ifd + 1, &rf, &tv) <= 0) {
            poll_link();
            ui_statusbar_top_poll(ui, "WiFi");
            continue;
        }

        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int n = duneos_input_read(&s_dev, it, INPUT_INTENT_BATCH_MAX);
        if (n <= 0) {
            /* Sticky modifiers arm/latch on RELEASE, which translates to no
             * intent — repaint the bar now instead of waiting for the next
             * idle tick. */
            ui_statusbar_top_poll(ui, "WiFi");
            continue;
        }

        for (int i = 0; i < n; i++) {
            if (s_mode == MODE_PROMPT) {
                prompt_intent(&it[i]);
                continue;
            }
            if (s_mode == MODE_MENU) {
                menu_intent(&it[i]);
                continue;
            }
            if (it[i].kind == INPUT_INTENT_MENU) {
                open_menu();
                continue;
            }

            if (s_nap > 0) {
                switch (ui_list_intent(&s_list, &it[i])) {
                case UI_LIST_MOVED:
                    ui_list_draw(ui, &s_list);
                    ui_flush(ui);
                    continue;
                case UI_LIST_SELECT:
                    select_ap();
                    continue;
                case UI_LIST_CANCEL:
                    quit();
                case UI_LIST_NONE:
                    break;
                }
            } else if (it[i].kind == INPUT_INTENT_BACK) {
                quit();
            }

            /* Letter shortcuts are the keyboard's way in; a board without one
             * reaches the same three actions through open_menu(). */
            if (it[i].kind != INPUT_INTENT_TEXT) continue;
            if (it[i].ch == SC_RESCAN)          start_scan();
            else if (it[i].ch == SC_DISCONNECT) send_cmd("DISCONNECT");
            else if (it[i].ch == SC_FORGET)     forget_ap();
        }
    }
}
