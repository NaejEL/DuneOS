/*
 * infrared — learn, save and send Flipper-format remotes.
 *
 * Learn New Remote captures a button from /dev/lirc0, decodes it (one of the
 * fourteen protocols) or keeps it as a raw waveform, and appends it to a remote
 * under /sd/infrared. Saved Remotes browses that folder and its sub-folders,
 * lists a remote's buttons, sends one, and adds, renames or deletes buttons and
 * the remote itself. Files are the Flipper `.ir` format byte for byte
 * (sdk/ir/ir_file.c), so a card works in both directions.
 *
 * RAM stays bounded whatever the card holds: a folder and a remote are shown a
 * window at a time, found by rescanning (names after the last one shown,
 * buttons by index), never loaded whole. A learning session writes each button
 * straight to /sd/infrared/.learning.ir and renames it to the user's name at
 * the end, so a power cut loses at most the button being learned.
 *
 * Universal Remotes sweeps every record of one named button in Flipper's
 * universal files (/sd/infrared/assets/{tv,ac,audio,projector}.ir, fetched by
 * `dbt ir library fetch`), with a k/N counter and BACK to stop.
 *
 * `run infrared send <file.ir> <button>` and `run infrared learn <seconds>` are
 * the headless forms a board run drives without a person.
 *
 * Portable-input only: every control is an INPUT_INTENT_*, hint labels come from
 * duneos_input_intent_label().
 */

#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE   /* DT_REG and DT_DIR of <dirent.h> */
#endif

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include "duneos/board.h"
#include "duneos/gfx.h"
#include "duneos/input.h"
#include "duneos/ir_decode.h"
#include "duneos/ir_encode.h"
#include "duneos/ir_file.h"
#include "duneos/ir_learn.h"
#include "duneos/lirc_ioctl.h"
#include "duneos/ui.h"
#include "duneos/ui_action_menu.h"
#include "duneos/ui_text_entry.h"

extern void duneos_exit(int code);

#ifndef DUNEOS_IR_DEV
#error "infrared needs the ir capability (a board with an ir: section)"
#endif

#define ROOT_DIR     "/sd/infrared"
#define LEARN_FILE   ROOT_DIR "/.learning.ir"
#define WIN          12
#define ENT_NAME     (IR_FILE_NAME_MAX + 1)
#define TICK_US      100000
#define JOIN_TICK_US 20000
#define SIRC_GAP_US  30000
#define ASSETS_DIR   ROOT_DIR "/assets"
#define SWEEP_GAP_US 120000
#define ARGV_MAX     4
#ifndef DUNEOS_IR_HAS_RX
#define DUNEOS_IR_HAS_RX 1
#endif

typedef enum {
    MODE_MENU,      /* an action menu over a screen */
    MODE_LEARN,     /* waiting for a capture, or showing one */
    MODE_FILES,
    MODE_BUTTONS,
    MODE_NAME,
    MODE_MSG,
    MODE_UNI,       /* the button names of one universal file */
} mode_t_;

typedef enum {
    MC_MAIN, MC_GOT, MC_BUTTON, MC_CONFIRM, MC_UNI,
} menu_ctx_t;

enum {
    A_LEARN, A_SAVED, A_UNIVERSAL,
    A_SAVE, A_RETRY, A_TEST, A_DONE,
    A_SEND, A_RENAME, A_DELETE, A_ADD, A_RENAME_REMOTE, A_DELETE_REMOTE,
    A_YES, A_NO,
    A_U_TV, A_U_AC, A_U_AUDIO, A_U_PROJECTOR,
};

typedef enum { NAME_BUTTON, NAME_REMOTE_NEW, NAME_RENAME_BUTTON, NAME_RENAME_REMOTE } name_for_t;
typedef enum { CF_DELETE_BUTTON, CF_DELETE_REMOTE } confirm_t;

static gfx_ctx_t *g;
static ui_t *ui;
static duneos_input_t s_in;
static uint16_t s_sw, s_sh;
static int s_bar_h;

static mode_t_ s_mode, s_after_msg;
static menu_ctx_t s_mctx;
static ui_action_menu_t s_menu;
static ui_action_t s_acts[8];
static ui_list_t s_list;
static ui_text_entry_t s_te;
static char s_name_buf[ENT_NAME];
static name_for_t s_name_for;
static confirm_t s_confirm;

static char s_dir[IR_PATH_MAX];
static char s_remote[IR_PATH_MAX];
#if DUNEOS_IR_HAS_RX
static bool s_in_remote_flow;
#endif

typedef struct {
    char name[ENT_NAME];
    bool dir;
} ent_t;
static ent_t s_ent[WIN];
static char s_label[WIN][ENT_NAME + 2];
static const char *s_ptr[WIN];
static int s_nent;
static bool s_more_after, s_more_before;

static char s_bname[WIN][ENT_NAME];
static int s_bstart, s_btotal, s_bcount;

static uint32_t s_words[IR_FILE_RAW_MAX];
static uint32_t s_dur[IR_FILE_RAW_MAX];
static char s_iobuf[IR_EDIT_BUF_MIN];
static char s_edbuf[IR_EDIT_BUF_MIN];
static char s_note[56];
static char s_msg_title[24], s_msg_body[112];

static int s_txfd = -1;
static const char *s_uni_title;

/* the capture */
#if DUNEOS_IR_HAS_RX
static int s_irfd = -1;
static size_t s_wn;
static bool s_wover;
static bool s_have;
static ir_file_record_t s_cap;
static ir_frame_t s_capframe;
static int s_learned;
static ir_learn_raw_t s_raw;
static bool s_raw_open;
static uint32_t s_raw_tmo;
static uint64_t s_raw_end_us;
static uint64_t s_frame_t0_us;
#endif

static const char *ctl(uint8_t intent)
{
    const char *s = duneos_input_intent_label(&s_in.topo, intent);
    return s ? s : "?";
}

/* ----- the SD card, as the editor sees it --------------------------------- */

static int fs_open_read(void *c, const char *p)
{
    (void)c;
    int fd = open(p, O_RDONLY);
    return fd < 0 ? -errno : fd;
}
static int fs_open_write(void *c, const char *p)
{
    (void)c;
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC);
    return fd < 0 ? -errno : fd;
}
static int fs_read(void *c, int h, void *b, size_t n)
{
    (void)c;
    ssize_t k = read(h, b, n);
    return k < 0 ? -errno : (int)k;
}
static int fs_write(void *c, int h, const void *b, size_t n)
{
    (void)c;
    const char *p = b;
    while (n) {
        ssize_t k = write(h, p, n);
        if (k <= 0) return k < 0 ? -errno : -EIO;
        p += k;
        n -= (size_t)k;
    }
    return 0;
}
/* The FAT driver flushes on close, and nothing here exports fsync: close() is
 * the sync point of this sequence. */
static int fs_sync(void *c, int h) { (void)c; (void)h; return 0; }
static int fs_close(void *c, int h) { (void)c; return close(h) < 0 ? -errno : 0; }
static int fs_unlink(void *c, const char *p) { (void)c; return unlink(p) < 0 ? -errno : 0; }
static int fs_rename(void *c, const char *a, const char *b)
{
    (void)c;
    return rename(a, b) < 0 ? -errno : 0;
}

static const ir_fs_t s_fs = { NULL, fs_open_read, fs_open_write, fs_read, fs_write,
                              fs_sync, fs_close, fs_unlink, fs_rename };
static const ir_editor_t s_ed = { &s_fs, s_edbuf, sizeof(s_edbuf) };

static int rd_fd(void *ctx, void *buf, size_t cap)
{
    ssize_t n = read(*(int *)ctx, buf, cap);
    return n < 0 ? -errno : (int)n;
}

/* ----- names --------------------------------------------------------------- */

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

static int ci_cmp(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        int d = lower((unsigned char)*a) - lower((unsigned char)*b);
        if (d) return d;
    }
    int d = lower((unsigned char)*a) - lower((unsigned char)*b);
    return d ? d : strcmp(a, b);
}

static bool is_ir_name(const char *n)
{
    size_t l = strlen(n);
    return l > 3 && n[l - 3] == '.' && lower(n[l - 2]) == 'i' && lower(n[l - 1]) == 'r';
}

static bool path_join(char *out, size_t cap, const char *dir, const char *name)
{
    int n = snprintf(out, cap, "%s/%s", dir, name);
    return n > 0 && (size_t)n < cap - 4;
}

/* ----- messages and menus --------------------------------------------------- */

static void hint(const char *s)
{
    ui_statusbar(ui, s);
}

static void show_msg(const char *title, const char *body, mode_t_ after)
{
    snprintf(s_msg_title, sizeof(s_msg_title), "%s", title);
    snprintf(s_msg_body, sizeof(s_msg_body), "%s", body);
    s_after_msg = after;
    s_mode = MODE_MSG;
    ui_message(ui, s_msg_title, s_msg_body);
    char h[32];
    snprintf(h, sizeof(h), "%s=ok", ctl(INPUT_INTENT_VALIDATE));
    hint(h);
    ui_flush(ui);
}

static void err_msg(const char *what, int rc, mode_t_ after)
{
    char b[96];
    snprintf(b, sizeof(b), "%s\n%s (%d)", what, strerror(-rc), -rc);
    show_msg("Error", b, after);
}

static void draw_menu(void)
{
    ui_action_menu_draw(ui, &s_menu);
    char h[40];
    snprintf(h, sizeof(h), "%s=ok  %s=back", ctl(INPUT_INTENT_VALIDATE),
             ctl(INPUT_INTENT_BACK));
    hint(h);
    ui_flush(ui);
}

static void open_menu(menu_ctx_t ctx, const char *title, int n)
{
    int h = (n + 1) * UI_ACTION_MENU_ROW_H + 2 * ui_theme(ui)->pad;
    int w = s_sw * 3 / 4;
    ui_action_menu_init(&s_menu, (s_sw - w) / 2, (s_sh - h) / 2, w, h, title, s_acts, n);
    s_mctx = ctx;
    s_mode = MODE_MENU;
    draw_menu();
}

static void main_menu(void)
{
    ui_clear(ui);
    ui_statusbar_top(ui, "Infrared");
    int n = 0;
    if (DUNEOS_IR_HAS_RX) s_acts[n++] = (ui_action_t){ A_LEARN, "Learn New Remote" };
    s_acts[n++] = (ui_action_t){ A_SAVED, "Saved Remotes" };
    s_acts[n++] = (ui_action_t){ A_UNIVERSAL, "Universal Remotes" };
    open_menu(MC_MAIN, "Infrared", n);
}

static void confirm(confirm_t what, const char *question)
{
    s_confirm = what;
    s_acts[0] = (ui_action_t){ A_NO, "No" };
    s_acts[1] = (ui_action_t){ A_YES, "Yes" };
    ui_clear(ui);
    open_menu(MC_CONFIRM, question, 2);
}

/* ----- name entry ----------------------------------------------------------- */

static void draw_name(const char *prompt)
{
    ui_clear(ui);
    ui_statusbar_top(ui, "Infrared");
    ui_label(ui, 2, s_te.line.y - 10, s_sw - 4, prompt, UI_ALIGN_LEFT,
             ui_theme(ui)->accent, ui_theme(ui)->bg);
    ui_text_entry_draw(ui, &s_te);
    char h[48];
    snprintf(h, sizeof(h), "%s=ok  %s=cancel", ctl(INPUT_INTENT_VALIDATE),
             ctl(INPUT_INTENT_BACK));
    hint(h);
    ui_flush(ui);
}

static const char *s_prompt;

static void ask_name(name_for_t what, const char *prompt, const char *prefill)
{
    int top = s_bar_h + 14;
    s_name_for = what;
    s_prompt = prompt;
    ui_text_entry_init(&s_te, 2, top, s_sw - 4, s_sh - top - s_bar_h, s_name_buf, NULL,
                       ENT_NAME, "name ", false,
                       duneos_input_has_keyboard(&s_in.topo), ui_vkbd_backend());
    if (prefill) ui_text_entry_prefill(&s_te, prefill);
    s_mode = MODE_NAME;
    draw_name(prompt);
}

/* ----- sending --------------------------------------------------------------- */

static void send_words(const uint32_t *w, int n, uint32_t carrier, uint32_t duty,
                       unsigned repeats, char *why, size_t whycap)
{
    int fd = s_txfd >= 0 ? s_txfd : open(DUNEOS_IR_DEV, O_WRONLY);
    if (fd < 0) {
        snprintf(why, whycap, errno == ENODEV || errno == EACCES
                 ? "This board has no IR transmitter" : "Cannot open the transmitter (%d)", errno);
        return;
    }
    ioctl(fd, LIRC_SET_SEND_CARRIER, &carrier);
    ioctl(fd, LIRC_SET_SEND_DUTY_CYCLE, &duty);
    for (unsigned i = 0; i < repeats; i++) {
        if (write(fd, w, (size_t)n * sizeof(w[0])) < 0) {
            snprintf(why, whycap, errno == ENODEV
                     ? "This board has no IR transmitter" : "Send failed (%d)", errno);
            break;
        }
        if (i + 1 < repeats) {
            struct timeval gap = { 0, SIRC_GAP_US };
            select(0, NULL, NULL, NULL, &gap);
        }
    }
    if (fd != s_txfd) close(fd);
}

/* Returns "" when sent, else the reason it was not. */
static void send_record(const ir_file_record_t *r, char *why, size_t whycap)
{
    why[0] = '\0';
    if (!r->sendable) {
        if (r->type == IR_FILE_RAW && r->raw_n != r->raw_total)
            snprintf(why, whycap, "Too long to send:\n%u durations", (unsigned)r->raw_total);
        else if (r->type == IR_FILE_RAW)
            snprintf(why, whycap, "Not sendable:\ncarrier %u Hz is outside\n20-60 kHz",
                     (unsigned)r->carrier_hz);
        else
            snprintf(why, whycap, "Unknown protocol\n%s", r->protocol);
        return;
    }
    int n;
    unsigned repeats = 1;
    if (r->type == IR_FILE_RAW) {
        n = ir_encode_raw(r->raw, r->raw_n, s_words, IR_FILE_RAW_MAX);
    } else {
        n = ir_encode(&r->frame, s_words, IR_FILE_RAW_MAX);
        repeats = ir_proto_repeats(r->frame.proto);
        if (repeats == 0) repeats = 1;
    }
    if (n <= 0) {
        snprintf(why, whycap, "Cannot encode this button");
        return;
    }
    send_words(s_words, n, r->carrier_hz, r->duty_pct, repeats, why, whycap);
}

/* ----- one remote's buttons --------------------------------------------------- */

static int open_reader(ir_reader_t *rd, int *fd, const char *path)
{
    *fd = open(path, O_RDONLY);
    if (*fd < 0) return -errno;
    return ir_reader_init(rd, rd_fd, fd, s_iobuf, sizeof(s_iobuf), s_dur, IR_FILE_RAW_MAX);
}

/* Fills the window starting at button `start` and counts them all. */
static int buttons_load(int start)
{
    ir_reader_t rd;
    int fd;
    int rc = open_reader(&rd, &fd, s_remote);
    if (rc < 0) return rc;
    int idx = 0;
    s_bcount = 0;
    for (;;) {
        ir_file_record_t rec;
        rc = ir_reader_next(&rd, &rec);
        if (rc <= 0) break;
        if (idx >= start && s_bcount < WIN) {
            snprintf(s_bname[s_bcount], ENT_NAME, "%s", rec.name);
            s_bcount++;
        }
        idx++;
    }
    close(fd);
    s_btotal = idx;
    s_bstart = start;
    return rc;
}

static int button_get(int index, ir_file_record_t *out, ir_reader_t *rd, int *fd)
{
    int rc = open_reader(rd, fd, s_remote);
    if (rc < 0) return rc;
    for (int i = 0;; i++) {
        rc = ir_reader_next(rd, out);
        if (rc < 0) break;
        if (rc == 0) { rc = -ENOENT; break; }
        if (i == index) return 0;
    }
    close(*fd);
    return rc;
}

static void draw_buttons(void)
{
    ui_clear(ui);
    ui_statusbar_top(ui, "Remote");
    const char *base = strrchr(s_remote, '/');
    char t[64];
    snprintf(t, sizeof(t), "%s  (%d)", base ? base + 1 : s_remote, s_btotal);
    ui_label(ui, 2, s_bar_h + 2, s_sw - 4, t, UI_ALIGN_LEFT, ui_theme(ui)->accent,
             ui_theme(ui)->bg);
    if (s_btotal == 0) ui_label(ui, 2, s_bar_h + 20, s_sw - 4, "No buttons",
                                UI_ALIGN_LEFT, ui_theme(ui)->accent, ui_theme(ui)->bg);
    else ui_list_draw(ui, &s_list);
    char h[48];
    snprintf(h, sizeof(h), "%s=button  %s=back", ctl(INPUT_INTENT_VALIDATE),
             ctl(INPUT_INTENT_BACK));
    hint(h);
    ui_flush(ui);
}

static void buttons_show(int start, int sel)
{
    int rc = buttons_load(start);
    if (rc < 0) {
        err_msg("Cannot read this remote", rc, MODE_FILES);
        return;
    }
    for (int i = 0; i < s_bcount; i++) s_ptr[i] = s_bname[i];
    ui_list_init(&s_list, 0, s_bar_h + 14, s_sw, s_sh - (s_bar_h + 14) - s_bar_h);
    ui_list_set_items(&s_list, s_ptr, s_bcount);
    if (sel >= 0 && sel < s_bcount) {
        s_list.sel = sel;
        int vis = s_list.h / s_list.row_h;
        if (sel >= vis) s_list.top = sel - vis + 1;
    }
    s_mode = MODE_BUTTONS;
    draw_buttons();
}

static void open_remote(const char *path)
{
    snprintf(s_remote, sizeof(s_remote), "%s", path);
    ir_edit_recover(&s_ed, s_remote);
    buttons_show(0, 0);
}

static int buttons_cur(void) { return s_bstart + s_list.sel; }

static void button_menu(void)
{
    int n = 0;
    if (s_btotal > 0) {
        s_acts[n++] = (ui_action_t){ A_SEND, "Send" };
        s_acts[n++] = (ui_action_t){ A_RENAME, "Rename button" };
        s_acts[n++] = (ui_action_t){ A_DELETE, "Delete button" };
    }
    if (DUNEOS_IR_HAS_RX) s_acts[n++] = (ui_action_t){ A_ADD, "Add button" };
    s_acts[n++] = (ui_action_t){ A_RENAME_REMOTE, "Rename remote" };
    s_acts[n++] = (ui_action_t){ A_DELETE_REMOTE, "Delete remote" };
    open_menu(MC_BUTTON, s_btotal > 0 ? s_bname[s_list.sel] : "Remote", n);
}

static void do_send_current(void)
{
    ir_file_record_t rec;
    ir_reader_t rd;
    int fd;
    int rc = button_get(buttons_cur(), &rec, &rd, &fd);
    if (rc < 0) {
        err_msg("Cannot read this button", rc, MODE_BUTTONS);
        return;
    }
    char why[96];
    send_record(&rec, why, sizeof(why));
    close(fd);
    if (why[0]) show_msg("Not sent", why, MODE_BUTTONS);
    else {
        snprintf(s_note, sizeof(s_note), "Sent %s", s_bname[s_list.sel]);
        buttons_show(s_bstart, s_list.sel);
        hint(s_note);
        ui_flush(ui);
    }
}

static void after_edit(int rc, const char *what, int sel)
{
    if (rc < 0) {
        err_msg(what, rc, MODE_BUTTONS);
        s_after_msg = MODE_BUTTONS;
        return;
    }
    int start = s_bstart;
    buttons_show(start, sel);
}

/* ----- universal remotes -------------------------------------------------------- */

static const struct { int id; const char *label, *file; } s_uni[] = {
    { A_U_TV, "TVs", "tv" },
    { A_U_AC, "Air conditioners", "ac" },
    { A_U_AUDIO, "Audio players", "audio" },
    { A_U_PROJECTOR, "Projectors", "projector" },
};

static void universal_menu(void)
{
    ui_clear(ui);
    ui_statusbar_top(ui, "Universal Remotes");
    for (int i = 0; i < 4; i++) s_acts[i] = (ui_action_t){ s_uni[i].id, s_uni[i].label };
    open_menu(MC_UNI, "Universal Remotes", 4);
}

static void uni_draw(void)
{
    ui_clear(ui);
    ui_statusbar_top(ui, s_uni_title);
    ui_list_draw(ui, &s_list);
    char h[48];
    snprintf(h, sizeof(h), "%s=sweep  %s=back", ctl(INPUT_INTENT_VALIDATE),
             ctl(INPUT_INTENT_BACK));
    hint(h);
    ui_flush(ui);
}

/* The first WIN distinct button names of the file, in file order. */
static int uni_names(void)
{
    ir_reader_t rd;
    int fd;
    int rc = open_reader(&rd, &fd, s_remote);
    if (rc < 0) return rc;
    s_bcount = 0;
    for (;;) {
        ir_file_record_t rec;
        rc = ir_reader_next(&rd, &rec);
        if (rc <= 0) break;
        bool seen = false;
        for (int i = 0; i < s_bcount && !seen; i++) seen = strcmp(s_bname[i], rec.name) == 0;
        if (!seen && s_bcount < WIN) {
            snprintf(s_bname[s_bcount], ENT_NAME, "%s", rec.name);
            s_bcount++;
        }
    }
    close(fd);
    return rc;
}

static void uni_open(int which)
{
    s_uni_title = s_uni[which].label;
    snprintf(s_remote, sizeof(s_remote), "%s/%s.ir", ASSETS_DIR, s_uni[which].file);
    int fd = open(s_remote, O_RDONLY);
    if (fd < 0) {
        char b[112];
        snprintf(b, sizeof(b), "Missing file:\n%s\nGet it: dbt ir library fetch\n--with-flipper-universal", s_remote);
        show_msg("No assets", b, MODE_MENU);
        return;
    }
    close(fd);
    int rc = uni_names();
    if (rc < 0 || s_bcount == 0) {
        if (rc < 0) err_msg("Cannot read the file", rc, MODE_MENU);
        else show_msg("Empty", "No buttons in this file", MODE_MENU);
        return;
    }
    for (int i = 0; i < s_bcount; i++) s_ptr[i] = s_bname[i];
    ui_list_init(&s_list, 0, s_bar_h + 14, s_sw, s_sh - (s_bar_h + 14) - s_bar_h);
    ui_list_set_items(&s_list, s_ptr, s_bcount);
    s_mode = MODE_UNI;
    uni_draw();
}

static int sweep_count(const char *name)
{
    ir_reader_t rd;
    int fd;
    if (open_reader(&rd, &fd, s_remote) < 0) return -1;
    int n = 0;
    for (;;) {
        ir_file_record_t rec;
        int rc = ir_reader_next(&rd, &rec);
        if (rc <= 0) break;
        if (strcmp(rec.name, name) == 0) n++;
    }
    close(fd);
    return n;
}

static void sweep_draw(const char *name, int k, int n)
{
    ui_clear(ui);
    ui_statusbar_top(ui, s_uni_title);
    char l[40];
    snprintf(l, sizeof(l), "%s", name);
    ui_label(ui, 2, s_bar_h + 8, s_sw - 4, l, UI_ALIGN_LEFT, ui_theme(ui)->accent,
             ui_theme(ui)->bg);
    snprintf(l, sizeof(l), "%d/%d", k, n);
    ui_label(ui, 2, s_bar_h + 24, s_sw - 4, l, UI_ALIGN_LEFT, ui_theme(ui)->accent,
             ui_theme(ui)->bg);
    char h[48];
    snprintf(h, sizeof(h), "%s=stop", ctl(INPUT_INTENT_BACK));
    hint(h);
    ui_flush(ui);
}

/* True when BACK arrived during `us`. */
static bool back_within(unsigned us)
{
    int ifd = duneos_input_fd(&s_in);
    fd_set rf;
    FD_ZERO(&rf);
    FD_SET(ifd, &rf);
    struct timeval tv = { 0, (int)us };
    if (duneos_input_select(ifd + 1, &rf, &tv) <= 0 || !FD_ISSET(ifd, &rf)) return false;
    duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
    int n = duneos_input_read(&s_in, it, INPUT_INTENT_BATCH_MAX);
    for (int i = 0; i < n; i++)
        if (it[i].kind == INPUT_INTENT_BACK) return true;
    return false;
}

static void sweep(const char *name)
{
    int total = sweep_count(name);
    if (total <= 0) {
        show_msg("Nothing to send", "No record of this button", MODE_UNI);
        return;
    }
    s_txfd = open(DUNEOS_IR_DEV, O_WRONLY);
    if (s_txfd < 0) {
        show_msg("No transmitter", "This board has no IR\ntransmitter", MODE_UNI);
        return;
    }
    ir_reader_t rd;
    int fd;
    if (open_reader(&rd, &fd, s_remote) < 0) {
        close(s_txfd);
        s_txfd = -1;
        show_msg("Error", "Cannot read the file", MODE_UNI);
        return;
    }
    int k = 0;
    bool stopped = false;
    char why[96] = "";
    for (;;) {
        ir_file_record_t rec;
        if (ir_reader_next(&rd, &rec) <= 0) break;
        if (strcmp(rec.name, name) != 0) continue;
        k++;
        sweep_draw(name, k, total);
        send_record(&rec, why, sizeof(why));
        if (why[0] && !rec.sendable) why[0] = '\0';
        if (why[0]) break;
        if (back_within(SWEEP_GAP_US)) { stopped = true; break; }
    }
    close(fd);
    close(s_txfd);
    s_txfd = -1;
    if (why[0]) show_msg("Not sent", why, MODE_UNI);
    else if (stopped) show_msg("Stopped", "Sweep stopped", MODE_UNI);
    else show_msg("Done", "Sweep finished", MODE_UNI);
}

static void uni_intent(const duneos_intent_t *it)
{
    switch (ui_list_intent(&s_list, it)) {
    case UI_LIST_MOVED:
        uni_draw();
        break;
    case UI_LIST_SELECT:
        sweep(s_bname[s_list.sel]);
        break;
    case UI_LIST_CANCEL:
        universal_menu();
        break;
    case UI_LIST_NONE:
        break;
    }
}

/* ----- the folder window ---------------------------------------------------------- */

static void ent_insert(const ent_t *e, bool smallest)
{
    int pos = s_nent;
    while (pos > 0 && (smallest ? ci_cmp(e->name, s_ent[pos - 1].name) < 0
                                : ci_cmp(e->name, s_ent[pos - 1].name) > 0)) pos--;
    if (s_nent < WIN) s_nent++;
    else if (pos == WIN) return;
    for (int i = s_nent - 1; i > pos; i--) s_ent[i] = s_ent[i - 1];
    s_ent[pos] = *e;
}

/* The WIN names after `after` (smallest first) or before `before` (largest
 * first, then put in order): one pass over the folder, nothing kept but the
 * window. */
static int files_scan(const char *after, const char *before)
{
    DIR *d = opendir(s_dir);
    if (!d) return -errno;
    bool smallest = after != NULL;
    s_nent = 0;
    bool beyond = false;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        const char *nm = de->d_name;
        if (nm[0] == '.' || strlen(nm) >= ENT_NAME) continue;
        ent_t e;
        snprintf(e.name, sizeof(e.name), "%s", nm);
        e.dir = false;
        if (!is_ir_name(nm)) {
            if (de->d_type == DT_REG) continue;
            if (de->d_type != DT_DIR) {
                char p[IR_PATH_MAX];
                struct stat st;
                if (!path_join(p, sizeof(p), s_dir, nm) || stat(p, &st) != 0 || !S_ISDIR(st.st_mode))
                    continue;
            }
            e.dir = true;
        }
        if (after && ci_cmp(nm, after) <= 0) continue;
        if (before && ci_cmp(nm, before) >= 0) continue;
        if (s_nent == WIN) {
            const char *edge = s_ent[WIN - 1].name;
            beyond = true;
            if (smallest ? ci_cmp(nm, edge) > 0 : ci_cmp(nm, edge) < 0) continue;
        }
        ent_insert(&e, smallest);
    }
    closedir(d);
    if (!smallest)
        for (int i = 0; i < s_nent / 2; i++) {
            ent_t t = s_ent[i];
            s_ent[i] = s_ent[s_nent - 1 - i];
            s_ent[s_nent - 1 - i] = t;
        }
    s_more_after = smallest ? beyond : true;
    s_more_before = smallest ? true : beyond;
    return 0;
}

static void files_draw(void)
{
    ui_clear(ui);
    ui_statusbar_top(ui, "Saved Remotes");
    ui_label(ui, 2, s_bar_h + 2, s_sw - 4, s_dir + 3, UI_ALIGN_LEFT, ui_theme(ui)->accent,
             ui_theme(ui)->bg);
    if (s_nent == 0) ui_label(ui, 2, s_bar_h + 20, s_sw - 4, "No remotes here",
                              UI_ALIGN_LEFT, ui_theme(ui)->accent, ui_theme(ui)->bg);
    else ui_list_draw(ui, &s_list);
    char h[48];
    snprintf(h, sizeof(h), "%s=open  %s=back", ctl(INPUT_INTENT_VALIDATE),
             ctl(INPUT_INTENT_BACK));
    hint(h);
    ui_flush(ui);
}

static void files_present(int sel)
{
    for (int i = 0; i < s_nent; i++) {
        snprintf(s_label[i], sizeof(s_label[i]), "%s%s", s_ent[i].name, s_ent[i].dir ? "/" : "");
        s_ptr[i] = s_label[i];
    }
    ui_list_init(&s_list, 0, s_bar_h + 14, s_sw, s_sh - (s_bar_h + 14) - s_bar_h);
    ui_list_set_items(&s_list, s_ptr, s_nent);
    if (sel >= 0 && sel < s_nent) {
        s_list.sel = sel;
        int vis = s_list.h / s_list.row_h;
        if (sel >= vis) s_list.top = sel - vis + 1;
    }
    s_mode = MODE_FILES;
    files_draw();
}

static void files_open_dir(const char *dir)
{
    snprintf(s_dir, sizeof(s_dir), "%s", dir);
    mkdir(ROOT_DIR, 0777);
    int rc = files_scan("", NULL);
    if (rc < 0 && rc != -ENOENT) {
        err_msg("Cannot read the SD card", rc, MODE_MENU);
        return;
    }
    s_more_before = false;
    files_present(0);
}

static void files_page(bool forward)
{
    char key[ENT_NAME];
    if (forward) {
        snprintf(key, sizeof(key), "%s", s_ent[s_nent - 1].name);
        if (files_scan(key, NULL) < 0 || s_nent == 0) {
            files_scan("", NULL);
            s_more_before = false;
        }
        files_present(0);
    } else {
        snprintf(key, sizeof(key), "%s", s_ent[0].name);
        files_scan(NULL, key);
        if (s_nent == 0) {
            files_scan(NULL, "\x7f");
            s_more_after = false;
        }
        files_present(s_nent - 1);
    }
}

static void files_up(void)
{
    if (strcmp(s_dir, ROOT_DIR) == 0) { main_menu(); return; }
    char *sl = strrchr(s_dir, '/');
    if (sl) *sl = '\0';
    files_open_dir(s_dir);
}

static void files_select(void)
{
    if (s_nent == 0) return;
    const ent_t *e = &s_ent[s_list.sel];
    char p[IR_PATH_MAX];
    if (!path_join(p, sizeof(p), s_dir, e->name)) {
        show_msg("Error", "Path too long", MODE_FILES);
        return;
    }
    if (e->dir) files_open_dir(p);
    else open_remote(p);
}

#if DUNEOS_IR_HAS_RX
/* ----- learning ---------------------------------------------------------------------- */

static void learn_draw_wait(void)
{
    ui_clear(ui);
    ui_statusbar_top(ui, "Learn New Remote");
    ui_label(ui, 2, s_bar_h + 8, s_sw - 4, "Point the remote here", UI_ALIGN_LEFT,
             ui_theme(ui)->accent, ui_theme(ui)->bg);
    ui_label(ui, 2, s_bar_h + 22, s_sw - 4, "and press a button", UI_ALIGN_LEFT,
             ui_theme(ui)->accent, ui_theme(ui)->bg);
    char t[48];
    snprintf(t, sizeof(t), "%d learned", s_learned);
    ui_label(ui, 2, s_bar_h + 40, s_sw - 4, t, UI_ALIGN_LEFT, ui_theme(ui)->accent,
             ui_theme(ui)->bg);
    char h[48];
    snprintf(h, sizeof(h), "%s=finish", ctl(INPUT_INTENT_BACK));
    hint(h);
    ui_flush(ui);
}

static void learn_close_rx(void)
{
    if (s_irfd >= 0) close(s_irfd);
    s_irfd = -1;
    s_raw_open = false;
}

static void learn_start_rx(void)
{
    s_wn = 0;
    s_wover = false;
    s_have = false;
    s_raw_open = false;
    if (s_irfd >= 0) {
        uint32_t drop[32];
        while (read(s_irfd, drop, sizeof(drop)) > 0) { }
        return;
    }
    s_irfd = open(DUNEOS_IR_DEV, O_RDONLY | O_NONBLOCK);
    if (s_irfd < 0) {
        char b[64];
        snprintf(b, sizeof(b), "Cannot open the receiver\n%s (%d)", strerror(errno), errno);
        show_msg("No receiver", b, MODE_MENU);
        return;
    }
    uint32_t to = LIRC_DUNEOS_TIMEOUT_MAX_US;
    ioctl(s_irfd, LIRC_SET_REC_TIMEOUT, &to);
}

static void learn_wait(void)
{
    s_mode = MODE_LEARN;
    learn_start_rx();
    if (s_mode == MODE_LEARN) learn_draw_wait();
}

static void learn_begin(bool new_remote)
{
    s_in_remote_flow = new_remote;
    s_learned = 0;
    mkdir(ROOT_DIR, 0777);
    if (new_remote) {
        snprintf(s_remote, sizeof(s_remote), "%s", LEARN_FILE);
        unlink(LEARN_FILE);
    }
    learn_wait();
}

static void learn_show_capture(void)
{
    ui_clear(ui);
    ui_statusbar_top(ui, "Learn New Remote");
    char l1[48], l2[48];
    if (s_cap.type == IR_FILE_PARSED) {
        snprintf(l1, sizeof(l1), "%s", s_cap.protocol);
        snprintf(l2, sizeof(l2), "A:%02X C:%02X",
                 (unsigned)s_cap.frame.address, (unsigned)s_cap.frame.command);
    } else {
        snprintf(l1, sizeof(l1), "Raw signal");
        snprintf(l2, sizeof(l2), "%u durations", (unsigned)s_cap.raw_n);
    }
    ui_label(ui, 2, s_bar_h + 4, s_sw - 4, l1, UI_ALIGN_LEFT, ui_theme(ui)->accent,
             ui_theme(ui)->bg);
    ui_label(ui, 2, s_bar_h + 16, s_sw - 4, l2, UI_ALIGN_LEFT, ui_theme(ui)->accent,
             ui_theme(ui)->bg);
    s_acts[0] = (ui_action_t){ A_SAVE, "Save button" };
    s_acts[1] = (ui_action_t){ A_RETRY, "Retry" };
    s_acts[2] = (ui_action_t){ A_TEST, "Send it" };
    s_acts[3] = (ui_action_t){ A_DONE, "Done" };
    int n = 4;
    int h = (n + 1) * UI_ACTION_MENU_ROW_H + 2 * ui_theme(ui)->pad;
    int w = s_sw * 3 / 4;
    int y = s_bar_h + 28;
    if (y + h > s_sh - s_bar_h) y = s_sh - s_bar_h - h;
    ui_action_menu_init(&s_menu, (s_sw - w) / 2, y, w, h, "Captured", s_acts, n);
    s_mctx = MC_GOT;
    s_mode = MODE_MENU;
    draw_menu();
}

static uint64_t now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

static void learn_raw_close(void)
{
    s_raw_open = false;
    if (s_raw.n < 3) return;
    ir_file_record_raw(&s_cap, "", s_dur, s_raw.n, 38000, 330000);
    s_have = true;
    learn_show_capture();
}

/* Frames closer than IR_LEARN_JOIN_US to the last one belong to the same signal. */
static void learn_raw_tick(uint64_t t)
{
    if (s_raw_open && t - s_raw_end_us + s_raw_tmo >= IR_LEARN_JOIN_US) learn_raw_close();
}

static void learn_frame(uint32_t timeout_us, uint64_t t_end)
{
    size_t n = s_wn;
    s_wn = 0;
    if (s_wover) {
        s_wover = false;
        s_raw_open = false;
        show_msg("Too long", "That signal does not\nfit. Try again.", MODE_LEARN);
        return;
    }
    if (n < 4) return;
    size_t first = LIRC_IS_PULSE(s_words[0]) ? 0 : 1;
    size_t cnt = n - first;
    if (cnt < 3) return;
    if (!s_raw_open && ir_decode(s_words + first, cnt, &s_capframe) == 0) {
        ir_file_record_parsed(&s_cap, "", &s_capframe);
        s_have = true;
        learn_show_capture();
        return;
    }
    uint32_t gap = ir_learn_gap_us(s_raw_tmo, s_raw_end_us, s_frame_t0_us);
    if (!s_raw_open) ir_learn_raw_init(&s_raw, s_dur, IR_FILE_RAW_MAX);
    if (ir_learn_raw_append(&s_raw, s_words + first, cnt, gap) != 0) {
        s_raw_open = false;
        show_msg("Too long", "That signal does not\nfit. Try again.", MODE_LEARN);
        return;
    }
    s_raw_open = true;
    s_raw_tmo = timeout_us ? timeout_us : LIRC_DUNEOS_TIMEOUT_MAX_US;
    s_raw_end_us = t_end;
}

static void learn_poll(void)
{
    uint32_t buf[32];
    for (;;) {
        ssize_t got = read(s_irfd, buf, sizeof(buf));
        if (got <= 0) return;
        uint64_t t = now_us();
        learn_raw_tick(t);
        if (s_mode != MODE_LEARN) return;
        for (size_t i = 0; i < (size_t)got / sizeof(buf[0]); i++) {
            uint32_t w = buf[i];
            if (LIRC_IS_OVERFLOW(w)) { s_wover = true; continue; }
            if (LIRC_IS_TIMEOUT(w)) {
                learn_frame(LIRC_VALUE(w), t);
                if (s_mode != MODE_LEARN) return;
                continue;
            }
            if (s_wn == 0) s_frame_t0_us = t;
            if (s_wn < IR_FILE_RAW_MAX) s_words[s_wn++] = w;
            else s_wover = true;
        }
    }
}

static void learn_finish(void)
{
    learn_close_rx();
    if (!s_in_remote_flow) {
        buttons_show(s_bstart, 0);
        return;
    }
    if (s_learned == 0) {
        unlink(LEARN_FILE);
        main_menu();
        return;
    }
    ask_name(NAME_REMOTE_NEW, "Name this remote", NULL);
}

static void learn_save_button(const char *raw_name)
{
    char nm[IR_FILE_NAME_MAX];
    if (ir_file_sanitize_name(nm, sizeof(nm), raw_name) == 0) return;
    snprintf(s_cap.name, sizeof(s_cap.name), "%s", nm);
    int rc = ir_edit_append(&s_ed, s_remote, &s_cap);
    if (rc < 0) {
        err_msg("Cannot save the button", rc, MODE_LEARN);
        return;
    }
    s_learned++;
    learn_wait();
}
#else
/* A board with no receiver cannot learn: nothing below is reachable, and none of it is linked. */
#define learn_begin(new_remote) ((void)(new_remote))
#define learn_wait()            ((void)0)
#define learn_finish()          ((void)0)
#define learn_save_button(n)    ((void)(n))
#define learn_poll()            ((void)0)
#endif

/* ----- name submissions ------------------------------------------------------------ */

static void name_submit(void)
{
    char nm[IR_FILE_NAME_MAX];
    if (ir_file_sanitize_name(nm, sizeof(nm), s_name_buf) == 0) {
        draw_name(s_prompt);
        return;
    }
    char to[IR_PATH_MAX], file[ENT_NAME + 4];
    int rc;
    switch (s_name_for) {
    case NAME_BUTTON:
        learn_save_button(nm);
        return;
    case NAME_REMOTE_NEW:
        snprintf(file, sizeof(file), "%s.ir", nm);
        if (!path_join(to, sizeof(to), ROOT_DIR, file)) { draw_name(s_prompt); return; }
        rc = ir_edit_rename_remote(&s_ed, LEARN_FILE, to);
        if (rc == -EEXIST) {
            show_msg("Name taken", "A remote with this name\nalready exists.", MODE_NAME);
            return;
        }
        if (rc < 0) { err_msg("Cannot save the remote", rc, MODE_NAME); return; }
        snprintf(s_remote, sizeof(s_remote), "%s", to);
        snprintf(s_dir, sizeof(s_dir), "%s", ROOT_DIR);
        buttons_show(0, 0);
        return;
    case NAME_RENAME_BUTTON:
        rc = ir_edit_rename_button(&s_ed, s_remote, s_bname[s_list.sel], nm);
        after_edit(rc, "Cannot rename", s_list.sel);
        return;
    case NAME_RENAME_REMOTE: {
        snprintf(file, sizeof(file), "%s.ir", nm);
        char dir[IR_PATH_MAX];
        snprintf(dir, sizeof(dir), "%s", s_remote);
        char *sl = strrchr(dir, '/');
        if (sl) *sl = '\0';
        if (!path_join(to, sizeof(to), dir, file)) { draw_name(s_prompt); return; }
        rc = ir_edit_rename_remote(&s_ed, s_remote, to);
        if (rc == -EEXIST) {
            show_msg("Name taken", "A remote with this name\nalready exists.", MODE_NAME);
            return;
        }
        if (rc < 0) { err_msg("Cannot rename", rc, MODE_BUTTONS); return; }
        snprintf(s_remote, sizeof(s_remote), "%s", to);
        buttons_show(0, 0);
        return;
    }
    }
}

static void name_intent(const duneos_intent_t *it)
{
    switch (ui_text_entry_intent(&s_te, it)) {
    case UI_TEXT_ENTRY_CHANGED:
        draw_name(s_prompt);
        break;
    case UI_TEXT_ENTRY_SUBMIT:
        name_submit();
        break;
    case UI_TEXT_ENTRY_CANCEL:
        if (s_name_for == NAME_REMOTE_NEW) {
            unlink(LEARN_FILE);
            main_menu();
        } else if (s_name_for == NAME_BUTTON) {
            learn_wait();
        } else {
            buttons_show(s_bstart, s_list.sel);
        }
        break;
    case UI_TEXT_ENTRY_NONE:
        break;
    }
}

/* ----- dispatch ---------------------------------------------------------------------- */

static void menu_pick(int id)
{
    switch (id) {
#if DUNEOS_IR_HAS_RX
    case A_LEARN:
        learn_begin(true);
        break;
#endif
    case A_SAVED:
        files_open_dir(ROOT_DIR);
        break;
    case A_UNIVERSAL:
        universal_menu();
        break;
    case A_U_TV:
    case A_U_AC:
    case A_U_AUDIO:
    case A_U_PROJECTOR:
        uni_open(id - A_U_TV);
        break;
#if DUNEOS_IR_HAS_RX
    case A_SAVE:
        ask_name(NAME_BUTTON, "Name this button", NULL);
        break;
    case A_RETRY:
        learn_wait();
        break;
    case A_TEST: {
        char why[96];
        send_record(&s_cap, why, sizeof(why));
        if (why[0]) show_msg("Not sent", why, MODE_LEARN);
        else learn_show_capture();
        break;
    }
    case A_DONE:
        learn_finish();
        break;
#endif
    case A_SEND:
        do_send_current();
        break;
    case A_RENAME:
        ask_name(NAME_RENAME_BUTTON, "Rename button", s_bname[s_list.sel]);
        break;
    case A_DELETE:
        confirm(CF_DELETE_BUTTON, "Delete this button?");
        break;
#if DUNEOS_IR_HAS_RX
    case A_ADD:
        learn_begin(false);
        break;
#endif
    case A_RENAME_REMOTE: {
        const char *b = strrchr(s_remote, '/');
        char cur[ENT_NAME];
        snprintf(cur, sizeof(cur), "%s", b ? b + 1 : s_remote);
        size_t l = strlen(cur);
        if (l > 3) cur[l - 3] = '\0';
        ask_name(NAME_RENAME_REMOTE, "Rename remote", cur);
        break;
    }
    case A_DELETE_REMOTE:
        confirm(CF_DELETE_REMOTE, "Delete this remote?");
        break;
    case A_YES:
        if (s_confirm == CF_DELETE_BUTTON) {
            int rc = ir_edit_delete_button(&s_ed, s_remote, s_bname[s_list.sel]);
            int sel = s_list.sel > 0 ? s_list.sel - 1 : 0;
            after_edit(rc, "Cannot delete", sel);
        } else {
            int rc = ir_edit_delete_remote(&s_ed, s_remote);
            if (rc < 0) err_msg("Cannot delete", rc, MODE_BUTTONS);
            else files_open_dir(s_dir[0] ? s_dir : ROOT_DIR);
        }
        break;
    case A_NO:
        buttons_show(s_bstart, s_list.sel);
        break;
    default:
        break;
    }
}

static void menu_intent(const duneos_intent_t *it)
{
    int r = ui_action_menu_intent(&s_menu, it);
    if (r == UI_ACTION_MENU_NONE) return;
    if (r == UI_ACTION_MENU_MOVED) { draw_menu(); return; }
    if (r == UI_ACTION_MENU_CANCEL) {
        switch (s_mctx) {
        case MC_MAIN:
            duneos_input_close(&s_in);
            gfx_close(g);
            duneos_exit(0);
            return;
        case MC_GOT:
            learn_wait();
            return;
        case MC_BUTTON:
        case MC_CONFIRM:
            buttons_show(s_bstart, s_list.sel);
            return;
        case MC_UNI:
            main_menu();
            return;
        }
        return;
    }
    menu_pick(r);
}

static void buttons_intent(const duneos_intent_t *it)
{
    if (s_btotal > 0) {
        bool next = it->kind == INPUT_INTENT_NEXT || it->kind == INPUT_INTENT_ALT_NEXT;
        bool prev = it->kind == INPUT_INTENT_PREV || it->kind == INPUT_INTENT_ALT_PREV;
        if (next && s_list.sel == s_bcount - 1) {
            int start = s_bstart + WIN < s_btotal ? s_bstart + WIN : 0;
            buttons_show(start, 0);
            return;
        }
        if (prev && s_list.sel == 0) {
            int start = s_bstart >= WIN ? s_bstart - WIN : ((s_btotal - 1) / WIN) * WIN;
            buttons_show(start, WIN);
            if (s_bcount > 0 && s_list.sel >= s_bcount) {
                s_list.sel = s_bcount - 1;
                draw_buttons();
            }
            return;
        }
    }
    switch (ui_list_intent(&s_list, it)) {
    case UI_LIST_MOVED:
        draw_buttons();
        break;
    case UI_LIST_SELECT:
        button_menu();
        break;
    case UI_LIST_CANCEL:
        files_open_dir(s_dir[0] ? s_dir : ROOT_DIR);
        break;
    case UI_LIST_NONE:
        if (s_btotal == 0 && it->kind == INPUT_INTENT_VALIDATE) button_menu();
        break;
    }
}

static void files_intent(const duneos_intent_t *it)
{
    if (s_nent > 0) {
        bool next = it->kind == INPUT_INTENT_NEXT || it->kind == INPUT_INTENT_ALT_NEXT;
        bool prev = it->kind == INPUT_INTENT_PREV || it->kind == INPUT_INTENT_ALT_PREV;
        if (next && s_list.sel == s_nent - 1) {
            if (s_more_after) files_page(true);
            else { files_scan("", NULL); s_more_before = false; files_present(0); }
            return;
        }
        if (prev && s_list.sel == 0) {
            if (s_more_before) files_page(false);
            else {
                files_scan(NULL, "\x7f");
                s_more_after = false;
                files_present(s_nent > 0 ? s_nent - 1 : 0);
            }
            return;
        }
    }
    switch (ui_list_intent(&s_list, it)) {
    case UI_LIST_MOVED:
        files_draw();
        break;
    case UI_LIST_SELECT:
        files_select();
        break;
    case UI_LIST_CANCEL:
        files_up();
        break;
    case UI_LIST_NONE:
        break;
    }
}

static void on_intent(const duneos_intent_t *it)
{
    switch (s_mode) {
    case MODE_MENU:
        menu_intent(it);
        break;
    case MODE_NAME:
        name_intent(it);
        break;
    case MODE_FILES:
        files_intent(it);
        break;
    case MODE_BUTTONS:
        buttons_intent(it);
        break;
    case MODE_UNI:
        uni_intent(it);
        break;
    case MODE_LEARN:
        if (it->kind == INPUT_INTENT_BACK) learn_finish();
        break;
    case MODE_MSG:
        if (it->kind == INPUT_INTENT_VALIDATE || it->kind == INPUT_INTENT_BACK) {
            s_mode = s_after_msg;
            switch (s_after_msg) {
            case MODE_MENU: main_menu(); break;
            case MODE_LEARN: learn_wait(); break;
            case MODE_FILES: files_open_dir(s_dir[0] ? s_dir : ROOT_DIR); break;
            case MODE_BUTTONS: buttons_show(s_bstart, s_list.sel); break;
            case MODE_NAME: draw_name(s_prompt); break;
            case MODE_UNI: uni_draw(); break;
            default: break;
            }
        }
        break;
    }
}

/* ----- headless: `run infrared send|learn` ----------------------------------- */

static void say(const char *fmt, ...)
{
    char buf[96];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) write(STDOUT_FILENO, buf, (size_t)n);
}

static int headless_send(const char *file, const char *button)
{
    char path[IR_PATH_MAX];
    if (file[0] == '/') snprintf(path, sizeof(path), "%s", file);
    else snprintf(path, sizeof(path), "%s/%s", ROOT_DIR, file);
    snprintf(s_remote, sizeof(s_remote), "%s", path);
    ir_edit_recover(&s_ed, path);
    ir_reader_t rd;
    int fd;
    int rc = open_reader(&rd, &fd, path);
    if (rc < 0) { say("error: cannot read %s (%d)\r\n", path, -rc); return 1; }
    ir_file_record_t rec;
    for (;;) {
        rc = ir_reader_next(&rd, &rec);
        if (rc < 0) { close(fd); say("error: bad file (%d)\r\n", -rc); return 1; }
        if (rc == 0) { close(fd); say("error: no button %s\r\n", button); return 1; }
        if (strcmp(rec.name, button) == 0) break;
    }
    char why[96];
    send_record(&rec, why, sizeof(why));
    close(fd);
    if (why[0]) {
        for (char *c = why; *c; c++) if (*c == '\n') *c = ' ';
        say("error: %s\r\n", why);
        return 1;
    }
    unsigned frames = 1;
    if (rec.type == IR_FILE_PARSED) {
        frames = ir_proto_repeats(rec.frame.proto);
        if (frames == 0) frames = 1;
    }
    say("sent %s %u frames\r\n", rec.type == IR_FILE_PARSED ? rec.protocol : "raw", frames);
    return 0;
}

#if DUNEOS_IR_HAS_RX
static int headless_learn(int seconds)
{
    int fd = open(DUNEOS_IR_DEV, O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        say("error: no receiver (%d)\r\n", errno);
        return 1;
    }
    uint32_t to = LIRC_DUNEOS_TIMEOUT_MAX_US;
    ioctl(fd, LIRC_SET_REC_TIMEOUT, &to);
    ir_learn_raw_t raw;
    ir_learn_raw_init(&raw, s_dur, IR_FILE_RAW_MAX);
    bool open_raw = false, over = false;
    size_t n = 0;
    uint64_t end_us = 0, t0_us = 0;
    int rc = 1;
    uint64_t deadline = now_us() + (uint64_t)seconds * 1000000u;
    while (now_us() < deadline || open_raw) {
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(fd, &rf);
        struct timeval tv = { 0, open_raw ? JOIN_TICK_US : TICK_US };
        int sel = duneos_input_select(fd + 1, &rf, &tv);
        uint64_t t = now_us();
        if (open_raw && t - end_us + s_raw_tmo >= IR_LEARN_JOIN_US) break;
        if (sel <= 0) continue;
        uint32_t buf[32];
        ssize_t got;
        while ((got = read(fd, buf, sizeof(buf))) > 0) {
            for (size_t i = 0; i < (size_t)got / sizeof(buf[0]); i++) {
                uint32_t w = buf[i];
                if (LIRC_IS_OVERFLOW(w)) { over = true; continue; }
                if (!LIRC_IS_TIMEOUT(w)) {
                    if (n == 0) t0_us = t;
                    if (n < IR_FILE_RAW_MAX) s_words[n++] = w;
                    else over = true;
                    continue;
                }
                size_t first = n > 0 && LIRC_IS_PULSE(s_words[0]) ? 0 : 1;
                size_t cnt = n > first ? n - first : 0;
                bool usable = n >= 4 && cnt >= 3;
                ir_frame_t f;
                if (over) {
                    say("error: overflow\r\n");
                    close(fd);
                    return 1;
                }
                if (usable && !open_raw && ir_decode(s_words + first, cnt, &f) == 0) {
                    say("%s %X %X\r\n", ir_proto_name(f.proto), (unsigned)f.address,
                        (unsigned)f.command);
                    close(fd);
                    return 0;
                }
                if (usable) {
                    uint32_t gap = ir_learn_gap_us(s_raw_tmo, end_us, t0_us);
                    if (ir_learn_raw_append(&raw, s_words + first, cnt, gap) != 0) {
                        say("error: overflow\r\n");
                        close(fd);
                        return 1;
                    }
                    open_raw = true;
                    s_raw_tmo = LIRC_VALUE(w) ? LIRC_VALUE(w) : LIRC_DUNEOS_TIMEOUT_MAX_US;
                    end_us = t;
                }
                n = 0;
            }
        }
    }
    close(fd);
    if (open_raw) {
        say("raw %u\r\n", (unsigned)raw.n);
        rc = 0;
    } else {
        say("timeout\r\n");
    }
    return rc;
}
#else
static int headless_learn(int seconds)
{
    (void)seconds;
    say("error: no receiver (%d)\r\n", ENODEV);
    return 1;
}
#endif

static int headless(int argc, char **argv)
{
    if (strcmp(argv[1], "send") == 0 && argc == 4) return headless_send(argv[2], argv[3]);
    if (strcmp(argv[1], "learn") == 0 && argc == 3) {
        int sec = atoi(argv[2]);
        if (sec < 1 || sec > 120) sec = 10;
        return headless_learn(sec);
    }
    say("usage: infrared [send <file.ir> <button> | learn <seconds>]\r\n");
    return 2;
}

void app_main(void)
{
    char abuf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[ARGV_MAX];
    char *cwd;
    int argc = duneos_bin_args(abuf, sizeof(abuf), &cwd, argv, ARGV_MAX);
    (void)cwd;
    if (argc > 1) duneos_exit(headless(argc, argv));

    g = gfx_open_mode(GFX_MODE_STREAM);
    if (!g) duneos_exit(10);
    if (duneos_input_open(&s_in) != 0) { gfx_close(g); duneos_exit(11); }
    ui = ui_create(g);
    if (!ui) { duneos_input_close(&s_in); gfx_close(g); duneos_exit(10); }
    ui_size(ui, &s_sw, &s_sh);
    s_bar_h = 8 + 2 * ui_theme(ui)->pad;
    snprintf(s_dir, sizeof(s_dir), "%s", ROOT_DIR);

    main_menu();

    for (;;) {
        int ifd = duneos_input_fd(&s_in);
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(ifd, &rf);
        int maxfd = ifd;
#if DUNEOS_IR_HAS_RX
        bool rx = s_mode == MODE_LEARN && s_irfd >= 0;
        if (rx) {
            FD_SET(s_irfd, &rf);
            if (s_irfd > maxfd) maxfd = s_irfd;
        }
#endif
#if DUNEOS_IR_HAS_RX
        struct timeval tv = { 0, s_raw_open ? JOIN_TICK_US : TICK_US };
#else
        struct timeval tv = { 0, TICK_US };
#endif
        if (duneos_input_select(maxfd + 1, &rf, &tv) <= 0) {
#if DUNEOS_IR_HAS_RX
            if (rx) learn_raw_tick(now_us());
#endif
            continue;
        }
#if DUNEOS_IR_HAS_RX
        if (rx && FD_ISSET(s_irfd, &rf)) learn_poll();
#endif
        if (!FD_ISSET(ifd, &rf)) continue;

        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int n = duneos_input_read(&s_in, it, INPUT_INTENT_BATCH_MAX);
        for (int i = 0; i < n; i++) on_intent(&it[i]);
    }
}
