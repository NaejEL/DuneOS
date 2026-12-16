/*
 * tvbgone — universal IR power-off (TV-B-Gone), T-Embed-CC1101 only.
 *
 * Unlike ir_remote, which replays a user's Flipper .ir captures off the SD
 * card, this app ships a built-in const table of consumer power-toggle codes
 * (tvbgone_model.c) and sweeps the whole set once on VALIDATE: each entry is
 * encoded with ir_encode() and write()n to DUNEOS_IR_DEV with the protocol's
 * carrier and an inter-code gap, while the panel shows per-code progress. BACK
 * stops the sweep (or exits from idle). The table and the sweep cursor live in
 * a pure, fd-free, gfx-free model unit so they are host-tested (test_tvbgone).
 *
 * Portable-input only: every control is an INPUT_INTENT_*; on-screen hints are
 * produced by duneos_input_intent_label(), never a hard-coded key name.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <unistd.h>

#include "duneos/board.h"
#include "duneos/gfx.h"
#include "duneos/input.h"
#include "duneos/ir_encode.h"
#include "duneos/lirc_ioctl.h"

#include "tvbgone_model.h"

extern void duneos_exit(int code);

#ifndef DUNEOS_IR_DEV
#error "tvbgone needs the ir capability (a board with an ir: section)"
#endif

/* Gap between codes, in microseconds. Long enough that a receiver resolves each
 * frame before the next, and it doubles as the window a BACK can abort in. */
#define GAP_US 120000L

#define TEXT_H 12
#define LINE_X 4

#define C_BG   GFX_BLACK
#define C_TEXT GFX_RGB(220, 220, 220)
#define C_HEAD GFX_RGB( 90, 200, 240)
#define C_OK   GFX_RGB( 40, 200,  90)
#define C_ERR  GFX_RGB(240,  90,  90)
#define C_DIM  GFX_RGB(140, 140, 140)
#define C_BAR  GFX_RGB( 40,  90, 160)

typedef enum { SCR_IDLE, SCR_DONE, SCR_ABORTED } screen_t;

typedef struct {
    gfx_ctx_t      *g;
    int             w, h;
    duneos_input_t *in;

    screen_t screen;
    int      sent;        /* codes transmitted in the last sweep */
    char     status[48];
    uint16_t status_fg;
} app_t;

static app_t s_app;

static void row(app_t *a, int r, const char *msg, uint16_t fg)
{
    gfx_rect(a->g, 0, r * TEXT_H, a->w, TEXT_H, C_BG);
    gfx_text(a->g, LINE_X, r * TEXT_H + 2, msg, fg, C_BG);
}

static void set_status(app_t *a, const char *msg, uint16_t fg)
{
    snprintf(a->status, sizeof(a->status), "%s", msg);
    a->status_fg = fg;
}

static void draw_hint(app_t *a, const char *msg)
{
    gfx_rect(a->g, 0, a->h - TEXT_H, a->w, TEXT_H, C_BG);
    gfx_text(a->g, LINE_X, a->h - TEXT_H + 2, msg, C_DIM, C_BG);
}

/* "<start>   <back>" using the board's own words for the two controls. */
static void draw_two_hints(app_t *a, uint8_t first)
{
    const char *l1 = duneos_input_intent_label(&a->in->topo, first);
    const char *l2 = duneos_input_intent_label(&a->in->topo, INPUT_INTENT_BACK);
    char hint[64];
    snprintf(hint, sizeof(hint), "%s  %s",
             l1 ? l1 : "", l2 ? l2 : "");
    draw_hint(a, hint);
}

static void draw_bar(app_t *a, int y, int done, int total)
{
    int bw = a->w - 2 * LINE_X;
    if (bw < 0) bw = 0;
    int fill = total > 0 ? (bw * done) / total : 0;
    gfx_rect(a->g, LINE_X, y, bw, TEXT_H, C_BG);
    if (fill > 0) gfx_rect(a->g, LINE_X, y, fill, TEXT_H, C_BAR);
}

static void draw_idle(app_t *a)
{
    gfx_fill(a->g, C_BG);
    row(a, 0, "TV-B-Gone", C_HEAD);
    char line[48];
    snprintf(line, sizeof(line), "%u power codes", (unsigned)TVBGONE_CODE_COUNT);
    row(a, 2, line, C_TEXT);
    row(a, 3, "Point the IR at the screen", C_DIM);
    if (a->status[0]) row(a, 5, a->status, a->status_fg);
    draw_two_hints(a, INPUT_INTENT_VALIDATE);
}

static void draw_sweep(app_t *a, int sent, int total, const char *label)
{
    row(a, 0, "Sweeping...", C_HEAD);
    char line[48];
    snprintf(line, sizeof(line), "%d / %d", sent, total);
    row(a, 2, line, C_TEXT);
    char nm[48];
    snprintf(nm, sizeof(nm), "%s", label ? label : "");
    row(a, 3, nm, C_OK);
    draw_bar(a, 5 * TEXT_H, sent, total);
    const char *b = duneos_input_intent_label(&a->in->topo, INPUT_INTENT_BACK);
    draw_hint(a, b ? b : "");
    gfx_flush(a->g);
}

static void draw_end(app_t *a)
{
    gfx_fill(a->g, C_BG);
    int total = (int)TVBGONE_CODE_COUNT;
    if (a->screen == SCR_DONE) {
        row(a, 0, "Done", C_HEAD);
        char line[48];
        snprintf(line, sizeof(line), "%d codes sent", a->sent);
        row(a, 2, line, C_OK);
    } else {
        row(a, 0, "Stopped", C_HEAD);
        char line[48];
        snprintf(line, sizeof(line), "stopped at %d / %d", a->sent, total);
        row(a, 2, line, C_ERR);
    }
    draw_two_hints(a, INPUT_INTENT_VALIDATE);
}

static void draw(app_t *a)
{
    if (a->screen == SCR_IDLE) draw_idle(a);
    else                       draw_end(a);
}

/* Blocks up to gap_us for input; returns 1 when a BACK arrived, else 0. */
static int wait_or_abort(app_t *a, long gap_us)
{
    int ifd = duneos_input_fd(a->in);
    fd_set rf;
    FD_ZERO(&rf);
    FD_SET(ifd, &rf);
    struct timeval tv = { 0, gap_us };
    if (duneos_input_select(ifd + 1, &rf, &tv) <= 0) return 0;

    duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
    int n = duneos_input_read(a->in, it, INPUT_INTENT_BATCH_MAX);
    if (n < 0) return 0;
    for (int i = 0; i < n; i++)
        if (it[i].kind == INPUT_INTENT_BACK) return 1;
    return 0;
}

/* Runs one full sweep. Opens DUNEOS_IR_DEV once for the whole set, setting the
 * carrier and duty per code (RC5 is 36 kHz, the rest 38 kHz). Leaves a->sent at
 * the number of codes transmitted and a->screen at DONE or ABORTED. */
static void run_sweep(app_t *a)
{
    int fd = open(DUNEOS_IR_DEV, O_WRONLY);
    if (fd < 0) {
        a->screen = SCR_IDLE;
        set_status(a, "open lirc0 failed", C_ERR);
        return;
    }

    tvbgone_sweep_t sw;
    tvbgone_sweep_init(&sw, (int)TVBGONE_CODE_COUNT);

    int total   = (int)TVBGONE_CODE_COUNT;
    int aborted = 0;

    gfx_fill(a->g, C_BG);
    while (!tvbgone_sweep_done(&sw)) {
        int idx = tvbgone_sweep_current(&sw);
        const tvbgone_code_t *code = &TVBGONE_CODES[idx];

        uint32_t words[IR_ENCODE_MAX_WORDS];
        int wn = ir_encode(&code->frame, words, IR_ENCODE_MAX_WORDS);
        if (wn > 0) {
            uint32_t carrier = tvbgone_carrier_hz(code->frame.proto);
            uint32_t duty    = tvbgone_duty_pct(code->frame.proto);
            ioctl(fd, LIRC_SET_SEND_CARRIER, &carrier);
            ioctl(fd, LIRC_SET_SEND_DUTY_CYCLE, &duty);
            write(fd, words, (size_t)wn * sizeof(words[0]));
        }

        tvbgone_sweep_advance(&sw);
        draw_sweep(a, tvbgone_sweep_sent(&sw), total, code->label);

        if (wait_or_abort(a, GAP_US)) { aborted = 1; break; }
    }

    close(fd);
    a->sent   = tvbgone_sweep_sent(&sw);
    a->screen = aborted ? SCR_ABORTED : SCR_DONE;
}

/* Returns 1 to quit. */
static int on_intent(app_t *a, uint8_t kind)
{
    switch (kind) {
    case INPUT_INTENT_VALIDATE:
        a->status[0] = '\0';
        run_sweep(a);
        break;
    case INPUT_INTENT_BACK:
        return 1;
    default:
        break;
    }
    return 0;
}

void app_main(void)
{
    app_t *a = &s_app;

    a->g = gfx_open_mode(GFX_MODE_STREAM);
    if (!a->g) duneos_exit(10);

    duneos_input_t in;
    if (duneos_input_open(&in) != 0) { gfx_close(a->g); duneos_exit(11); }
    a->in = &in;

    uint16_t w, h;
    gfx_get_info(a->g, &w, &h);
    a->w = w;
    a->h = h;
    a->screen = SCR_IDLE;

    draw(a);
    gfx_flush(a->g);

    int quit = 0;
    while (!quit) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int n = duneos_input_read(a->in, it, INPUT_INTENT_BATCH_MAX);
        if (n < 0) break;
        bool dirty = false;
        for (int i = 0; i < n; i++) {
            if (on_intent(a, it[i].kind)) { quit = 1; break; }
            dirty = true;
        }
        if (dirty && !quit) {
            draw(a);
            gfx_flush(a->g);
        }
    }

    duneos_input_close(&in);
    gfx_close(a->g);
    duneos_exit(0);
}
