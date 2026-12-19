/*
 * ir_remote — browse Flipper .ir remotes on the SD card and transmit a button.
 *
 * Two screens, driven by input intents only (no raw KEY_*): a list of the .ir
 * files found under /sd/ir then /sd, and the named buttons of the one picked.
 * VALIDATE on a button opens DUNEOS_IR_DEV, sets the record's carrier and duty,
 * and write()s the encoded mode2 words; BACK steps back a screen, or exits from
 * the file list. Encoding and parsing are the pure SDK pieces (sdk/ir).
 */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "duneos/board.h"
#include "duneos/gfx.h"
#include "duneos/input.h"
#include "duneos/ir_encode.h"
#include "duneos/ir_file.h"
#include "duneos/lirc_ioctl.h"

extern void duneos_exit(int code);

#ifndef DUNEOS_IR_DEV
#error "ir_remote needs the ir capability (a board with an ir: section)"
#endif

#define MAX_FILES     48
#define PATH_MAX_LEN  96
#define MAX_RECORDS   48
#define READ_BUF      1024
#define WORD_MAX      1024

#define TEXT_H 12
#define LINE_X 4
#define ROWS   16

#define C_BG   GFX_BLACK
#define C_TEXT GFX_RGB(220, 220, 220)
#define C_HEAD GFX_RGB( 90, 200, 240)
#define C_SEL  GFX_RGB( 20,  60, 110)
#define C_OK   GFX_RGB( 40, 200,  90)
#define C_ERR  GFX_RGB(240,  90,  90)
#define C_DIM  GFX_RGB(140, 140, 140)

typedef enum { SCR_FILES, SCR_BUTTONS } screen_t;

typedef struct {
    gfx_ctx_t      *g;
    int             w, h;
    duneos_input_t *in;

    char     files[MAX_FILES][PATH_MAX_LEN];
    int      nfiles;
    int      fsel;

    char             rdbuf[READ_BUF];
    uint32_t         scratch[WORD_MAX];
    uint32_t         pool[WORD_MAX];
    size_t           pool_n;
    ir_file_record_t recs[MAX_RECORDS];
    int              nrecs;
    int              bsel;

    screen_t screen;
    char     status[48];
    uint16_t status_fg;
} app_t;

static app_t s_app;

static void row(app_t *a, int r, const char *msg, uint16_t fg, uint16_t bg)
{
    gfx_rect(a->g, 0, r * TEXT_H, a->w, TEXT_H, bg);
    gfx_text(a->g, LINE_X, r * TEXT_H + 2, msg, fg, bg);
}

static void set_status(app_t *a, const char *msg, uint16_t fg)
{
    snprintf(a->status, sizeof(a->status), "%s", msg);
    a->status_fg = fg;
}

/* The filename past the last '/', for the file list. */
static const char *basename_of(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

/* strcasecmp is not in the kernel export table (LOADER-01). */
static int ascii_casecmp(const char *a, const char *b)
{
    for (;; a++, b++) {
        int ca = (unsigned char)*a, cb = (unsigned char)*b;
        if (ca >= 'A' && ca <= 'Z') ca += 'a' - 'A';
        if (cb >= 'A' && cb <= 'Z') cb += 'a' - 'A';
        if (ca != cb) return ca - cb;
        if (ca == 0) return 0;
    }
}

static bool has_ir_ext(const char *name)
{
    size_t n = strlen(name);
    return n > 3 && ascii_casecmp(name + n - 3, ".ir") == 0;
}

static void scan_dir(app_t *a, const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while (a->nfiles < MAX_FILES && (e = readdir(d)) != NULL) {
        if (!has_ir_ext(e->d_name)) continue;
        char path[PATH_MAX_LEN];
        int len = snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        if (len <= 0 || len >= (int)sizeof(path)) continue;
        /* Skip a file already found in the earlier (higher-priority) dir. */
        bool dup = false;
        for (int i = 0; i < a->nfiles; i++)
            if (ascii_casecmp(basename_of(a->files[i]), e->d_name) == 0) dup = true;
        if (dup) continue;
        snprintf(a->files[a->nfiles], PATH_MAX_LEN, "%s", path);
        a->nfiles++;
    }
    closedir(d);
}

static void scan_files(app_t *a)
{
    a->nfiles = 0;
    scan_dir(a, "/sd/ir");
    scan_dir(a, "/sd");
}

static int file_read(void *ctx, void *buf, size_t cap)
{
    ssize_t got = read(*(int *)ctx, buf, cap);
    return got < 0 ? -errno : (int)got;
}

static int load_file(app_t *a, const char *path)
{
    a->nrecs = 0;
    a->pool_n = 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;

    ir_reader_t rd;
    if (ir_reader_init(&rd, file_read, &fd, a->rdbuf, sizeof(a->rdbuf),
                       a->scratch, WORD_MAX) != 0) {
        close(fd);
        return -1;
    }
    ir_file_record_t rec;
    int rc;
    while ((rc = ir_reader_next(&rd, &rec)) > 0) {
        if (a->nrecs >= MAX_RECORDS) { rc = -E2BIG; break; }
        ir_file_record_t *dst = &a->recs[a->nrecs];
        *dst = rec;
        if (rec.type == IR_FILE_RAW) {
            dst->raw = NULL;
            dst->sendable = false;
            if (rec.sendable && a->pool_n + rec.raw_n <= WORD_MAX) {
                /* the reader reuses its array: keep this waveform in the pool */
                dst->raw = a->pool + a->pool_n;
                memcpy(a->pool + a->pool_n, rec.raw, rec.raw_n * sizeof(uint32_t));
                a->pool_n += rec.raw_n;
                dst->sendable = true;
            }
        }
        a->nrecs++;
    }
    close(fd);
    return rc < 0 ? rc : 0;
}

/* Builds the mode2 words for a record. Returns the word count or -errno. */
static int build_words(const ir_file_record_t *rec, uint32_t *words, size_t cap)
{
    if (!rec->sendable) return -ENOTSUP;
    if (rec->type == IR_FILE_PARSED)
        return ir_encode(&rec->frame, words, cap);
    return ir_encode_raw(rec->raw, rec->raw_n, words, cap);
}

static void transmit(app_t *a, const ir_file_record_t *rec)
{
    static uint32_t words[WORD_MAX];
    int n = build_words(rec, words, WORD_MAX);
    if (n < 0) {
        set_status(a, n == -ENOTSUP ? "unsupported protocol" : "encode failed",
                   C_ERR);
        return;
    }

    int fd = open(DUNEOS_IR_DEV, O_WRONLY);
    if (fd < 0) { set_status(a, "open lirc0 failed", C_ERR); return; }

    uint32_t carrier = rec->carrier_hz, duty = rec->duty_pct;
    ioctl(fd, LIRC_SET_SEND_CARRIER, &carrier);
    ioctl(fd, LIRC_SET_SEND_DUTY_CYCLE, &duty);

    ssize_t wr = write(fd, words, (size_t)n * sizeof(words[0]));
    close(fd);

    if (wr == (ssize_t)((size_t)n * sizeof(words[0])))
        set_status(a, "sent", C_OK);
    else
        set_status(a, "write failed", C_ERR);
}

static void draw_hint(app_t *a, const char *msg)
{
    gfx_rect(a->g, 0, a->h - TEXT_H, a->w, TEXT_H, C_BG);
    gfx_text(a->g, LINE_X, a->h - TEXT_H + 2, msg, C_DIM, C_BG);
}

/* A scrolling window of `count` items around `sel`, label(i) per row. */
static void draw_list(app_t *a, const char *title, int count, int sel,
                      const char *(*label)(app_t *, int, char *, size_t))
{
    gfx_fill(a->g, C_BG);
    row(a, 0, title, C_HEAD, C_BG);

    int visible = ROWS - 3;
    int top = 0;
    if (sel >= visible) top = sel - visible + 1;

    for (int i = 0; i < visible; i++) {
        int idx = top + i;
        int r = 2 + i;
        if (idx >= count) { row(a, r, "", C_TEXT, C_BG); continue; }
        char buf[PATH_MAX_LEN];
        const char *txt = label(a, idx, buf, sizeof(buf));
        uint16_t bg = idx == sel ? C_SEL : C_BG;
        row(a, r, txt, C_TEXT, bg);
    }

    if (a->status[0]) {
        gfx_rect(a->g, 0, (ROWS - 2) * TEXT_H, a->w, TEXT_H, C_BG);
        gfx_text(a->g, LINE_X, (ROWS - 2) * TEXT_H + 2, a->status, a->status_fg,
                 C_BG);
    }

    char hint[64];
    snprintf(hint, sizeof(hint), "%s  %s  %s",
             duneos_input_intent_label(&a->in->topo, INPUT_INTENT_PREV),
             duneos_input_intent_label(&a->in->topo, INPUT_INTENT_VALIDATE),
             duneos_input_intent_label(&a->in->topo, INPUT_INTENT_BACK));
    draw_hint(a, hint);
}

static const char *file_label(app_t *a, int i, char *buf, size_t cap)
{
    snprintf(buf, cap, "%s", basename_of(a->files[i]));
    return buf;
}

static const char *button_label(app_t *a, int i, char *buf, size_t cap)
{
    const ir_file_record_t *rec = &a->recs[i];
    const char *proto = rec->type == IR_FILE_RAW ? "raw" : rec->protocol;
    snprintf(buf, cap, "%s  (%s%s)", rec->name, proto,
             rec->sendable ? "" : " x");
    return buf;
}

static void draw(app_t *a)
{
    if (a->screen == SCR_FILES) {
        if (a->nfiles == 0) {
            gfx_fill(a->g, C_BG);
            row(a, 0, "IR remotes", C_HEAD, C_BG);
            row(a, 2, "no .ir files on /sd", C_DIM, C_BG);
            draw_hint(a, duneos_input_intent_label(&a->in->topo,
                                                   INPUT_INTENT_BACK));
            return;
        }
        draw_list(a, "IR remotes", a->nfiles, a->fsel, file_label);
    } else {
        char title[PATH_MAX_LEN];
        snprintf(title, sizeof(title), "%s", basename_of(a->files[a->fsel]));
        draw_list(a, title, a->nrecs, a->bsel, button_label);
    }
}

/* Returns 1 to quit. */
static int on_intent(app_t *a, uint8_t kind)
{
    if (a->screen == SCR_FILES) {
        switch (kind) {
        case INPUT_INTENT_PREV:
            if (a->fsel > 0) a->fsel--;
            break;
        case INPUT_INTENT_NEXT:
            if (a->fsel + 1 < a->nfiles) a->fsel++;
            break;
        case INPUT_INTENT_VALIDATE:
            if (a->nfiles == 0) break;
            a->status[0] = '\0';
            if (load_file(a, a->files[a->fsel]) != 0) {
                set_status(a, "parse failed", C_ERR);
            } else {
                a->bsel = 0;
                a->screen = SCR_BUTTONS;
            }
            break;
        case INPUT_INTENT_BACK:
            return 1;
        default:
            break;
        }
    } else {
        switch (kind) {
        case INPUT_INTENT_PREV:
            if (a->bsel > 0) a->bsel--;
            break;
        case INPUT_INTENT_NEXT:
            if (a->bsel + 1 < a->nrecs) a->bsel++;
            break;
        case INPUT_INTENT_VALIDATE:
            if (a->nrecs > 0) transmit(a, &a->recs[a->bsel]);
            break;
        case INPUT_INTENT_BACK:
            a->status[0] = '\0';
            a->screen = SCR_FILES;
            break;
        default:
            break;
        }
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
    a->screen = SCR_FILES;

    scan_files(a);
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
