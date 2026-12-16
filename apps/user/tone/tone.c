/*
 * tone — a sine tone on the board's speaker, through /dev/dsp (ADR 049).
 *
 * NAV steps the frequency, VALIDATE starts and stops the tone, BACK exits.
 * 16 kHz mono S16 at a quarter of full scale: loud enough to hear, bounded so
 * a small speaker is not driven at full swing.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/select.h>
#include <sys/time.h>
#include <unistd.h>

#include "duneos/board.h"
#include "duneos/gfx.h"
#include "duneos/input.h"
#include "duneos/soundcard.h"
#include "duneos/tone.h"

extern void duneos_exit(int code);

#ifndef DUNEOS_AUDIO_DEV
#error "tone needs the audio capability on a board with audio.speaker"
#endif

#define RATE_HZ      16000
#define AMPLITUDE    8192
/* 256 frames is 16 ms at 16 kHz: input is polled between two writes, well
 * inside the 50 ms the app promises. */
#define CHUNK_FRAMES 256
#define IDLE_POLL_MS 50

#define TEXT_H 12
#define LINE_X 4

#define C_BG    GFX_BLACK
#define C_TEXT  GFX_RGB(220, 220, 220)
#define C_HEAD  GFX_RGB( 90, 200, 240)
#define C_ON    GFX_RGB( 40, 200,  90)
#define C_ERR   GFX_RGB(240,  90,  90)
#define C_DIM   GFX_RGB(140, 140, 140)

static const uint16_t s_freqs[] = {
    100, 200, 300, 440, 600, 800, 1000, 1500, 2000, 2500, 3000, 4000,
};
#define N_FREQS ((int)(sizeof(s_freqs) / sizeof(s_freqs[0])))

typedef struct {
    gfx_ctx_t      *g;
    int             w, h;
    duneos_input_t *in;
    int             dirty;
} ui_t;

/* Stream draws land in the kernel framebuffer on a fb0 board and reach the
 * panel only at a flush: one per finished update, never per primitive. */
static void present(ui_t *u)
{
    if (!u->dirty) return;
    u->dirty = 0;
    gfx_flush(u->g);
}

static void line_at(ui_t *u, int y, const char *msg, uint16_t fg)
{
    u->dirty = 1;
    gfx_rect(u->g, 0, y, u->w, TEXT_H, C_BG);
    gfx_text(u->g, LINE_X, y + 2, msg, fg, C_BG);
}

static void draw_state(ui_t *u, int idx, int playing)
{
    char line[48];
    snprintf(line, sizeof(line), "%u Hz", (unsigned)s_freqs[idx]);
    line_at(u, 2 * TEXT_H, line, C_HEAD);
    line_at(u, 3 * TEXT_H, playing ? "playing" : "stopped",
            playing ? C_ON : C_DIM);
}

static void draw_hint(ui_t *u)
{
    const input_topology_t *t = &u->in->topo;
    const char *nav = duneos_input_intent_label(t, INPUT_INTENT_NEXT);
    const char *ok  = duneos_input_intent_label(t, INPUT_INTENT_VALIDATE);
    const char *bk  = duneos_input_intent_label(t, INPUT_INTENT_BACK);
    char line[64];
    snprintf(line, sizeof(line), "%s pitch  %s play  %s exit",
             nav ? nav : "-", ok ? ok : "-", bk ? bk : "-");
    line_at(u, u->h - TEXT_H, line, C_DIM);
}

static int dsp_open(void)
{
    int fd = open(DUNEOS_AUDIO_DEV, O_WRONLY);
    if (fd < 0) return -errno;
    int fmt = AFMT_S16_LE, ch = 1, rate = RATE_HZ;
    if (ioctl(fd, SNDCTL_DSP_SETFMT, &fmt) != 0 ||
        ioctl(fd, SNDCTL_DSP_CHANNELS, &ch) != 0 ||
        ioctl(fd, SNDCTL_DSP_SPEED, &rate) != 0) {
        int err = errno;
        close(fd);
        return -err;
    }
    if (fmt != AFMT_S16_LE || ch != 1 || rate != RATE_HZ) {
        close(fd);
        return -EINVAL;
    }
    return fd;
}

static int write_all(int fd, const int16_t *buf, size_t bytes)
{
    const uint8_t *p = (const uint8_t *)buf;
    while (bytes > 0) {
        ssize_t n = write(fd, p, bytes);
        if (n < 0) return -errno;
        p += n;
        bytes -= (size_t)n;
    }
    return 0;
}

static void wait_back(ui_t *u)
{
    for (;;) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int n = duneos_input_read(u->in, it, INPUT_INTENT_BATCH_MAX);
        if (n < 0) return;
        for (int i = 0; i < n; i++)
            if (it[i].kind == INPUT_INTENT_BACK) return;
    }
}

/* Waits up to timeout_ms for input. Returns 1 on BACK. */
static int handle_input(ui_t *u, tone_t *t, int *idx, int *playing, int timeout_ms)
{
    int ifd = duneos_input_fd(u->in);
    for (;;) {
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(ifd, &rf);
        struct timeval tv = { 0, timeout_ms * 1000 };
        if (duneos_input_select(ifd + 1, &rf, &tv) <= 0) return 0;
        timeout_ms = 0;
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int n = duneos_input_read(u->in, it, INPUT_INTENT_BATCH_MAX);
        if (n < 0) return 0;
        int moved = 0;
        for (int i = 0; i < n; i++) {
            switch (it[i].kind) {
            case INPUT_INTENT_BACK:
                return 1;
            case INPUT_INTENT_NEXT:
            case INPUT_INTENT_ALT_NEXT:
                if (*idx < N_FREQS - 1) { (*idx)++; moved = 1; }
                break;
            case INPUT_INTENT_PREV:
            case INPUT_INTENT_ALT_PREV:
                if (*idx > 0) { (*idx)--; moved = 1; }
                break;
            case INPUT_INTENT_VALIDATE:
                *playing = !*playing;
                moved = 1;
                break;
            default:
                break;
            }
        }
        if (moved) {
            tone_set_freq(t, s_freqs[*idx]);
            draw_state(u, *idx, *playing);
            present(u);
        }
    }
}

void app_main(void)
{
    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_STREAM);
    if (!g) duneos_exit(10);

    duneos_input_t in;
    if (duneos_input_open(&in) != 0) { gfx_close(g); duneos_exit(11); }
    /* No second axis to reach: every VALIDATE click must toggle the tone,
     * never be taken by the rotary's ALT latch gesture. */
    in.st.alt_latch_off = true;

    ui_t u = { .g = g, .in = &in };
    uint16_t w, h;
    gfx_get_info(g, &w, &h);
    u.w = w;
    u.h = h;
    gfx_fill(g, C_BG);
    line_at(&u, 0, "tone", C_TEXT);
    draw_hint(&u);
    present(&u);

    int fd = dsp_open();
    if (fd < 0) {
        char line[48];
        snprintf(line, sizeof(line), "open %s: %d", DUNEOS_AUDIO_DEV, fd);
        line_at(&u, 2 * TEXT_H, line, C_ERR);
        present(&u);
        wait_back(&u);
        duneos_input_close(&in);
        gfx_close(g);
        duneos_exit(12);
    }

    int idx = 3;
    int playing = 1;
    tone_t t;
    tone_init(&t, TONE_SINE, s_freqs[idx], RATE_HZ, AMPLITUDE);
    draw_state(&u, idx, playing);
    present(&u);

    int16_t buf[CHUNK_FRAMES];
    int rc = 0;
    while (!handle_input(&u, &t, &idx, &playing, playing ? 0 : IDLE_POLL_MS)) {
        if (!playing) continue;
        tone_render(&t, buf, CHUNK_FRAMES);
        rc = write_all(fd, buf, sizeof(buf));
        if (rc < 0) {
            char line[48];
            snprintf(line, sizeof(line), "write: %d", rc);
            line_at(&u, 3 * TEXT_H, line, C_ERR);
            playing = 0;
            present(&u);
        }
    }

    close(fd);
    duneos_input_close(&in);
    gfx_close(g);
    duneos_exit(rc < 0 ? 13 : 0);
}
