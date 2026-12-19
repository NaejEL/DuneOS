/*
 * subghz — the screens. The Flipper-style menu: Read, Read RAW, Saved, Frequency
 * Analyzer, Spectrum, Add Manually, Settings.
 *
 * Read listens on one frequency, or hops through a short list while nothing is
 * heard, gates the demodulator's noise on the chip's RSSI and decodes a static
 * remote (sub_proto) from the samples: a decoded key is saved as a Key file. Read
 * RAW records the gated samples as they are. Both save under a name typed with
 * ui_text_entry. Saved lists the files, sends, shows, renames and deletes them.
 * The Analyzer finds the strongest frequency of a list and can hand it to Read or
 * Read RAW; Spectrum sweeps a span. Add Manually builds a Key file from a
 * protocol, a frequency and a key typed in hex.
 *
 * The frequency a transmission goes out on is shown and confirmed before it is
 * sent. A rolling code (KeeLoq-shaped) is only ever labelled: no key is shown or
 * saved, no frame is built, and replaying its RAW capture needs an explicit
 * second confirmation after one sentence of risk. Local radio rules are the
 * operator's responsibility.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <unistd.h>

#include "duneos/gfx.h"
#include "duneos/ui_action_menu.h"
#include "duneos/ui_text_entry.h"
#include "sg.h"

#define LINE_H          14
#define LINEBUF         72
#define MAX_FREQ_ROWS   40
#define READ_WINDOW     2048u
#define READ_TRY_STEP   24u
#define GATE_HOLD_US    300000u
#define GATE_PRE_US     8000u
#define HOP_DWELL_MS    250u
#define HOP_HOLD_MS     1500u
#define PEAK_HOLD_MS    2000u
#define DBM_FLOOR       (-120)
#define DBM_CEIL        (-20)
#define ACT_NONE        (-1)

typedef struct {
    int         rssi_dbm;
    const char *label;
} thresh_t;

static const thresh_t THRESHOLDS[] = {
    { -90, "-90 dBm" }, { -80, "-80 dBm" }, { -70, "-70 dBm" },
    { -60, "-60 dBm" }, { -50, "-50 dBm" },
};
#define THRESH_COUNT   (int)(sizeof(THRESHOLDS) / sizeof(THRESHOLDS[0]))
#define THRESH_DEFAULT 1

static const uint32_t FREQ_STEPS_HZ[] = { 1000u, 10000u, 100000u, 1000000u };
#define FREQ_STEP_COUNT (int)(sizeof(FREQ_STEPS_HZ) / sizeof(FREQ_STEPS_HZ[0]))
#define FREQ_MIN_HZ     300000000u
#define FREQ_MAX_HZ     928000000u

typedef struct {
    uint32_t     hz;
    sub_preset_t preset;
    int          thresh;
    bool         hop;
} rxcfg_t;

static rxcfg_t s_read_cfg = { FREQ_DEFAULT_HZ, PRESET_DEFAULT, THRESH_DEFAULT, false };
static rxcfg_t s_raw_cfg  = { FREQ_DEFAULT_HZ, PRESET_DEFAULT, THRESH_DEFAULT, false };

static ui_t           *g_ui;
static duneos_input_t *g_in;
static int             g_sw, g_sh, g_bar;
static gfx_ctx_t      *g_gfx;

/* ----- small helpers ------------------------------------------------------- */

static void row(int y, const char *s)
{
    ui_label(g_ui, 4, y, g_sw - 8, s, UI_ALIGN_LEFT, ui_theme(g_ui)->fg, ui_theme(g_ui)->bg);
}

static int line_y(int k)
{
    return g_bar + 4 + k * LINE_H;
}

static void frame(const char *title, const char *hint)
{
    ui_clear(g_ui);
    ui_titlebar(g_ui, title);
    if (hint) ui_statusbar(g_ui, hint);
}

/* One batch of intents; the count, 0 on a timeout, -1 when the input device is
 * gone. A zero `ms` only polls. */
static int next_intents(duneos_intent_t *it, unsigned ms)
{
    int ifd = duneos_input_fd(g_in);
    fd_set rf;
    FD_ZERO(&rf);
    FD_SET(ifd, &rf);
    struct timeval tv = { (time_t)(ms / 1000u), (suseconds_t)(ms % 1000u * 1000u) };
    if (duneos_input_select(ifd + 1, &rf, &tv) <= 0) return 0;
    int n = duneos_input_read(g_in, it, INPUT_INTENT_BATCH_MAX);
    return n < 0 ? -1 : n;
}

/* 1 on VALIDATE, 0 on BACK or a dead input. */
static int wait_validate_or_back(void)
{
    for (;;) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int n = next_intents(it, 1000);
        if (n < 0) return 0;
        for (int i = 0; i < n; i++) {
            if (it[i].kind == INPUT_INTENT_VALIDATE) return 1;
            if (it[i].kind == INPUT_INTENT_BACK) return 0;
        }
    }
}

static void notice(const char *title, const char *l1, const char *l2)
{
    frame(title, "Back");
    row(line_y(0), l1);
    if (l2) row(line_y(1), l2);
    ui_flush(g_ui);
    for (;;) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int n = next_intents(it, 1000);
        if (n < 0) return;
        for (int i = 0; i < n; i++)
            if (it[i].kind == INPUT_INTENT_BACK || it[i].kind == INPUT_INTENT_VALIDATE) return;
    }
}

static void fmt_freq(char *out, size_t cap, uint32_t hz)
{
    snprintf(out, cap, "%lu.%03lu MHz", (unsigned long)(hz / 1000000u),
             (unsigned long)(hz % 1000000u / 1000u));
}

/* A confirmation: 1 on VALIDATE, 0 on BACK. */
static int confirm(const char *title, const char *l1, const char *l2, const char *l3,
                   const char *hint)
{
    frame(title, hint);
    row(line_y(0), l1);
    if (l2) row(line_y(1), l2);
    if (l3) row(line_y(2), l3);
    ui_flush(g_ui);
    return wait_validate_or_back();
}

/* An action menu over `acts`: the chosen id, or ACT_NONE on BACK. */
static int pick_action(const char *title, const ui_action_t *acts, int n)
{
    ui_action_menu_t m;
    int mw = g_sw / 2;
    ui_action_menu_init(&m, (g_sw - mw) / 2, g_bar + 4, mw, UI_ACTION_MENU_ROW_H * (n + 1) + 8,
                        title, acts, n);
    ui_action_menu_draw(g_ui, &m);
    ui_flush(g_ui);
    for (;;) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int cnt = next_intents(it, 1000);
        if (cnt < 0) return ACT_NONE;
        for (int i = 0; i < cnt; i++) {
            int r = ui_action_menu_intent(&m, &it[i]);
            if (r == UI_ACTION_MENU_MOVED) {
                ui_action_menu_draw(g_ui, &m);
                ui_flush(g_ui);
            } else if (r == UI_ACTION_MENU_CANCEL) {
                return ACT_NONE;
            } else if (r >= 0) {
                return r;
            }
        }
    }
}

/* The line editor or on-screen keyboard, prefilled. 1 and the text in `buf` on
 * submit, 0 on cancel. */
static int ask_name(const char *prompt, const char *initial, char *buf, int cap)
{
    ui_text_entry_t te;
    int top = g_bar + 14;
    ui_text_entry_init(&te, 2, top, g_sw - 4, g_sh - top - g_bar, buf, NULL, cap, prompt,
                       false, duneos_input_has_keyboard(&g_in->topo), ui_vkbd_backend());
    ui_text_entry_prefill(&te, initial);
    for (;;) {
        frame("name", NULL);
        ui_text_entry_draw(g_ui, &te);
        ui_flush(g_ui);
        int redraw = 0;
        while (!redraw) {
            duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
            int n = next_intents(it, 1000);
            if (n < 0) return 0;
            for (int i = 0; i < n; i++) {
                switch (ui_text_entry_intent(&te, &it[i])) {
                case UI_TEXT_ENTRY_SUBMIT: return 1;
                case UI_TEXT_ENTRY_CANCEL: return 0;
                case UI_TEXT_ENTRY_CHANGED: redraw = 1; break;
                default: break;
                }
            }
        }
    }
}

/* Names and saves one file: the default name is proposed, a name in use or an
 * invalid one is refused and asked again. 1 when saved, 0 when cancelled. */
static int save_with_name(const char *prefix, const sub_meta_t *m, size_t n)
{
    char name[SUB_NAME_MAX + 1];
    int rc = sub_name_pick_default(prefix, sg_name_taken, NULL, name, sizeof(name));
    if (rc < 0) {
        notice("save", "no free name left", NULL);
        return 0;
    }
    for (;;) {
        char entered[SUB_NAME_MAX + 1];
        if (!ask_name("name ", name, entered, sizeof(entered))) return 0;
        rc = sg_save_named(entered, m, n);
        if (rc == 0) {
            char line[LINEBUF];
            snprintf(line, sizeof(line), "saved %s.sub", entered);
            notice("saved", line, NULL);
            return 1;
        }
        if (rc == -EEXIST) notice("save", "that name is taken", NULL);
        else if (rc == -EINVAL) notice("save", "use letters, digits, _ and -", NULL);
        else {
            char line[LINEBUF];
            snprintf(line, sizeof(line), "save failed: %d", rc);
            notice("save", line, NULL);
            return 0;
        }
        snprintf(name, sizeof(name), "%s", entered);
    }
}

/* ----- frequency choice -------------------------------------------------- */

/* Free entry: PREV/NEXT step it, OK changes the step, BACK accepts. */
static uint32_t freq_edit(uint32_t hz)
{
    int step = 1;
    for (;;) {
        char line[LINEBUF], fq[24];
        fmt_freq(fq, sizeof(fq), hz);
        frame("frequency", "Turn:tune OK:step Back:done");
        row(line_y(0), fq);
        snprintf(line, sizeof(line), "step %lu kHz", (unsigned long)(FREQ_STEPS_HZ[step] / 1000u));
        row(line_y(1), line);
        ui_flush(g_ui);

        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int cnt = next_intents(it, 1000);
        if (cnt < 0) return hz;
        for (int i = 0; i < cnt; i++) {
            uint32_t d = FREQ_STEPS_HZ[step];
            if (it[i].kind == INPUT_INTENT_BACK) return hz;
            if (it[i].kind == INPUT_INTENT_VALIDATE) step = (step + 1) % FREQ_STEP_COUNT;
            if (it[i].kind == INPUT_INTENT_NEXT && hz + d <= FREQ_MAX_HZ) hz += d;
            if (it[i].kind == INPUT_INTENT_PREV && hz >= FREQ_MIN_HZ + d) hz -= d;
        }
        while (!sg_in_chip_band(hz) && hz < FREQ_MAX_HZ) hz += 1000u;
    }
}

/* The list of frequencies, then "Enter manually". Returns the new frequency, or
 * `hz` when cancelled. */
SCREEN static uint32_t freq_pick(uint32_t hz)
{
    static char labels[MAX_FREQ_ROWS][20];
    const char *items[MAX_FREQ_ROWS];
    int n = (int)sub_freq_count();
    if (n > MAX_FREQ_ROWS - 1) n = MAX_FREQ_ROWS - 1;
    int sel = n;
    for (int i = 0; i < n; i++) {
        fmt_freq(labels[i], sizeof(labels[i]), sub_freq_at((size_t)i));
        items[i] = labels[i];
        if (sub_freq_at((size_t)i) == hz) sel = i;
    }
    snprintf(labels[n], sizeof(labels[n]), "Enter manually");
    items[n] = labels[n];

    ui_list_t list;
    ui_list_init(&list, 0, g_bar + 2, g_sw, g_sh - 2 * g_bar - 2);
    ui_list_set_items(&list, items, n + 1);
    list.sel = sel;
    for (;;) {
        frame("frequency", "OK: choose   Back");
        ui_list_draw(g_ui, &list);
        ui_flush(g_ui);
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int cnt = next_intents(it, 1000);
        if (cnt < 0) return hz;
        for (int i = 0; i < cnt; i++) {
            ui_list_event_t ev = ui_list_intent(&list, &it[i]);
            if (ev == UI_LIST_CANCEL) return hz;
            if (ev == UI_LIST_SELECT) {
                if (list.sel == n) return freq_edit(hz);
                return sub_freq_at((size_t)list.sel);
            }
        }
    }
}

/* ----- the receive menu shared by Read and Read RAW ----------------------- */

enum { ROW_FREQ, ROW_PRESET, ROW_THRESH, ROW_HOP, ROW_START };
#define ROW_LEN 40

static void draw_rx_menu(ui_list_t *list, const char *title, const rxcfg_t *c, bool decode)
{
    static char rows[5][ROW_LEN];
    const char *items[5];
    int n = 0;
    char fq[24];
    fmt_freq(fq, sizeof(fq), c->hz);
    if (decode && c->hop) snprintf(rows[ROW_FREQ], ROW_LEN, "Freq: hopping");
    else snprintf(rows[ROW_FREQ], ROW_LEN, "Freq: %s", fq);
    snprintf(rows[ROW_PRESET], ROW_LEN, "Preset: %s", sub_preset_short(c->preset));
    snprintf(rows[ROW_THRESH], ROW_LEN, "RSSI min: %s", THRESHOLDS[c->thresh].label);
    snprintf(rows[ROW_HOP], ROW_LEN, "Hop: %s", c->hop ? "on" : "off");
    snprintf(rows[ROW_START], ROW_LEN, decode ? "Start reading" : "Start recording");
    for (int r = ROW_FREQ; r <= ROW_START; r++) {
        if (r == ROW_HOP && !decode) continue;
        items[n++] = rows[r];
    }
    ui_list_set_items(list, items, n);
    frame(title, "OK: change / start   Back");
    ui_list_draw(g_ui, list);
    ui_flush(g_ui);
}

/* Which row the list's selection is, hop being absent from Read RAW. */
static int row_of(int sel, bool decode)
{
    if (!decode && sel >= ROW_HOP) return sel + 1;
    return sel;
}

/* The words kept while recording: the gate drops the noise, the capture merges
 * what is left into signed runs. Returns 1 when the user chose to stop and
 * save, 0 for discard or a dead input. */
static int raw_listen(rx_t *rx, const rxcfg_t *c)
{
    char line[LINEBUF], fq[24];
    fmt_freq(fq, sizeof(fq), rx->hz);
    frame("recording", "OK: stop   Back: discard");
    snprintf(line, sizeof(line), "%s  %s  >= %s", fq, sub_preset_short(c->preset),
             THRESHOLDS[c->thresh].label);
    row(line_y(0), line);
    ui_flush(g_ui);

    int ifd = duneos_input_fd(g_in);
    size_t shown_n = (size_t)-1;
    int shown_rssi = 1000;
    for (;;) {
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(ifd, &rf);
        FD_SET(rx->fd, &rf);
        int maxfd = ifd > rx->fd ? ifd : rx->fd;
        struct timeval tv = { 0, POLL_SLICE_MS * US_PER_MS };
        int r = duneos_input_select(maxfd + 1, &rf, &tv);
        rx_poll_rssi(rx);
        rx_drain(rx);
        if (rx->cap.n != shown_n || rx->rssi_dbm != shown_rssi) {
            shown_n = rx->cap.n;
            shown_rssi = rx->rssi_dbm;
            snprintf(line, sizeof(line), "%u samples%s", (unsigned)shown_n,
                     rx->cap.status == SUB_CAP_FULL ? "  (full)" : "");
            row(line_y(1), line);
            snprintf(line, sizeof(line), "RSSI %d dBm  gaps %u", shown_rssi, rx->ring_overflows);
            row(line_y(2), line);
            ui_flush(g_ui);
        }
        if (r <= 0 || !FD_ISSET(ifd, &rf)) continue;

        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int cnt = duneos_input_read(g_in, it, INPUT_INTENT_BATCH_MAX);
        if (cnt < 0) return 0;
        for (int i = 0; i < cnt; i++) {
            if (it[i].kind == INPUT_INTENT_BACK) return 0;
            if (it[i].kind == INPUT_INTENT_VALIDATE) return 1;
        }
    }
}

static sub_meta_t *new_meta(uint32_t hz, sub_preset_t preset)
{
    sub_meta_t *m = calloc(1, sizeof(*m));
    if (!m) return NULL;
    m->frequency_hz = hz;
    m->preset = preset;
    m->is_raw = true;
    strcpy(m->protocol, "RAW");
    return m;
}

SCREEN static void raw_run(const rxcfg_t *c)
{
    char line[LINEBUF];
    const char *stage = "";
    rx_t *rx = malloc(sizeof(*rx));
    if (!rx) { notice("recording", "out of memory", NULL); return; }
    int rc = rx_begin(rx, c->hz, c->preset, &stage);
    if (rc < 0) {
        snprintf(line, sizeof(line), "%s failed: %d", stage, rc);
        notice("recording", line, NULL);
        free(rx);
        return;
    }
    sub_gate_init(&rx->gate, THRESHOLDS[c->thresh].rssi_dbm, GATE_HOLD_US, GATE_PRE_US);
    rx->gated = true;

    int stop = raw_listen(rx, c);
    if (!stop) { rx_end(rx); free(rx); return; }
    rx_drain(rx);
    size_t n = sub_cap_finish(&rx->cap);
    rx_end(rx);
    free(rx);

    if (n == 0) { notice("recording", "nothing heard", NULL); return; }
    snprintf(line, sizeof(line), "%u samples", (unsigned)n);
    static const ui_action_t acts[] = { { 1, "Save" }, { 2, "Discard" } };
    frame("recorded", NULL);
    row(line_y(0), line);
    ui_flush(g_ui);
    if (pick_action("Recorded", acts, 2) != 1) return;
    sub_meta_t *m = new_meta(c->hz, c->preset);
    if (!m) { notice("save", "out of memory", NULL); return; }
    save_with_name("RAW", m, n);
    free(m);
}

/* A decoded frame: its fields, then Save / Save RAW / Listen again. Returns 1
 * to listen again. */
SCREEN static int read_result(const rxcfg_t *c, uint32_t hz, const sub_decoded_t *d, size_t n)
{
    char line[LINEBUF], fq[24];
    fmt_freq(fq, sizeof(fq), hz);
    for (;;) {
        frame("decoded", NULL);
        snprintf(line, sizeof(line), "%s  %s", d->name, d->rolling ? "(rolling code)" : "");
        row(line_y(0), line);
        snprintf(line, sizeof(line), "%s  %s", fq, sub_preset_short(c->preset));
        row(line_y(1), line);
        if (d->rolling) {
            snprintf(line, sizeof(line), "%u bits, no key shown", (unsigned)d->bit);
            row(line_y(2), line);
            row(line_y(3), "A replay rarely works.");
        } else {
            snprintf(line, sizeof(line), "%u bits  TE %u us", (unsigned)d->bit, (unsigned)d->te);
            row(line_y(2), line);
            snprintf(line, sizeof(line), "Key %0*llX", (int)((d->bit + 3u) / 4u),
                     (unsigned long long)d->key);
            row(line_y(3), line);
        }
        ui_flush(g_ui);

        ui_action_t acts[4];
        int na = 0;
        if (!d->rolling) acts[na++] = (ui_action_t){ 1, "Save key" };
        acts[na++] = (ui_action_t){ 2, "Save RAW" };
        acts[na++] = (ui_action_t){ 3, "Listen again" };
        if (!wait_validate_or_back()) return 0;
        int a = pick_action("Decoded", acts, na);
        if (a == 1) {
            sub_meta_t *m = new_meta(hz, c->preset);
            if (!m) { notice("save", "out of memory", NULL); continue; }
            sub_proto_fill_meta(d, m);
            save_with_name(d->name, m, 0);
            free(m);
        } else if (a == 2) {
            sub_meta_t *m = new_meta(hz, c->preset);
            if (!m) { notice("save", "out of memory", NULL); continue; }
            save_with_name("RAW", m, n);
            free(m);
        } else if (a == 3) {
            return 1;
        }
    }
}

/* Listens (hopping if asked) until a frame decodes. Returns 1 to listen again,
 * 0 to leave. */
SCREEN static int read_session(const rxcfg_t *c)
{
    char line[LINEBUF], fq[24];
    const char *stage = "";
    rx_t *rx = malloc(sizeof(*rx));
    if (!rx) { notice("read", "out of memory", NULL); return 0; }
    sub_hop_t hop;
    sub_hop_init(&hop, HOP_DWELL_MS, HOP_HOLD_MS);
    uint32_t hz = c->hop ? sub_hop_at(0) : c->hz;
    int rc = rx_begin(rx, hz, c->preset, &stage);
    if (rc < 0) {
        snprintf(line, sizeof(line), "%s failed: %d", stage, rc);
        notice("read", line, NULL);
        free(rx);
        return 0;
    }
    int thr = THRESHOLDS[c->thresh].rssi_dbm;
    sub_gate_init(&rx->gate, thr, GATE_HOLD_US, GATE_PRE_US);
    rx->gated = true;
    sub_cap_init(&rx->cap, g_b->samples, READ_WINDOW);

    frame("read", "Back: stop");
    ui_flush(g_ui);
    int ifd = duneos_input_fd(g_in);
    size_t last_try = 0, shown_n = (size_t)-1;
    int shown_rssi = 1000;
    uint32_t shown_hz = 0;
    sub_decoded_t d;
    bool found = false;

    for (;;) {
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(ifd, &rf);
        FD_SET(rx->fd, &rf);
        int maxfd = ifd > rx->fd ? ifd : rx->fd;
        struct timeval tv = { 0, POLL_SLICE_MS * US_PER_MS };
        int r = duneos_input_select(maxfd + 1, &rf, &tv);
        bool polled = rx_poll_rssi(rx);
        rx_drain(rx);

        if (rx->cap.n >= last_try + READ_TRY_STEP) {
            last_try = rx->cap.n;
            if (sub_proto_decode(g_b->samples, rx->cap.n, &d)) { found = true; break; }
        }
        if (rx->cap.status == SUB_CAP_FULL) {
            sub_cap_init(&rx->cap, g_b->samples, READ_WINDOW);
            last_try = 0;
        }
        if (c->hop && polled && sub_hop_tick(&hop, sg_now_ms(), rx->rssi_dbm, thr)) {
            if (rx_retune(rx, sub_hop_at(hop.idx)) == 0) {
                sub_gate_init(&rx->gate, thr, GATE_HOLD_US, GATE_PRE_US);
                sub_cap_init(&rx->cap, g_b->samples, READ_WINDOW);
                last_try = 0;
            }
        }
        if (rx->rssi_dbm != shown_rssi || rx->hz != shown_hz || rx->cap.n != shown_n) {
            shown_rssi = rx->rssi_dbm;
            shown_hz = rx->hz;
            shown_n = rx->cap.n;
            fmt_freq(fq, sizeof(fq), rx->hz);
            snprintf(line, sizeof(line), "%s  %s%s", fq, sub_preset_short(c->preset),
                     c->hop ? "  hop" : "");
            row(line_y(0), line);
            snprintf(line, sizeof(line), "RSSI %d dBm  >= %s", shown_rssi, THRESHOLDS[c->thresh].label);
            row(line_y(1), line);
            snprintf(line, sizeof(line), "%u samples heard", (unsigned)shown_n);
            row(line_y(2), line);
            ui_flush(g_ui);
        }
        if (r <= 0 || !FD_ISSET(ifd, &rf)) continue;
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int cnt = duneos_input_read(g_in, it, INPUT_INTENT_BATCH_MAX);
        if (cnt < 0) break;
        bool leave = false;
        for (int i = 0; i < cnt; i++)
            if (it[i].kind == INPUT_INTENT_BACK) leave = true;
        if (leave) break;
    }

    uint32_t at_hz = rx->hz;
    size_t n = rx->cap.n;
    rx_end(rx);
    free(rx);
    if (!found) return 0;
    return read_result(c, at_hz, &d, n);
}

SCREEN static void rx_menu(const char *title, rxcfg_t *c, bool decode)
{
    ui_list_t list;
    ui_list_init(&list, 0, g_bar + 2, g_sw, g_sh - 2 * g_bar - 2);
    draw_rx_menu(&list, title, c, decode);
    for (;;) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int cnt = next_intents(it, 1000);
        if (cnt < 0) return;
        bool redraw = false;
        for (int i = 0; i < cnt; i++) {
            ui_list_event_t ev = ui_list_intent(&list, &it[i]);
            if (ev == UI_LIST_CANCEL) return;
            if (ev == UI_LIST_MOVED) {
                redraw = true;
            } else if (ev == UI_LIST_SELECT) {
                switch (row_of(list.sel, decode)) {
                case ROW_FREQ:   c->hz = freq_pick(c->hz); break;
                case ROW_PRESET: c->preset = (sub_preset_t)((c->preset + 1) % SUB_PRESET_COUNT); break;
                case ROW_THRESH: c->thresh = (c->thresh + 1) % THRESH_COUNT; break;
                case ROW_HOP:    c->hop = !c->hop; break;
                default:
                    if (decode) while (read_session(c)) { }
                    else raw_run(c);
                    break;
                }
                redraw = true;
            }
        }
        if (redraw) draw_rx_menu(&list, title, c, decode);
    }
}

/* ----- Saved -------------------------------------------------------------- */

static void info_screen(const char *file)
{
    char name[FILE_LEN], line[LINEBUF];
    sg_display_name(file, name, sizeof(name));
    frame(name, "Back");
    sub_meta_t *m = calloc(1, sizeof(*m));
    if (!m) { row(line_y(0), "out of memory"); ui_flush(g_ui); wait_validate_or_back(); return; }
    size_t n = 0;
    int rc = sg_read_file(file, m, &n);
    if (rc < 0) {
        snprintf(line, sizeof(line), "unreadable (%d)", rc);
        row(line_y(0), line);
    } else {
        sub_format_meta(m, line, sizeof(line));
        row(line_y(0), line);
        if (m->is_raw) {
            uint64_t total = 0;
            for (size_t i = 0; i < n; i++)
                total += (uint64_t)(g_b->samples[i] < 0 ? -g_b->samples[i] : g_b->samples[i]);
            snprintf(line, sizeof(line), "%u samples  %lu ms", (unsigned)n,
                     (unsigned long)(total / US_PER_MS));
            row(line_y(1), line);
            if (sub_is_rolling_code(g_b->samples, n)) row(line_y(2), "KeeLoq-shaped: rolling code");
        } else {
            snprintf(line, sizeof(line), "%u bits  TE %u us", (unsigned)m->bit, (unsigned)m->te);
            row(line_y(1), line);
            uint64_t key;
            if (sub_proto_is_rolling(m->protocol)) {
                row(line_y(2), "rolling code: no key");
            } else if (sub_proto_meta_key(m, &key) == 0) {
                snprintf(line, sizeof(line), "Key %0*llX", (int)((m->bit + 3u) / 4u),
                         (unsigned long long)key);
                row(line_y(2), line);
            }
        }
    }
    free(m);
    ui_flush(g_ui);
    wait_validate_or_back();
}

/* Loads, explains and sends one file once. */
SCREEN static void send_file(const char *file)
{
    char name[FILE_LEN], line[LINEBUF], fq[24];
    sg_display_name(file, name, sizeof(name));
    sub_meta_t *m = calloc(1, sizeof(*m));
    if (!m) { notice("send", "out of memory", NULL); return; }
    size_t n = 0;
    int rc = sg_read_file(file, m, &n);
    if (rc < 0) {
        snprintf(line, sizeof(line), "unreadable (%d)", rc);
        notice("send", line, NULL);
        goto out;
    }
    if (m->is_raw) {
        if (!m->replayable) { notice("send", "not replayable", NULL); goto out; }
        if (sub_is_rolling_code(g_b->samples, n)) {
            if (!confirm("rolling code", "A replay rarely works and can", "desync the original remote.",
                         "Send it anyway?", "OK: continue   Back: cancel"))
                goto out;
        }
    } else {
        uint64_t key;
        if (sub_proto_is_rolling(m->protocol)) {
            notice("send", "Rolling code: no key is sent.", NULL);
            goto out;
        }
        if (sub_proto_meta_key(m, &key) < 0) { notice("send", "the file has no key", NULL); goto out; }
        rc = sub_proto_encode(m->protocol, m->bit, key, m->te, SUB_PROTO_REPEATS, g_b->samples,
                              SUB_MAX_SAMPLES, &n);
        if (rc == -EPERM) { notice("send", "Rolling code: no key is sent.", NULL); goto out; }
        if (rc < 0) {
            snprintf(line, sizeof(line), "%s: not supported (%d)", m->protocol, rc);
            notice("send", line, NULL);
            goto out;
        }
    }
    fmt_freq(fq, sizeof(fq), m->frequency_hz);
    snprintf(line, sizeof(line), "%s  %s  %s", fq, sub_preset_short(m->preset), m->protocol);
    if (!sg_in_chip_band(m->frequency_hz)) {
        notice("send", fq, "is outside the chip's bands");
        goto out;
    }
    if (!confirm(name, "Send on", line, "Local radio rules are yours.", "OK: send   Back: cancel"))
        goto out;

    frame(name, NULL);
    snprintf(line, sizeof(line), "transmitting on %s", fq);
    row(line_y(0), line);
    ui_flush(g_ui);
    const char *stage = "";
    rc = sg_transmit(m, n, sg_power_byte(g_set.tx_power, m->frequency_hz), &stage, NULL);
    if (rc == 0) snprintf(line, sizeof(line), "sent on %s", fq);
    else snprintf(line, sizeof(line), "%s failed: %d", stage, rc);
    notice("send", line, NULL);
out:
    free(m);
}

static int rename_file(const char *file)
{
    char old[FILE_LEN], entered[SUB_NAME_MAX + 1];
    sg_display_name(file, old, sizeof(old));
    if (!ask_name("name ", old, entered, sizeof(entered))) return 0;
    int rc = sub_name_check_new(entered, sg_name_taken, NULL);
    if (rc == 0) {
        char from[PATH_LEN], to[PATH_LEN];
        sg_file_path(file, from, sizeof(from));
        rc = sub_name_path(DUNEOS_SUBGHZ_DIR, entered, to, sizeof(to));
        if (rc == 0 && rename(from, to) < 0) rc = sg_neg_errno();
    }
    if (rc == 0) return 1;
    notice("rename", rc == -EEXIST ? "that name is taken"
           : rc == -EINVAL ? "use letters, digits, _ and -" : "rename failed", NULL);
    return 0;
}

static int delete_file(const char *file)
{
    char name[FILE_LEN];
    sg_display_name(file, name, sizeof(name));
    if (!confirm("delete", name, "Delete this file?", NULL, "OK: delete   Back: keep")) return 0;
    char path[PATH_LEN];
    sg_file_path(file, path, sizeof(path));
    if (unlink(path) == 0) return 1;
    notice("delete", "delete failed", NULL);
    return 0;
}

enum { A_SEND = 1, A_INFO, A_RENAME, A_DELETE };

/* Returns 1 when the list changed. */
SCREEN static int file_actions(const char *file)
{
    static const ui_action_t acts[] = {
        { A_SEND, "Send" }, { A_INFO, "Info" }, { A_RENAME, "Rename" }, { A_DELETE, "Delete" },
    };
    char name[FILE_LEN];
    sg_display_name(file, name, sizeof(name));
    for (;;) {
        frame(name, NULL);
        ui_flush(g_ui);
        switch (pick_action(name, acts, 4)) {
        case A_SEND:   send_file(file); break;
        case A_INFO:   info_screen(file); break;
        case A_RENAME: if (rename_file(file)) return 1; break;
        case A_DELETE: if (delete_file(file)) return 1; break;
        default:       return 0;
        }
    }
}

SCREEN static void saved_screen(void)
{
    const char *items[MAX_FILES];
    ui_list_t list;
    ui_list_init(&list, 0, g_bar + 2, g_sw, g_sh - 2 * g_bar - 2);
    for (;;) {
        int rc = sg_scan();
        for (int i = 0; i < g_nfiles; i++) items[i] = g_b->files[i];
        ui_list_set_items(&list, items, g_nfiles);
        frame("saved", "OK: open   Back");
        if (rc < 0) row(line_y(0), "no /sd/subghz folder yet");
        else if (g_nfiles == 0) row(line_y(0), "no saved files in /sd/subghz");
        else ui_list_draw(g_ui, &list);
        ui_flush(g_ui);

        bool reload = false;
        while (!reload) {
            duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
            int n = next_intents(it, 1000);
            if (n < 0) return;
            for (int i = 0; i < n && !reload; i++) {
                ui_list_event_t ev = g_nfiles ? ui_list_intent(&list, &it[i]) : UI_LIST_NONE;
                if (it[i].kind == INPUT_INTENT_BACK) return;
                if (ev == UI_LIST_CANCEL) return;
                if (ev == UI_LIST_MOVED) {
                    ui_list_draw(g_ui, &list);
                    ui_flush(g_ui);
                } else if (ev == UI_LIST_SELECT) {
                    char file[FILE_LEN];
                    snprintf(file, sizeof(file), "%s", g_b->files[list.sel]);
                    file_actions(file);
                    reload = true;
                }
            }
        }
    }
}

/* ----- scanning the band: Frequency Analyzer and Spectrum ------------------ */

static int scan_up(cc1101_t *radio, uint32_t hz)
{
    cc1101_cfg_t cfg;
    sg_fill_cfg(&cfg);
    char line[LINEBUF];
    int rc = cc1101_open(radio, &cfg);
    if (rc < 0) {
        snprintf(line, sizeof(line), "open %s: %d", DUNEOS_RADIO_SPI_DEV, rc);
        notice("radio", line, NULL);
        return rc;
    }
    int sw1, sw2;
    if (sg_band_switch(hz, &sw1, &sw2) == 0) cc1101_rf_switch(radio, sw1, sw2);
    uint8_t pn = 0, ver = 0;
    if ((rc = cc1101_reset(radio)) < 0 || (rc = cc1101_read_ids(radio, &pn, &ver)) < 0 ||
        (rc = cc1101_config_rssi_scan(radio)) < 0) {
        snprintf(line, sizeof(line), "cc1101 init: %d", rc);
        notice("radio", line, NULL);
        cc1101_close(radio);
        return rc;
    }
    return 0;
}

static void scan_down(cc1101_t *radio)
{
    cc1101_strobe(radio, CC1101_SIDLE);
    cc1101_close(radio);
}

/* One reading at `hz`, the antenna switch following its band. */
static int measure_at(cc1101_t *radio, uint32_t hz, int *dbm)
{
    int sw1, sw2;
    if (sg_band_switch(hz, &sw1, &sw2) == 0) cc1101_rf_switch(radio, sw1, sw2);
    return cc1101_measure(radio, hz, dbm);
}

/* 1 when BACK (or a dead input) asks to leave; VALIDATE sets *validate. */
static int scan_input(bool *validate)
{
    duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
    int n = next_intents(it, 0);
    if (n < 0) return 1;
    for (int i = 0; i < n; i++) {
        if (it[i].kind == INPUT_INTENT_BACK) return 1;
        if (it[i].kind == INPUT_INTENT_VALIDATE && validate) *validate = true;
    }
    return 0;
}

static void draw_level_bars(const int16_t *dbm, int count, int cursor, int top, int h)
{
    const ui_theme_t *th = ui_theme(g_ui);
    int bw = g_sw / count;
    if (bw < 1) bw = 1;
    for (int i = 0; i < count; i++) {
        int v = dbm[i];
        if (v < DBM_FLOOR) v = DBM_FLOOR;
        if (v > DBM_CEIL) v = DBM_CEIL;
        int bh = (v - DBM_FLOOR) * h / (DBM_CEIL - DBM_FLOOR);
        int x = i * bw;
        gfx_rect(g_gfx, x, top, bw > 1 ? bw - 1 : 1, h - bh, th->bg);
        gfx_rect(g_gfx, x, top + h - bh, bw > 1 ? bw - 1 : 1, bh, i == cursor ? th->accent : th->fg);
    }
}

enum { AN_NONE = 0, AN_READ, AN_RAW };

/* Sweeps the frequency list and holds the strongest. OK offers "use in Read /
 * Read RAW". Returns AN_* with *hz_out. */
SCREEN static int analyzer(uint32_t *hz_out)
{
    int n = (int)sub_freq_count();
    if (n > MAX_FREQ_ROWS) n = MAX_FREQ_ROWS;
    int16_t levels[MAX_FREQ_ROWS];
    for (int i = 0; i < n; i++) levels[i] = DBM_FLOOR;
    cc1101_t radio;
    if (scan_up(&radio, sub_freq_at(0)) < 0) return AN_NONE;

    frame("analyzer", "OK: use   Back");
    ui_flush(g_ui);
    sub_peak_t peak;
    memset(&peak, 0, sizeof(peak));
    int result = AN_NONE, plot_top = line_y(3), plot_h = g_sh - g_bar - plot_top - 2;
    bool quit = false;
    while (!quit) {
        for (int i = 0; i < n && !quit; i++) {
            int dbm;
            uint32_t hz = sub_freq_at((size_t)i);
            if (measure_at(&radio, hz, &dbm) < 0) dbm = DBM_FLOOR;
            levels[i] = (int16_t)dbm;
            sub_peak_update(&peak, hz, dbm, sg_now_ms(), PEAK_HOLD_MS);
            bool validate = false;
            quit = scan_input(&validate);
            if (validate && peak.have) {
                static const ui_action_t acts[] = { { AN_READ, "Use in Read" }, { AN_RAW, "Use in Read RAW" } };
                scan_down(&radio);
                int a = pick_action("Use frequency", acts, 2);
                if (a == AN_READ || a == AN_RAW) { *hz_out = peak.hz; return a; }
                if (scan_up(&radio, hz) < 0) return AN_NONE;
                frame("analyzer", "OK: use   Back");
            }
        }
        if (quit) break;
        char line[LINEBUF], fq[24];
        fmt_freq(fq, sizeof(fq), peak.hz);
        snprintf(line, sizeof(line), "Peak %s  %d dBm", fq, peak.dbm);
        row(line_y(0), line);
        row(line_y(1), peak.dbm > -90 ? "signal" : "quiet");
        draw_level_bars(levels, n, -1, plot_top, plot_h);
        ui_flush(g_ui);
    }
    scan_down(&radio);
    return result;
}

typedef struct {
    uint32_t    lo, hi;
    const char *label;
} span_t;

static const span_t SPANS[] = {
    { 433050000u, 434790000u, "433 ISM band" },
    { 300000000u, 348000000u, "300-348 MHz" },
    { 387000000u, 464000000u, "387-464 MHz" },
    { 863000000u, 870000000u, "863-870 MHz" },
    { 902000000u, 928000000u, "902-928 MHz" },
};
#define SPAN_COUNT (int)(sizeof(SPANS) / sizeof(SPANS[0]))
#define MAX_BARS   160

SCREEN static void spectrum(void)
{
    const char *items[SPAN_COUNT];
    for (int i = 0; i < SPAN_COUNT; i++) items[i] = SPANS[i].label;
    ui_list_t list;
    ui_list_init(&list, 0, g_bar + 2, g_sw, g_sh - 2 * g_bar - 2);
    ui_list_set_items(&list, items, SPAN_COUNT);
    int pick = -1;
    while (pick < 0) {
        frame("spectrum span", "OK: sweep   Back");
        ui_list_draw(g_ui, &list);
        ui_flush(g_ui);
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int cnt = next_intents(it, 1000);
        if (cnt < 0) return;
        for (int i = 0; i < cnt && pick < 0; i++) {
            ui_list_event_t ev = ui_list_intent(&list, &it[i]);
            if (ev == UI_LIST_CANCEL) return;
            if (ev == UI_LIST_SELECT) pick = list.sel;
        }
    }
    const span_t *sp = &SPANS[pick];
    int bars = g_sw / 2;
    if (bars > MAX_BARS) bars = MAX_BARS;
    static int16_t dbm[MAX_BARS];
    for (int i = 0; i < bars; i++) dbm[i] = DBM_FLOOR;
    cc1101_t radio;
    if (scan_up(&radio, sp->lo) < 0) return;

    frame(sp->label, NULL);
    int plot_top = line_y(1), plot_h = g_sh - g_bar - plot_top - 12, cursor = bars / 2, max_i = 0;
    bool quit = false;
    while (!quit) {
        max_i = 0;
        for (int i = 0; i < bars && !quit; i++) {
            uint32_t hz = sp->lo + (uint32_t)(((uint64_t)(sp->hi - sp->lo) * (uint32_t)i) /
                                              (uint32_t)(bars - 1));
            int v;
            if (measure_at(&radio, hz, &v) < 0) v = DBM_FLOOR;
            dbm[i] = (int16_t)v;
            if (dbm[i] > dbm[max_i]) max_i = i;
            duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
            int cnt = next_intents(it, 0);
            if (cnt < 0) quit = true;
            for (int k = 0; k < cnt; k++) {
                if (it[k].kind == INPUT_INTENT_BACK) quit = true;
                if (it[k].kind == INPUT_INTENT_PREV || it[k].kind == INPUT_INTENT_ALT_PREV)
                    cursor = (cursor + bars - 1) % bars;
                if (it[k].kind == INPUT_INTENT_NEXT || it[k].kind == INPUT_INTENT_ALT_NEXT)
                    cursor = (cursor + 1) % bars;
            }
        }
        if (quit) break;
        char line[LINEBUF], a[24], b[24];
        uint32_t c = sp->lo + (uint32_t)(((uint64_t)(sp->hi - sp->lo) * (uint32_t)cursor) /
                                         (uint32_t)(bars - 1));
        uint32_t mx = sp->lo + (uint32_t)(((uint64_t)(sp->hi - sp->lo) * (uint32_t)max_i) /
                                          (uint32_t)(bars - 1));
        fmt_freq(a, sizeof(a), c);
        fmt_freq(b, sizeof(b), mx);
        snprintf(line, sizeof(line), "%s %d  max %s %d", a, dbm[cursor], b, dbm[max_i]);
        row(line_y(0), line);
        draw_level_bars(dbm, bars, cursor, plot_top, plot_h);
        ui_flush(g_ui);
    }
    scan_down(&radio);
}

/* ----- Add Manually ------------------------------------------------------- */

#define KEY_DIGITS_MAX 8

/* Hex digits one at a time: PREV/NEXT change the digit under the cursor, OK
 * moves on, BACK moves back (and leaves from the first). The top digit is held
 * to the bits the protocol has. Returns 1 with *key, 0 when cancelled. */
SCREEN static int key_edit(uint32_t bit, uint64_t *key)
{
    int digits = (int)((bit + 3u) / 4u);
    unsigned top_bits = bit % 4u ? bit % 4u : 4u;
    unsigned dig[KEY_DIGITS_MAX] = { 0 };
    int cur = 0;
    for (;;) {
        char text[KEY_DIGITS_MAX + 1], caret[KEY_DIGITS_MAX + 1];
        for (int i = 0; i < digits; i++) {
            text[i] = "0123456789ABCDEF"[dig[i]];
            caret[i] = i == cur ? '^' : ' ';
        }
        text[digits] = caret[digits] = '\0';
        frame("key", "Turn:digit OK:next Back");
        row(line_y(0), "Key (hex)");
        row(line_y(1), text);
        row(line_y(2), caret);
        ui_flush(g_ui);
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int cnt = next_intents(it, 1000);
        if (cnt < 0) return 0;
        for (int i = 0; i < cnt; i++) {
            unsigned maxv = cur == 0 ? (1u << top_bits) - 1u : 15u;
            if (it[i].kind == INPUT_INTENT_NEXT || it[i].kind == INPUT_INTENT_ALT_NEXT)
                dig[cur] = dig[cur] >= maxv ? 0 : dig[cur] + 1;
            if (it[i].kind == INPUT_INTENT_PREV || it[i].kind == INPUT_INTENT_ALT_PREV)
                dig[cur] = dig[cur] == 0 ? maxv : dig[cur] - 1;
            if (it[i].kind == INPUT_INTENT_VALIDATE && ++cur == digits) {
                uint64_t v = 0;
                for (int k = 0; k < digits; k++) v = (v << 4) | dig[k];
                *key = v;
                return 1;
            }
            if (it[i].kind == INPUT_INTENT_BACK) {
                if (cur == 0) return 0;
                cur--;
            }
        }
    }
}

SCREEN static void add_manually(void)
{
    const char *items[8];
    int np = (int)sub_proto_count();
    if (np > 8) np = 8;
    for (int i = 0; i < np; i++) items[i] = sub_proto_name((size_t)i);
    ui_list_t list;
    ui_list_init(&list, 0, g_bar + 2, g_sw, g_sh - 2 * g_bar - 2);
    ui_list_set_items(&list, items, np);
    int pick = -1;
    while (pick < 0) {
        frame("add: protocol", "OK: choose   Back");
        ui_list_draw(g_ui, &list);
        ui_flush(g_ui);
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int cnt = next_intents(it, 1000);
        if (cnt < 0) return;
        for (int i = 0; i < cnt && pick < 0; i++) {
            ui_list_event_t ev = ui_list_intent(&list, &it[i]);
            if (ev == UI_LIST_CANCEL) return;
            if (ev == UI_LIST_SELECT) pick = list.sel;
        }
    }
    const char *proto = items[pick];

    uint8_t bits[4];
    int nb = sub_proto_bits(proto, bits, sizeof(bits));
    if (nb <= 0) return;
    uint32_t bit = bits[0];
    if (nb > 1) {
        static char labels[4][12];
        ui_action_t acts[4];
        for (int i = 0; i < nb; i++) {
            snprintf(labels[i], sizeof(labels[i]), "%u bit", (unsigned)bits[i]);
            acts[i] = (ui_action_t){ (int)bits[i], labels[i] };
        }
        frame("add: bits", NULL);
        ui_flush(g_ui);
        int a = pick_action("Bits", acts, nb);
        if (a == ACT_NONE) return;
        bit = (uint32_t)a;
    }

    uint32_t hz = freq_pick(FREQ_DEFAULT_HZ);
    uint64_t key = 0;
    if (!key_edit(bit, &key)) return;

    sub_decoded_t d;
    memset(&d, 0, sizeof(d));
    snprintf(d.name, sizeof(d.name), "%s", proto);
    d.bit = bit;
    d.key = key;
    d.te = sub_proto_nominal_te(proto, bit);
    sub_meta_t *m = new_meta(hz, g_set.preset);
    if (!m) { notice("add", "out of memory", NULL); return; }
    sub_proto_fill_meta(&d, m);
    save_with_name(proto, m, 0);
    free(m);
}

/* ----- Settings ----------------------------------------------------------- */

SCREEN static void settings_screen(void)
{
    static char rows[2][ROW_LEN];
    const char *items[2] = { rows[0], rows[1] };
    ui_list_t list;
    ui_list_init(&list, 0, g_bar + 2, g_sw, g_sh - 2 * g_bar - 2);
    ui_list_set_items(&list, items, 2);
    for (;;) {
        snprintf(rows[0], ROW_LEN, "TX power: %s", sg_power_label(g_set.tx_power));
        snprintf(rows[1], ROW_LEN, "Default preset: %s", sub_preset_short(g_set.preset));
        frame("settings", "OK: change   Back");
        ui_list_draw(g_ui, &list);
        ui_flush(g_ui);
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int cnt = next_intents(it, 1000);
        if (cnt < 0) return;
        for (int i = 0; i < cnt; i++) {
            ui_list_event_t ev = ui_list_intent(&list, &it[i]);
            if (ev == UI_LIST_CANCEL) return;
            if (ev == UI_LIST_SELECT) {
                if (list.sel == 0) g_set.tx_power = (txp_t)((g_set.tx_power + 1) % TXP_COUNT);
                else g_set.preset = (sub_preset_t)((g_set.preset + 1) % SUB_PRESET_COUNT);
            }
        }
    }
}

/* ----- the menu ----------------------------------------------------------- */

enum { M_READ, M_RAW, M_SAVED, M_ANALYZER, M_SPECTRUM, M_ADD, M_SETTINGS, M_COUNT };

static void run_analyzer(void)
{
    uint32_t hz = 0;
    int a = analyzer(&hz);
    if (a == AN_READ) {
        s_read_cfg.hz = hz;
        s_read_cfg.hop = false;
        s_read_cfg.preset = g_set.preset;
        while (read_session(&s_read_cfg)) { }
    } else if (a == AN_RAW) {
        s_raw_cfg.hz = hz;
        s_raw_cfg.preset = g_set.preset;
        raw_run(&s_raw_cfg);
    }
}

void sg_ui_run(ui_t *ui, duneos_input_t *in, gfx_ctx_t *gfx)
{
    g_ui = ui;
    g_in = in;
    g_sw = ui_screen_w(ui);
    g_sh = ui_screen_h(ui);
    g_bar = 8 + 2 * ui_theme(ui)->pad;
    g_gfx = gfx;
    s_read_cfg.preset = s_raw_cfg.preset = g_set.preset;

    static const char *const ITEMS[M_COUNT] = {
        "Read", "Read RAW", "Saved", "Frequency Analyzer", "Spectrum", "Add Manually", "Settings",
    };
    ui_list_t list;
    ui_list_init(&list, 0, g_bar + 2, g_sw, g_sh - 2 * g_bar - 2);
    ui_list_set_items(&list, ITEMS, M_COUNT);
    for (;;) {
        frame("Sub-GHz", "OK: open   Back: exit");
        ui_list_draw(g_ui, &list);
        ui_flush(g_ui);
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int cnt = next_intents(it, 1000);
        if (cnt < 0) return;
        for (int i = 0; i < cnt; i++) {
            ui_list_event_t ev = ui_list_intent(&list, &it[i]);
            if (ev == UI_LIST_CANCEL) return;
            if (ev != UI_LIST_SELECT) continue;
            switch (list.sel) {
            case M_READ:     rx_menu("read", &s_read_cfg, true); break;
            case M_RAW:      rx_menu("read raw", &s_raw_cfg, false); break;
            case M_SAVED:    saved_screen(); break;
            case M_ANALYZER: run_analyzer(); break;
            case M_SPECTRUM: spectrum(); break;
            case M_ADD:      add_manually(); break;
            default:         settings_screen(); break;
            }
        }
    }
}
