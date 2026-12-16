/*
 * audio_player — one universal audio-file player (SPEC-audio-02).
 *
 * An in-app /sd browser lists the supported files (.wav, .rtttl, .txt). On
 * select the app dispatches on the extension, confirms the choice with the
 * decoder's probe(), configures /dev/dsp (ADR 049) from the decoder's reported
 * pcm_format_t, and pumps S16 PCM in chunks — looping the short counts write()
 * returns — while polling input every <= 50 ms for BACK. The file is never
 * loaded whole: the decoder streams it through a read/seek callback pair wired
 * to the SD fd, and only one decode window plus one chunk buffer is ever live.
 *
 * Until the ADR 026 "open with" handoff lands, the app browses /sd itself;
 * `opens:` is declared for when the resolver arrives.
 */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/time.h>
#include <unistd.h>

#include "duneos/audio_decode.h"
#include "duneos/board.h"
#include "duneos/gfx.h"
#include "duneos/input.h"
#include "duneos/soundcard.h"
#include "duneos/ui.h"

extern void duneos_exit(int code);

#ifndef DUNEOS_AUDIO_DEV
#error "audio_player needs the audio capability on a board with audio.speaker"
#endif

#define MAX_FILES    64
#define PATH_LEN     160
#define NAME_LEN     48
/* 512 frames: 4 KiB at 16-bit stereo, ~12 ms at 44.1 kHz — a write blocks for
 * less than that, so input is polled well inside the 50 ms the app promises. */
#define CHUNK_FRAMES 512

static gfx_ctx_t *g;
static ui_t      *ui;
static uint16_t   s_sw, s_sh;
static int        s_bar_h;

static char        s_path[MAX_FILES][PATH_LEN];
static char        s_name[MAX_FILES][NAME_LEN];
static const char *s_name_ptr[MAX_FILES];
static int         s_nfile;
static ui_list_t   s_list;

/* interleaved S16 chunk, sized for the widest supported frame (stereo) */
static int16_t     s_pcm[CHUNK_FRAMES * 2];

/* ----- extension filter -------------------------------------------------- */

static int ends_with_ci(const char *s, const char *suffix)
{
    size_t ls = strlen(s), lx = strlen(suffix);
    if (lx > ls) return 0;
    const char *p = s + (ls - lx);
    for (size_t i = 0; i < lx; i++)
        if ((p[i] | 0x20) != (suffix[i] | 0x20)) return 0;
    return 1;
}

static const audio_decoder_ops_t *ops_for_name(const char *name)
{
    if (ends_with_ci(name, ".wav")) return &audio_wav_ops;
    if (ends_with_ci(name, ".rtttl")) return &audio_rtttl_ops;
    if (ends_with_ci(name, ".txt")) return &audio_rtttl_ops;
    return NULL;
}

/* ----- the SD fd as a decoder source ------------------------------------- */

typedef struct { int fd; } fdsrc_t;

static int fd_read(void *ctx, void *buf, size_t want, size_t *got)
{
    fdsrc_t *s = ctx;
    ssize_t n = read(s->fd, buf, want);
    if (n < 0) return -errno;
    *got = (size_t)n;
    return 0;
}

static int fd_seek(void *ctx, long off, int whence)
{
    fdsrc_t *s = ctx;
    if (lseek(s->fd, off, whence) < 0) return -errno;
    return 0;
}

/* ----- /dev/dsp from a pcm_format_t -------------------------------------- */

static int dsp_open(const pcm_format_t *fmt)
{
    int fd = open(DUNEOS_AUDIO_DEV, O_WRONLY);
    if (fd < 0) return -errno;
    int afmt = AFMT_S16_LE, ch = (int)fmt->channels, rate = (int)fmt->rate;
    if (ioctl(fd, SNDCTL_DSP_SETFMT, &afmt) != 0 ||
        ioctl(fd, SNDCTL_DSP_CHANNELS, &ch) != 0 ||
        ioctl(fd, SNDCTL_DSP_SPEED, &rate) != 0) {
        int err = errno;
        close(fd);
        return -err;
    }
    if (afmt != AFMT_S16_LE || ch != (int)fmt->channels || rate != (int)fmt->rate) {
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

/* Non-blocking poll: 1 if BACK is pending, else 0. */
static int back_pending(duneos_input_t *in, int timeout_ms)
{
    int ifd = duneos_input_fd(in);
    fd_set rf;
    FD_ZERO(&rf);
    FD_SET(ifd, &rf);
    struct timeval tv = { timeout_ms / 1000, (timeout_ms % 1000) * 1000 };
    if (duneos_input_select(ifd + 1, &rf, &tv) <= 0) return 0;
    duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
    int n = duneos_input_read(in, it, INPUT_INTENT_BATCH_MAX);
    for (int i = 0; i < n; i++)
        if (it[i].kind == INPUT_INTENT_BACK) return 1;
    return 0;
}

/* ----- browser ----------------------------------------------------------- */

static void scan_files(void)
{
    s_nfile = 0;
    DIR *d = opendir("/sd");
    if (d) {
        struct dirent *e;
        while (s_nfile < MAX_FILES && (e = readdir(d)) != NULL) {
            if (!ops_for_name(e->d_name)) continue;
            snprintf(s_path[s_nfile], PATH_LEN, "/sd/%s", e->d_name);
            snprintf(s_name[s_nfile], NAME_LEN, "%s", e->d_name);
            s_name_ptr[s_nfile] = s_name[s_nfile];
            s_nfile++;
        }
        closedir(d);
    }
    ui_list_set_items(&s_list, s_name_ptr, s_nfile);
}

static void draw_browse(void)
{
    ui_clear(ui);
    ui_titlebar(ui, "audio_player");
    if (s_nfile == 0) ui_message(ui, "No audio on /sd", "Esc=quit");
    else              ui_list_draw(ui, &s_list);
    ui_statusbar(ui, "Enter=play  Esc=quit");
    ui_flush(ui);
}

static void draw_status(const char *name, const char *state)
{
    ui_clear(ui);
    ui_titlebar(ui, name);
    ui_message(ui, state, "Esc=stop");
    ui_statusbar(ui, "Esc=stop");
    ui_flush(ui);
}

/* ----- play one file ----------------------------------------------------- */

static void play_file(duneos_input_t *in, int idx)
{
    const char *path = s_path[idx];
    const char *base = s_name[idx];

    const audio_decoder_ops_t *ops = ops_for_name(base);
    if (!ops) return;

    int fd = open(path, O_RDONLY);
    if (fd < 0) { draw_status(base, "open failed"); back_pending(in, 1000); return; }

    /* 64 bytes: enough for an RTTTL "name:defaults:" prefix (names run well
     * past 16 chars) as well as the 12-byte RIFF/WAVE magic. */
    uint8_t head[64];
    ssize_t hn = read(fd, head, sizeof(head));
    if (hn <= 0 || !ops->probe(head, (size_t)hn) || lseek(fd, 0, SEEK_SET) < 0) {
        close(fd);
        draw_status(base, "not a supported file");
        back_pending(in, 1000);
        return;
    }

    fdsrc_t src = { fd };
    audio_decoder_t dec;
    memset(&dec, 0, sizeof(dec));
    dec.ops = ops;
    dec.src.read = fd_read;
    dec.src.seek = fd_seek;
    dec.src.ctx  = &src;

    pcm_format_t fmt;
    if (ops->open(&dec, &fmt) != 0 || fmt.channels < 1 || fmt.channels > 2) {
        close(fd);
        draw_status(base, "decode error");
        back_pending(in, 1000);
        return;
    }

    int dfd = dsp_open(&fmt);
    if (dfd < 0) {
        close(fd);
        draw_status(base, "audio busy");
        back_pending(in, 1000);
        return;
    }

    draw_status(base, "playing");

    for (;;) {
        if (back_pending(in, 0)) break;
        size_t got = 0;
        int rc = ops->read_pcm(&dec, s_pcm, CHUNK_FRAMES, &got);
        if (rc < 0) break;
        if (got == 0) break;                       /* end of file */
        if (write_all(dfd, s_pcm, got * fmt.channels * sizeof(int16_t)) < 0) break;
    }

    ops->close(&dec);
    close(dfd);
    close(fd);
    draw_browse();
}

/* ----- main -------------------------------------------------------------- */

void app_main(void)
{
    g = gfx_open_mode(GFX_MODE_STREAM);
    if (!g) duneos_exit(10);
    duneos_input_t input;
    if (duneos_input_open(&input) != 0) { gfx_close(g); duneos_exit(11); }
    ui = ui_create(g);
    if (!ui) { duneos_input_close(&input); gfx_close(g); duneos_exit(10); }

    ui_size(ui, &s_sw, &s_sh);
    s_bar_h = 8 + 2 * ui_theme(ui)->pad;

    ui_list_init(&s_list, 0, s_bar_h, s_sw, s_sh - 2 * s_bar_h);
    scan_files();
    draw_browse();

    for (;;) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int n = duneos_input_read(&input, it, INPUT_INTENT_BATCH_MAX);
        if (n <= 0) continue;
        for (int i = 0; i < n; i++) {
            if (s_nfile == 0) {
                if (it[i].kind == INPUT_INTENT_BACK) goto done;
                continue;
            }
            switch (ui_list_intent(&s_list, &it[i])) {
            case UI_LIST_MOVED:  ui_list_draw(ui, &s_list); ui_flush(ui); break;
            case UI_LIST_SELECT: play_file(&input, s_list.sel); break;
            case UI_LIST_CANCEL: goto done;
            case UI_LIST_NONE:   break;
            }
        }
    }

done:
    ui_destroy(ui);
    duneos_input_close(&input);
    gfx_close(g);
    duneos_exit(0);
}
