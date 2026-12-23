/*
 * nano — a minimalist text editor with nano's name and prompts.
 *
 *   nano FILE
 *
 * One gap buffer (edit_buf.c), written back through a temp file (edit_save.c).
 * A keyboard board types into the buffer; a wheel board edits one line at a
 * time through the on-screen keyboard. Esc / the back key is the single command
 * key: it quits at once on a clean buffer and opens the menu on a dirty one.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/time.h>

#include <duneos/bin_args.h>
#include "duneos/input.h"
#include "duneos/gfx.h"
#include "duneos/ui.h"
#include "duneos/ui_action_menu.h"
#include "duneos/ui_text_entry.h"
#include "duneos/ui_vkbd.h"

#include "edit_buf.h"
#include "edit_save.h"

extern void duneos_exit(int code) __attribute__((noreturn));

#define PATH_LEN        256
#define COLS_MAX        64
#define MSG_LEN         64
#define REFUSAL_WAIT_S  5

enum { MODE_EDIT, MODE_MENU, MODE_LINE };

enum {
    ACT_SAVE, ACT_SAVE_QUIT, ACT_QUIT, ACT_CANCEL, ACT_EXIT,
    ACT_EDIT_LINE, ACT_INSERT_LINE, ACT_DELETE_LINE,
};

static gfx_ctx_t *g;
static ui_t      *ui;
static duneos_input_t s_in;
static int        s_sw, s_sh, s_bar_h, s_x0, s_cols, s_rows;
static bool       s_kb;

static edit_buf_t  s_buf;
static edit_view_t s_view;
static char        s_path[PATH_LEN];
static int         s_mode;
static char        s_msg[MSG_LEN];

static ui_action_menu_t s_menu;
static ui_action_t      s_acts[8];
static ui_text_entry_t  s_te;
static char             s_line[EDIT_LINE_MAX];

/* ----- the seam over the real filesystem ------------------------------------ */

static int fs_open_w(void *c, const char *p)
{
    (void)c;
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    return fd < 0 ? -errno : fd;
}

static int fs_write(void *c, int fd, const void *p, size_t n)
{
    (void)c;
    ssize_t w = write(fd, p, n);
    return w < 0 ? -errno : (int)w;
}

static int fs_close(void *c, int fd)
{
    (void)c;
    return close(fd) < 0 ? -errno : 0;
}

static int fs_rename(void *c, const char *a, const char *b)
{
    (void)c;
    return rename(a, b) < 0 ? -errno : 0;
}

static int fs_unlink(void *c, const char *p)
{
    (void)c;
    return unlink(p) < 0 ? -errno : 0;
}

static int save(void)
{
    static const edit_fs_t fs = { NULL, fs_open_w, fs_write, fs_close, fs_rename, fs_unlink };
    const char *a, *c;
    int na, nc, kept = 0;
    edit_spans(&s_buf, &a, &na, &c, &nc);

    int rc = edit_save(&fs, s_path, a, (size_t)na, c, (size_t)nc, &kept);
    if (rc == 0) {
        s_buf.dirty = 0;
        s_buf.is_new = 0;
        snprintf(s_msg, sizeof(s_msg), "Wrote file");
    } else if (kept) {
        snprintf(s_msg, sizeof(s_msg), "Save failed: %s. Text is in .tmp", strerror(-rc));
    } else {
        snprintf(s_msg, sizeof(s_msg), "Save failed: %s", strerror(-rc));
    }
    return rc;
}

/* ----- drawing -------------------------------------------------------------- */

static const char *base_name(void)
{
    const char *s = strrchr(s_path, '/');
    return s ? s + 1 : s_path;
}

static void hint_add(char *buf, size_t cap, uint8_t intent, const char *what)
{
    const char *ctl = duneos_input_intent_label(&s_in.topo, intent);
    if (!ctl) return;
    size_t l = strlen(buf);
    if (l < cap) snprintf(buf + l, cap - l, "%s%s=%s", l ? "  " : "", ctl, what);
}

static void draw_status(void)
{
    char h[80] = "";
    if (s_msg[0]) {
        snprintf(h, sizeof(h), "%s", s_msg);
    } else if (s_mode == MODE_LINE) {
        hint_add(h, sizeof(h), INPUT_INTENT_BACK, "Cancel");
    } else if (s_kb) {
        snprintf(h, sizeof(h), "Ln %d:%d", edit_cursor_line(&s_buf), edit_cursor_col(&s_buf));
        hint_add(h, sizeof(h), INPUT_INTENT_BACK, "Exit");
    } else {
        hint_add(h, sizeof(h), INPUT_INTENT_VALIDATE, "Edit Line");
        hint_add(h, sizeof(h), INPUT_INTENT_MENU, "Menu");
        hint_add(h, sizeof(h), INPUT_INTENT_BACK, "Exit");
    }
    ui_statusbar(ui, h);
}

static void draw_title(void)
{
    char t[64];
    snprintf(t, sizeof(t), "%s%s%s", base_name(), s_buf.is_new ? " (new)" : "",
             s_buf.dirty ? " *" : "");
    ui_titlebar(ui, t);
}

static void draw_text(void)
{
    const ui_theme_t *th = ui_theme(ui);
    char row[COLS_MAX + 1];
    int ls = s_view.top, sub = s_view.top_sub;
    int more = 1;

    for (int r = 0; r < s_rows; r++) {
        int y = s_bar_h + r * GFX_FONT_H;
        int cc = -1;
        if (more) {
            cc = edit_render_row(&s_buf, ls, sub, s_cols, row);
            more = edit_next_row(&s_buf, &ls, &sub, s_cols);
        } else {
            memset(row, ' ', (size_t)s_cols);
        }
        row[s_cols] = '\0';
        gfx_text(g, s_x0, y, row, th->fg, th->bg);
        if (cc >= 0) {
            char cell[2] = { row[cc], '\0' };
            gfx_text(g, s_x0 + cc * GFX_FONT_W, y, cell, th->accent_fg, th->accent);
        }
    }
}

static void draw_edit(bool full)
{
    if (full) ui_clear(ui);
    draw_title();
    edit_view_follow(&s_buf, &s_view);
    draw_text();
    draw_status();
}

static void draw_all(void)
{
    if (s_mode == MODE_LINE) {
        ui_clear(ui);
        ui_titlebar(ui, "Edit Line");
        ui_text_entry_draw(ui, &s_te);
        draw_status();
    } else {
        draw_edit(true);
        if (s_mode == MODE_MENU) ui_action_menu_draw(ui, &s_menu);
    }
    ui_flush(ui);
}

/* ----- menus ---------------------------------------------------------------- */

static void open_menu(const char *title, const ui_action_t *items, int n)
{
    int pad = ui_theme(ui)->pad;
    int w = s_sw * 3 / 4;
    int h = (n + 1) * UI_ACTION_MENU_ROW_H + 2 * pad;
    int body = s_sh - 2 * s_bar_h;
    memcpy(s_acts, items, (size_t)n * sizeof(items[0]));
    ui_action_menu_init(&s_menu, (s_sw - w) / 2, s_bar_h + (body - h) / 2, w, h,
                        title, s_acts, n);
    s_mode = MODE_MENU;
}

static void open_quit_menu(void)
{
    /* Esc is the only command key of a keyboard board, so ^O (Write Out) has no key of
     * its own there: it is this menu's fourth entry, which saves and stays. */
    const ui_action_t it[] = {
        { ACT_SAVE_QUIT, "Yes" }, { ACT_QUIT, "No" }, { ACT_CANCEL, "Cancel" },
        { ACT_SAVE, "Write Out" },
    };
    open_menu("Save modified buffer?", it, s_kb ? 4 : 3);
}

static void open_full_menu(void)
{
    const ui_action_t it[] = {
        { ACT_EDIT_LINE, "Edit Line" }, { ACT_INSERT_LINE, "Insert Line Below" },
        { ACT_DELETE_LINE, "Cut Text" }, { ACT_SAVE, "Write Out" },
        { ACT_EXIT, "Exit" }, { ACT_CANCEL, "Cancel" },
    };
    open_menu("nano", it, 6);
}

static void open_line_entry(void)
{
    if (edit_line_len(&s_buf) > EDIT_LINE_MAX - 1) {
        snprintf(s_msg, sizeof(s_msg), "Line too long to edit here");
        return;
    }
    ui_text_entry_init(&s_te, 0, s_bar_h, s_sw, s_sh - 2 * s_bar_h, s_line, NULL,
                       EDIT_LINE_MAX, "> ", false, s_kb, ui_vkbd_backend());
    edit_line_copy(&s_buf, s_line, EDIT_LINE_MAX);
    ui_text_entry_prefill(&s_te, s_line);
    s_mode = MODE_LINE;
}

static void report(int rc, const char *what)
{
    if (rc == -ENOSPC) snprintf(s_msg, sizeof(s_msg), "Buffer full");
    else if (rc < 0)   snprintf(s_msg, sizeof(s_msg), "%s: %s", what, strerror(-rc));
}

/* ----- intents -------------------------------------------------------------- */

/* true: leave the editor. */
static bool menu_intent(const duneos_intent_t *it)
{
    int r = ui_action_menu_intent(&s_menu, it);
    if (r == UI_ACTION_MENU_NONE || r == UI_ACTION_MENU_MOVED) return false;
    s_mode = MODE_EDIT;
    switch (r) {
    case ACT_SAVE:        save(); break;
    case ACT_SAVE_QUIT:   return save() == 0;
    case ACT_QUIT:        return true;
    case ACT_EXIT:
        if (!s_buf.dirty) return true;
        open_quit_menu();
        break;
    case ACT_EDIT_LINE:   open_line_entry(); break;
    case ACT_INSERT_LINE: report(edit_line_insert_below(&s_buf), "Insert"); break;
    case ACT_DELETE_LINE: report(edit_line_delete(&s_buf), "Delete"); break;
    default: break;
    }
    return false;
}

static void line_intent(const duneos_intent_t *it)
{
    switch (ui_text_entry_intent(&s_te, it)) {
    case UI_TEXT_ENTRY_SUBMIT:
        report(edit_line_replace(&s_buf, s_line), "Edit");
        s_mode = MODE_EDIT;
        break;
    case UI_TEXT_ENTRY_CANCEL:
        s_mode = MODE_EDIT;
        break;
    default:
        break;
    }
}

static bool edit_intent(const duneos_intent_t *it)
{
    switch (it->kind) {
    case INPUT_INTENT_BACK:
        if (!s_buf.dirty) return true;
        open_quit_menu();
        return false;
    case INPUT_INTENT_PREV:     edit_move_line(&s_buf, -1); break;
    case INPUT_INTENT_NEXT:     edit_move_line(&s_buf, +1); break;
    default: break;
    }

    if (s_kb) {
        switch (it->kind) {
        case INPUT_INTENT_ALT_PREV: edit_move_byte(&s_buf, -1); break;
        case INPUT_INTENT_ALT_NEXT: edit_move_byte(&s_buf, +1); break;
        case INPUT_INTENT_TEXT:     report(edit_insert(&s_buf, it->ch), "Insert"); break;
        case INPUT_INTENT_VALIDATE: report(edit_insert_newline(&s_buf), "Insert"); break;
        case INPUT_INTENT_ERASE:    edit_erase(&s_buf); break;
        default: break;
        }
    } else {
        if (it->kind == INPUT_INTENT_VALIDATE) open_line_entry();
        else if (it->kind == INPUT_INTENT_MENU) open_full_menu();
    }
    return false;
}

/* ----- start ---------------------------------------------------------------- */

static void join_path(const char *arg, const char *cwd, char *out, size_t n)
{
    if (arg[0] == '/') snprintf(out, n, "%s", arg);
    else if (cwd[0] && cwd[strlen(cwd) - 1] == '/') snprintf(out, n, "%s%s", cwd, arg);
    else snprintf(out, n, "%s/%s", cwd, arg);
}

static void close_display(void)
{
    if (ui) ui_destroy(ui);
    duneos_input_close(&s_in);
    if (g) gfx_close(g);
    ui = NULL;
    g = NULL;
}

/* A refusal is a line on the shell's stderr; started without a shell (from the
 * file explorer) nothing reads that, so it goes on the screen instead. */
static void refuse(int code, const char *msg) __attribute__((noreturn));
static void refuse(int code, const char *msg)
{
    if (getppid() > 1) {
        write(STDERR_FILENO, msg, strlen(msg));
        write(STDERR_FILENO, "\r\n", 2);
    } else if ((g = gfx_open_mode(GFX_MODE_STREAM)) != NULL) {
        if (duneos_input_open(&s_in) == 0 && (ui = ui_create(g)) != NULL) {
            ui_message(ui, "nano", msg);
            ui_flush(ui);
            fd_set r;
            FD_ZERO(&r);
            FD_SET(duneos_input_fd(&s_in), &r);
            struct timeval tv = { REFUSAL_WAIT_S, 0 };
            duneos_input_select(duneos_input_fd(&s_in) + 1, &r, &tv);
        }
        close_display();
    }
    duneos_exit(code);
}

static void load_file(char *block)
{
    char msg[PATH_LEN + 64];
    struct stat st;
    edit_init(&s_buf, block);

    if (stat(s_path, &st) != 0) {
        if (errno != ENOENT) {
            snprintf(msg, sizeof(msg), "nano: %s: %s", s_path, strerror(errno));
            refuse(EDIT_EXIT_REFUSED, msg);
        }
        s_buf.is_new = 1;
        return;
    }
    if (S_ISDIR(st.st_mode)) {
        edit_refusal(msg, sizeof(msg), s_path, EDIT_REFUSE_DIR, 0);
        refuse(EDIT_EXIT_REFUSED, msg);
    }
    if (st.st_size > EDIT_FILE_MAX) {
        edit_refusal(msg, sizeof(msg), s_path, EDIT_REFUSE_LARGE, (long)st.st_size);
        refuse(EDIT_EXIT_REFUSED, msg);
    }

    int fd = open(s_path, O_RDONLY);
    if (fd < 0) {
        snprintf(msg, sizeof(msg), "nano: %s: %s", s_path, strerror(errno));
        refuse(EDIT_EXIT_REFUSED, msg);
    }
    int n = 0, r;
    while (n < EDIT_FILE_MAX + 1 && (r = (int)read(fd, block + n, (size_t)(EDIT_FILE_MAX + 1 - n))) > 0)
        n += r;
    close(fd);

    int rc = edit_load_inplace(&s_buf, n);
    if (rc == -EFBIG) {
        edit_refusal(msg, sizeof(msg), s_path, EDIT_REFUSE_LARGE, n);
        refuse(EDIT_EXIT_REFUSED, msg);
    } else if (rc != 0) {
        edit_refusal(msg, sizeof(msg), s_path, EDIT_REFUSE_BINARY, 0);
        refuse(EDIT_EXIT_REFUSED, msg);
    }
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8];
    char *cwd = NULL;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 8);

    /* Chained from the file explorer or started by `run -b`, the args file is
     * ours and nobody removes it; a foreground child's was already renamed. */
    if (getppid() <= 1) unlink(DUNEOS_EXEC_ARGS_PATH);

    duneos_opts_t o;
    if (duneos_bin_getopts(argc, argv, "", &o) != 0) {
        duneos_bin_badopt("nano", o.bad, EDIT_USAGE);
        duneos_exit(EDIT_EXIT_USAGE);
    }
    if (argc - o.argi != 1) refuse(EDIT_EXIT_USAGE, EDIT_USAGE);
    join_path(argv[o.argi], cwd ? cwd : "/", s_path, sizeof(s_path));

    char *block = malloc(EDIT_BUF_CAP);
    if (!block) refuse(EDIT_EXIT_REFUSED, "nano: out of memory");
    load_file(block);

    g = gfx_open_mode(GFX_MODE_STREAM);
    if (!g) duneos_exit(10);
    if (duneos_input_open(&s_in) != 0) { gfx_close(g); duneos_exit(11); }
    ui = ui_create(g);
    if (!ui) { duneos_input_close(&s_in); gfx_close(g); duneos_exit(10); }
    s_in.st.alt_latch_off = true;

    uint16_t w, h;
    ui_size(ui, &w, &h);
    s_sw = w;
    s_sh = h;
    s_bar_h = GFX_FONT_H + 2 * ui_theme(ui)->pad;
    s_cols = s_sw / GFX_FONT_W;
    if (s_cols > COLS_MAX) s_cols = COLS_MAX;
    s_x0 = (s_sw - s_cols * GFX_FONT_W) / 2;
    s_rows = (s_sh - 2 * s_bar_h) / GFX_FONT_H;
    edit_view_init(&s_view, s_cols, s_rows);
    s_kb = duneos_input_has_keyboard(&s_in.topo);

    s_mode = MODE_EDIT;
    draw_all();

    bool quit = false;
    while (!quit) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int n = duneos_input_read(&s_in, it, INPUT_INTENT_BATCH_MAX);
        if (n < 0) break;
        if (n == 0) continue;
        s_msg[0] = '\0';
        for (int i = 0; i < n && !quit; i++) {
            if (s_mode == MODE_MENU)      quit = menu_intent(&it[i]);
            else if (s_mode == MODE_LINE) line_intent(&it[i]);
            else                          quit = edit_intent(&it[i]);
        }
        if (!quit) draw_all();
    }

    close_display();
    free(block);
    duneos_exit(0);
}
