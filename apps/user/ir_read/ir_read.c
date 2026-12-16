/*
 * ir_read — shows the last infrared frame the receiver decoded.
 *
 * Reads LIRC mode2 samples from DUNEOS_IR_DEV, cuts them into frames at the
 * TIMEOUT (or OVERFLOW) sample the kernel ends each one with, and runs the
 * NEC / RC5 / SIRC decoders on every frame. The input fd and the IR fd are
 * waited on together, so BACK is honoured whether or not a remote is talking.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/time.h>
#include <unistd.h>

#include "duneos/board.h"
#include "duneos/gfx.h"
#include "duneos/input.h"
#include "duneos/ir_decode.h"
#include "duneos/lirc_ioctl.h"

extern void duneos_exit(int code);

#ifndef DUNEOS_IR_DEV
#error "ir_read needs the ir capability on a board with an IR receiver"
#endif

/* Longest wait between two input checks (AC12: <= 200 ms). */
#define POLL_SLICE_MS 100

/* An NEC frame is 68 samples; anything longer is reported as unknown with its
 * real length, only its head is kept. */
#define FRAME_SAMPLES 128

#define TEXT_H 12
#define LINE_X 4

#define C_BG    GFX_BLACK
#define C_TEXT  GFX_RGB(220, 220, 220)
#define C_HEAD  GFX_RGB( 90, 200, 240)
#define C_OK    GFX_RGB( 40, 200,  90)
#define C_ERR   GFX_RGB(240,  90,  90)
#define C_DIM   GFX_RGB(140, 140, 140)

enum { ROW_HEAD = 0, ROW_PROTO = 2, ROW_ADDR, ROW_CMD, ROW_BITS, ROW_FLAG,
       ROW_COUNT = 8 };

typedef struct {
    gfx_ctx_t      *g;
    int             w, h;
    duneos_input_t *in;
    int             dirty;
} ui_t;

typedef struct {
    uint32_t w[FRAME_SAMPLES];
    size_t   kept;
    size_t   total;
} frame_t;

/* Stream draws land in the kernel framebuffer on a fb0 board and reach the
 * panel only at a flush: one per finished update, never per primitive. */
static void present(ui_t *u)
{
    if (!u->dirty) return;
    u->dirty = 0;
    gfx_flush(u->g);
}

static void row(ui_t *u, int r, const char *msg, uint16_t fg)
{
    u->dirty = 1;
    gfx_rect(u->g, 0, r * TEXT_H, u->w, TEXT_H, C_BG);
    gfx_text(u->g, LINE_X, r * TEXT_H + 2, msg, fg, C_BG);
}

static void bottom(ui_t *u, const char *msg)
{
    u->dirty = 1;
    gfx_rect(u->g, 0, u->h - TEXT_H, u->w, TEXT_H, C_BG);
    gfx_text(u->g, LINE_X, u->h - TEXT_H + 2, msg, C_DIM, C_BG);
}

static const char *errno_name(int e)
{
    switch (e) {
    case ENOENT: return "ENOENT";
    case EACCES: return "EACCES";
    case EBUSY:  return "EBUSY";
    case ENODEV: return "ENODEV";
    case ENOMEM: return "ENOMEM";
    case EINVAL: return "EINVAL";
    case EIO:    return "EIO";
    case EMFILE: return "EMFILE";
    default:     return "errno";
    }
}

static void draw_hint(ui_t *u)
{
    char line[64];
    snprintf(line, sizeof(line), "%s exits  %s clears",
             duneos_input_intent_label(&u->in->topo, INPUT_INTENT_BACK),
             duneos_input_intent_label(&u->in->topo, INPUT_INTENT_VALIDATE));
    bottom(u, line);
}

static void draw_count(ui_t *u, unsigned count)
{
    char line[32];
    snprintf(line, sizeof(line), "frames %u", count);
    row(u, ROW_COUNT, line, C_TEXT);
}

static void clear_result(ui_t *u)
{
    for (int r = ROW_PROTO; r <= ROW_FLAG; r++) row(u, r, "", C_TEXT);
    row(u, ROW_PROTO, "waiting for a remote", C_DIM);
}

static void draw_result(ui_t *u, const ir_frame_t *fr, int rc, size_t samples)
{
    char line[48];
    for (int r = ROW_PROTO; r <= ROW_FLAG; r++) row(u, r, "", C_TEXT);
    if (rc != 0) {
        snprintf(line, sizeof(line), "unknown (%u samples)", (unsigned)samples);
        row(u, ROW_PROTO, line, C_ERR);
        return;
    }
    row(u, ROW_PROTO, ir_proto_name(fr->proto), C_OK);
    if (fr->repeat) {
        row(u, ROW_FLAG, "REPEAT", C_HEAD);
        return;
    }
    if (fr->proto == IR_PROTO_NEC_EXT)
        snprintf(line, sizeof(line), "addr 0x%04X", fr->address);
    else
        snprintf(line, sizeof(line), "addr 0x%02X", fr->address);
    row(u, ROW_ADDR, line, C_TEXT);
    if (fr->proto == IR_PROTO_SIRC20)
        snprintf(line, sizeof(line), "cmd  0x%02X  ext 0x%02X", fr->command, fr->extended);
    else
        snprintf(line, sizeof(line), "cmd  0x%02X", fr->command);
    row(u, ROW_CMD, line, C_TEXT);
    snprintf(line, sizeof(line), "bits %u", (unsigned)fr->bits);
    row(u, ROW_BITS, line, C_TEXT);
    if (fr->proto == IR_PROTO_RC5 || fr->proto == IR_PROTO_RC5X)
        row(u, ROW_FLAG, fr->toggle ? "T=1" : "T=0", C_HEAD);
}

/* Returns 1 on BACK. VALIDATE clears the counter and the last result. */
static int handle_input(ui_t *u, unsigned *count)
{
    duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
    int n = duneos_input_read(u->in, it, INPUT_INTENT_BATCH_MAX);
    for (int i = 0; i < n; i++) {
        if (it[i].kind == INPUT_INTENT_BACK) return 1;
        if (it[i].kind == INPUT_INTENT_VALIDATE) {
            *count = 0;
            draw_count(u, *count);
            clear_result(u);
        }
    }
    return 0;
}

static void end_frame(ui_t *u, frame_t *f, unsigned *count)
{
    if (f->total == 0) return;
    ir_frame_t fr;
    int rc = ir_decode(f->w, f->kept, &fr);
    (*count)++;
    draw_result(u, &fr, rc, f->total);
    draw_count(u, *count);
    f->kept = 0;
    f->total = 0;
}

static void handle_ir(ui_t *u, int irfd, frame_t *f, unsigned *count)
{
    uint32_t buf[32];
    ssize_t got = read(irfd, buf, sizeof(buf));
    if (got <= 0) return;
    for (size_t i = 0; i < (size_t)got / sizeof(buf[0]); i++) {
        uint32_t s = buf[i];
        if (LIRC_IS_TIMEOUT(s) || LIRC_IS_OVERFLOW(s)) {
            end_frame(u, f, count);
            continue;
        }
        if (f->kept < FRAME_SAMPLES) f->w[f->kept++] = s;
        f->total++;
    }
}

void app_main(void)
{
    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_STREAM);
    if (!g) duneos_exit(10);

    duneos_input_t in;
    if (duneos_input_open(&in) != 0) { gfx_close(g); duneos_exit(11); }

    ui_t u = { .g = g, .in = &in };
    uint16_t w, h;
    gfx_get_info(g, &w, &h);
    u.w = w;
    u.h = h;
    gfx_fill(g, C_BG);
    draw_hint(&u);

    char line[64];
    int irfd = open(DUNEOS_IR_DEV, O_RDONLY | O_NONBLOCK);
    if (irfd < 0) {
        snprintf(line, sizeof(line), "open %s: %s (%d)", DUNEOS_IR_DEV,
                 errno_name(errno), errno);
        row(&u, ROW_HEAD, line, C_ERR);
    } else {
        snprintf(line, sizeof(line), "IR receiver %s", DUNEOS_IR_DEV);
        row(&u, ROW_HEAD, line, C_HEAD);
        clear_result(&u);
    }

    unsigned count = 0;
    draw_count(&u, count);
    present(&u);
    static frame_t frame;
    frame.kept = 0;
    frame.total = 0;

    int ifd = duneos_input_fd(&in);
    int quit = 0;
    while (!quit) {
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(ifd, &rf);
        int maxfd = ifd;
        if (irfd >= 0) {
            FD_SET(irfd, &rf);
            if (irfd > maxfd) maxfd = irfd;
        }
        struct timeval tv = { 0, POLL_SLICE_MS * 1000 };
        int r = duneos_input_select(maxfd + 1, &rf, &tv);
        if (r <= 0) continue;
        if (irfd >= 0 && FD_ISSET(irfd, &rf)) handle_ir(&u, irfd, &frame, &count);
        if (FD_ISSET(ifd, &rf)) quit = handle_input(&u, &count);
        present(&u);
    }

    if (irfd >= 0) close(irfd);
    duneos_input_close(&in);
    gfx_close(g);
    duneos_exit(0);
}
