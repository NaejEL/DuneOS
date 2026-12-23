/*
 * files — graphical file explorer (ranger-style).
 *
 * Two panes: a directory listing on the left, a live preview of the selected
 * entry on the right. VALIDATE enters a directory or opens a file; the parent is
 * Left on a keyboard, BACK without one. Opening a file gives a full-screen
 * viewer built on libui widgets: ui_pager (scrollable text), ui_hexview
 * (hexdump for binaries), or a blitted picture for .dr rasters. Reusing the
 * widgets keeps viewers consistent across apps (see also i2cscope).
 *
 * The root "/" is the sysbin LittleFS; overlay mounts (/sd /tmp /dev /data)
 * are not physical entries there, so they are appended like ls does. Layout
 * sizes derive from the screen (ADR 024), so the same .dap fits any panel.
 */

#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE   /* DT_REG and DT_DIR of <dirent.h> */
#endif

#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include <dirent.h>
#include <sys/stat.h>

#include "duneos/input.h"
#include "duneos/gfx.h"
#include "duneos/ui.h"
#include "duneos/ui_pager.h"
#include "duneos/ui_hexview.h"
#include "duneos/image.h"
#include "duneos/libdune.h"

#define PATH_LEN   256
#define NAME_LEN   48
#define MAX_ENTS   64
#define FILE_CAP   4096   /* bytes peeked into a file (preview + viewer window) */

#define C_DIR   GFX_RGB(120, 175, 255)
#define C_FILE  GFX_RGB(220, 220, 220)
#define C_DIM   GFX_RGB(130, 140, 160)

enum { K_TEXT, K_HEX, K_IMAGE };

static gfx_ctx_t *g;
static ui_t      *ui;
static duneos_input_t s_in;
static uint16_t   s_sw, s_sh;
static int        s_bar_h, s_lw;

static char       s_cwd[PATH_LEN] = "/";
typedef struct { char name[NAME_LEN]; uint8_t is_dir; } entry_t;
static entry_t    s_ent[MAX_ENTS];
static char       s_disp[MAX_ENTS][NAME_LEN + 2];
static const char *s_disp_ptr[MAX_ENTS];
static int        s_nent;

static ui_list_t    s_list;
static ui_pager_t   s_pager;
static ui_hexview_t s_hex;

static unsigned char s_buf[FILE_CAP];
static int        s_buflen;

enum { MODE_BROWSE, MODE_VIEW };
static int  s_mode;
static int  s_view_kind;
static char s_view_path[PATH_LEN];

/* Where the explorer left off when it hands the file to the editor, for the
 * relaunch the supervisor makes once the editor exits (ADR 031). */
#define LAST_PATH   "/tmp/.files_last"
#define EXEC_ARGS_PATH "/tmp/.exec_args"
#define ARGS_LEN    512   /* what a bin reads of it (bin_args.h) */
#define EDIT_APP    "nano"
static const char *const k_app_dirs[] = { "/bin", "/sd/bin", "/sd/apps" };
static bool s_relaunched;
static char s_note[40];

/* ----- path + listing ---------------------------------------------------- */

static void full_path(const char *name, char *out)
{
    if (strcmp(s_cwd, "/") == 0) snprintf(out, PATH_LEN, "/%s", name);
    else                         snprintf(out, PATH_LEN, "%s/%s", s_cwd, name);
}

static void add_entry(const char *name, int is_dir)
{
    if (s_nent >= MAX_ENTS) return;
    entry_t *e = &s_ent[s_nent];
    snprintf(e->name, NAME_LEN, "%s", name);
    e->is_dir = (uint8_t)is_dir;
    snprintf(s_disp[s_nent], NAME_LEN + 2, "%s%s", name, is_dir ? "/" : "");
    s_disp_ptr[s_nent] = s_disp[s_nent];
    s_nent++;
}

static void scan_dir(void)
{
    s_nent = 0;
    DIR *d = opendir(s_cwd);
    if (d) {
        struct dirent *e;
        while (s_nent < MAX_ENTS && (e = readdir(d)) != NULL) {
            if (e->d_name[0] == '\0' ||
                strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
                continue;
            int is_dir = e->d_type == DT_DIR;
            if (e->d_type != DT_DIR && e->d_type != DT_REG) {
                char p[PATH_LEN];
                full_path(e->d_name, p);
                struct stat st;
                is_dir = (stat(p, &st) == 0 && S_ISDIR(st.st_mode));
            }
            add_entry(e->d_name, is_dir);
        }
        closedir(d);
    }
    /* Overlay mounts (/sd /tmp /dev /data) are not physical root entries. */
    if (strcmp(s_cwd, "/") == 0) {
        char mounts[8][32];
        int n = duneos_vfs_list_mounts(mounts, 8);
        for (int i = 0; i < n; i++) {
            if (strcmp(mounts[i], "/") == 0 || mounts[i][0] != '/') continue;
            if (strchr(mounts[i] + 1, '/') != NULL) continue;   /* skip nested (/dev/ttyGS0) */
            add_entry(mounts[i] + 1, 1);
        }
    }
    ui_list_set_items(&s_list, s_disp_ptr, s_nent);
}

static void go_into(const char *name)
{
    if (strcmp(s_cwd, "/") == 0) {
        char tmp[PATH_LEN];
        snprintf(tmp, sizeof(tmp), "/%s", name);
        snprintf(s_cwd, sizeof(s_cwd), "%s", tmp);
    } else {
        size_t l = strlen(s_cwd);
        snprintf(s_cwd + l, sizeof(s_cwd) - l, "/%s", name);
    }
}

static void go_parent(void)
{
    char *slash = strrchr(s_cwd, '/');
    if (!slash || slash == s_cwd) { s_cwd[0] = '/'; s_cwd[1] = '\0'; return; }
    *slash = '\0';
}

/* ----- type detection ---------------------------------------------------- */

static int has_dr_ext(const char *n)
{
    int L = (int)strlen(n);
    return L >= 3 && n[L-3] == '.' && (n[L-2]|0x20) == 'd' && (n[L-1]|0x20) == 'r';
}

static int classify(const char *name, const unsigned char *b, int n)
{
    if (has_dr_ext(name)) return K_IMAGE;
    int printable = 0;
    for (int i = 0; i < n; i++) {
        unsigned char c = b[i];
        if (c == '\n' || c == '\r' || c == '\t' || (c >= 0x20 && c < 0x7f)) printable++;
    }
    return (n > 0 && printable * 100 / n >= 90) ? K_TEXT : K_HEX;
}

static int peek_file(const char *path)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) { s_buflen = 0; return -1; }
    int n = read(fd, s_buf, FILE_CAP);
    close(fd);
    s_buflen = (n > 0) ? n : 0;
    return s_buflen;
}

/* ----- hints ------------------------------------------------------------ */

/* Appends "  <control>=<what>" when the board can produce the intent, and
 * nothing when it cannot: a hint never names a control the board lacks. */
static void hint_add(char *buf, size_t cap, uint8_t intent, const char *what)
{
    const char *ctl = duneos_input_intent_label(&s_in.topo, intent);
    if (!ctl) return;
    size_t l = strlen(buf);
    if (l < cap) snprintf(buf + l, cap - l, "%s%s=%s", l ? "  " : "", ctl, what);
}

/* A wheel names both directions with one word ("Turn"); a keyboard has two. */
static void hint_scroll(char *buf, size_t cap)
{
    const char *up = duneos_input_intent_label(&s_in.topo, INPUT_INTENT_PREV);
    const char *dn = duneos_input_intent_label(&s_in.topo, INPUT_INTENT_NEXT);
    if (!up || !dn) return;
    size_t l = strlen(buf);
    if (l >= cap) return;
    if (strcmp(up, dn) == 0) snprintf(buf + l, cap - l, "%s%s=scroll", l ? "  " : "", up);
    else snprintf(buf + l, cap - l, "%s%s/%s=scroll", l ? "  " : "", up, dn);
}

static void preview_hint(int px, int py, const char *what, uint16_t bg)
{
    const char *ctl = duneos_input_intent_label(&s_in.topo, INPUT_INTENT_VALIDATE);
    if (!ctl) return;
    char h[24];
    snprintf(h, sizeof(h), "%s: %s", ctl, what);
    gfx_text(g, px, py, h, C_DIM, bg);
}

/* ----- browse view ------------------------------------------------------- */

static void draw_preview(void)
{
    int px = s_lw + 4, py = s_bar_h + 2;
    uint16_t bg = ui_theme(ui)->bg, fg = ui_theme(ui)->fg;
    gfx_rect(g, s_lw + 2, s_bar_h, s_sw - s_lw - 2, s_sh - 2 * s_bar_h, bg);

    if (s_nent == 0) { gfx_text(g, px, py, "(empty)", C_DIM, bg); return; }

    entry_t *e = &s_ent[s_list.sel];
    char path[PATH_LEN];
    full_path(e->name, path);
    char lbl[40];

    if (e->is_dir) {
        gfx_text(g, px, py, "<DIR>", C_DIR, bg);
        int cnt = 0;
        DIR *d = opendir(path);
        if (d) {
            struct dirent *de;
            while ((de = readdir(d)) != NULL) {
                if (de->d_name[0] != '.') cnt++;
            }
            closedir(d);
        }
        snprintf(lbl, sizeof(lbl), "%d items", cnt);
        gfx_text(g, px, py + 12, lbl, fg, bg);
        preview_hint(px, py + 26, "open", bg);
        return;
    }

    if (peek_file(path) <= 0 && !has_dr_ext(e->name)) {
        gfx_text(g, px, py, "(empty)", C_DIM, bg);
        return;
    }
    int kind = classify(e->name, s_buf, s_buflen);
    if (kind == K_IMAGE) {
        uint16_t iw, ih;
        if (duneos_image_info_dr(path, &iw, &ih) == 0)
            snprintf(lbl, sizeof(lbl), "image %ux%u", iw, ih);
        else
            snprintf(lbl, sizeof(lbl), "image");
        gfx_text(g, px, py, lbl, C_FILE, bg);
        preview_hint(px, py + 14, "view", bg);
    } else if (kind == K_TEXT) {
        ui_pager_init(&s_pager, px, py, s_sw - px - 2, s_sh - 2 * s_bar_h - 4);
        ui_pager_set(&s_pager, (const char *)s_buf, s_buflen);
        ui_pager_draw(ui, &s_pager);
    } else {
        snprintf(lbl, sizeof(lbl), "binary %d B", s_buflen);
        gfx_text(g, px, py, lbl, C_FILE, bg);
        preview_hint(px, py + 14, "hex", bg);
    }
}

static void draw_browse(void)
{
    ui_clear(ui);
    ui_titlebar(ui, s_cwd);
    gfx_rect(g, s_lw, s_bar_h, 1, s_sh - 2 * s_bar_h, ui_theme(ui)->border);
    ui_list_draw(ui, &s_list);
    draw_preview();
    char hint[48] = "";
    hint_add(hint, sizeof(hint), INPUT_INTENT_VALIDATE, "open");
    if (duneos_input_has_keyboard(&s_in.topo)) {
        hint_add(hint, sizeof(hint), INPUT_INTENT_ALT_PREV, "up");
        hint_add(hint, sizeof(hint), INPUT_INTENT_BACK, "quit");
    } else {
        hint_add(hint, sizeof(hint), INPUT_INTENT_BACK,
                 strcmp(s_cwd, "/") == 0 ? "quit" : "up");
    }
    ui_statusbar(ui, hint);
    ui_flush(ui);
}

/* ----- full-screen viewer (libui widgets) -------------------------------- */

static void draw_view(void)
{
    ui_clear(ui);
    char *base = strrchr(s_view_path, '/');
    ui_titlebar(ui, base ? base + 1 : s_view_path);

    char hint[64] = "";
    if (s_view_kind == K_TEXT) {
        hint_add(hint, sizeof(hint), INPUT_INTENT_VALIDATE, "nano");
        hint_add(hint, sizeof(hint), INPUT_INTENT_BACK, "back");
        char scroll[24] = "";
        hint_scroll(scroll, sizeof(scroll));
        if (scroll[0] && strlen(scroll) + 2 + strlen(hint) <= 28) {
            char all[64];
            snprintf(all, sizeof(all), "%s  %s", scroll, hint);
            snprintf(hint, sizeof(hint), "%s", all);
        }
    } else {
        if (s_view_kind != K_IMAGE) hint_scroll(hint, sizeof(hint));
        hint_add(hint, sizeof(hint), INPUT_INTENT_BACK, "back");
    }
    if (s_note[0]) snprintf(hint, sizeof(hint), "%s", s_note);

    if (s_view_kind == K_IMAGE) {
        uint16_t iw, ih;
        if (duneos_image_info_dr(s_view_path, &iw, &ih) == 0) {
            int x = ((int)s_sw - (int)iw) / 2;
            int y = s_bar_h + ((s_sh - 2 * s_bar_h) - (int)ih) / 2;
            if (x < 0) x = 0;
            if (y < s_bar_h) y = s_bar_h;
            duneos_image_blit_dr(g, x, y, s_view_path);
        }
    } else if (s_view_kind == K_TEXT) {
        ui_pager_draw(ui, &s_pager);
    } else {
        ui_hexview_draw(ui, &s_hex);
    }
    ui_statusbar(ui, hint);
    ui_flush(ui);
}

static void open_view(void)
{
    const char *slash = strrchr(s_view_path, '/');
    const char *name = slash ? slash + 1 : s_view_path;
    if (peek_file(s_view_path) <= 0 && !has_dr_ext(name)) return;
    s_view_kind = classify(name, s_buf, s_buflen);

    int vx = 2, vy = s_bar_h + 2, vw = s_sw - 4, vh = s_sh - 2 * s_bar_h - 2;
    if (s_view_kind == K_TEXT) {
        ui_pager_init(&s_pager, vx, vy, vw, vh);
        ui_pager_set(&s_pager, (const char *)s_buf, s_buflen);
    } else if (s_view_kind == K_HEX) {
        ui_hexview_init(&s_hex, vx, vy, vw, vh);
        ui_hexview_set(&s_hex, s_buf, s_buflen);
    }
    s_mode = MODE_VIEW;
    draw_view();
}

static void open_file(entry_t *e)
{
    full_path(e->name, s_view_path);
    open_view();
}

/* ----- handing a text file to the editor --------------------------------- */

static int app_path(const char *name, char *out, int cap)
{
    for (unsigned i = 0; i < sizeof(k_app_dirs) / sizeof(k_app_dirs[0]); i++) {
        struct stat st;
        snprintf(out, (size_t)cap, "%s/%s.dap", k_app_dirs[i], name);
        if (stat(out, &st) == 0) return 0;
    }
    out[0] = '\0';
    return -1;
}

/* A parent relaunched by the ADR 031 watch comes back with restart: always,
 * and the watch is depth-1: once the explorer has handed off to the editor, the
 * launcher that opened it is no longer armed to come back. */
static bool relaunched_by_watch(void)
{
    duneos_slot_info_t slots[8];
    int n = duneos_supervisor_list_slots(slots, 8);
    for (int i = 0; i < n; i++)
        if (slots[i].active && strcmp(slots[i].name, "files") == 0)
            return slots[i].restart_policy == DUNEOS_RESTART_ALWAYS;
    return false;
}

static int write_small(const char *path, const char *data, int n)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -errno;
    int w = (int)write(fd, data, (size_t)n);
    int e = errno;
    int c = close(fd);
    if (w != n || c < 0) { unlink(path); return -(w < 0 ? e : EIO); }
    return 0;
}

static int pass_path_to_editor(const char *path)
{
    char a[ARGS_LEN];
    int n = snprintf(a, sizeof(a), "/\n2\n" EDIT_APP "\n%s\n", path);
    if (n <= 0 || n >= (int)sizeof(a)) return -ENAMETOOLONG;
    return write_small(EXEC_ARGS_PATH, a, n);
}

static void release(void)
{
    ui_destroy(ui);
    duneos_input_close(&s_in);
    gfx_close(g);
}

static void note(const char *msg)
{
    snprintf(s_note, sizeof(s_note), "%s", msg);
    draw_view();
}

static void edit_viewed_file(void)
{
    char edit[PATH_LEN];
    if (app_path(EDIT_APP, edit, PATH_LEN) != 0) { note("nano is not installed"); return; }
    if (pass_path_to_editor(s_view_path) != 0) { note("cannot pass the file to nano"); return; }

    if (getppid() > 1) {
        int pid = 0, code = 0, rc = duneos_child_spawn(edit, &pid);
        if (rc != 0) { unlink(EXEC_ARGS_PATH); note("cannot start nano"); return; }
        while ((rc = duneos_child_wait(pid, &code, NULL, NULL, UINT32_MAX)) == -ETIMEDOUT) {}
        open_view();
        if (code != 0) note("nano refused the file");
        return;
    }

    write_small(LAST_PATH, s_view_path, (int)strlen(s_view_path));
    release();
    duneos_supervisor_chain(edit);
    duneos_exit(0);
}

static void restore_last(void)
{
    char p[PATH_LEN];
    int fd = open(LAST_PATH, O_RDONLY);
    if (fd < 0) return;
    int n = (int)read(fd, p, sizeof(p) - 1);
    close(fd);
    unlink(LAST_PATH);
    if (n <= 0 || !s_relaunched) return;
    p[n] = '\0';

    char *slash = strrchr(p, '/');
    if (!slash) return;
    if (slash == p) { s_cwd[0] = '/'; s_cwd[1] = '\0'; }
    else { *slash = '\0'; snprintf(s_cwd, sizeof(s_cwd), "%s", p); }
    scan_dir();
    for (int i = 0; i < s_nent; i++) {
        if (strcmp(s_ent[i].name, slash + 1) != 0) continue;
        int rows = s_list.h / s_list.row_h;
        s_list.sel = i;
        s_list.top = i - rows / 2 > 0 ? i - rows / 2 : 0;
        break;
    }
}

/* ----- input ------------------------------------------------------------ */

static void enter_selected(bool open_files)
{
    if (s_nent <= 0) return;
    entry_t *e = &s_ent[s_list.sel];
    if (e->is_dir) { go_into(e->name); scan_dir(); draw_browse(); }
    else if (open_files) open_file(e);
}

static void leave_dir(void)
{
    if (strcmp(s_cwd, "/") != 0) { go_parent(); scan_dir(); draw_browse(); }
}

/* `kb` decides what the ALT pair means. On a keyboard it is Left/Right, which
 * mean parent/enter (or back, in the viewer). Without a keyboard its only
 * source is a wheel under the double-click latch, and a latched wheel must keep
 * moving or scrolling rather than walk the directory tree. */
static void view_intent(const duneos_intent_t *it, bool kb)
{
    s_note[0] = '\0';
    if (it->kind == INPUT_INTENT_VALIDATE && s_view_kind == K_TEXT) {
        edit_viewed_file();
        return;
    }
    if (it->kind == INPUT_INTENT_BACK || (kb && it->kind == INPUT_INTENT_ALT_PREV)) {
        s_mode = MODE_BROWSE;
        draw_browse();
        return;
    }
    if (kb && it->kind == INPUT_INTENT_ALT_NEXT) return;
    if (s_view_kind == K_TEXT)     { if (ui_pager_intent(&s_pager, it)) draw_view(); }
    else if (s_view_kind == K_HEX) { if (ui_hexview_intent(&s_hex, it)) draw_view(); }
}

/* Returns false when the app should quit. */
static bool browse_intent(const duneos_intent_t *it, bool kb)
{
    switch (it->kind) {
    case INPUT_INTENT_VALIDATE:
        enter_selected(true);
        return true;
    case INPUT_INTENT_BACK:
        if (kb || strcmp(s_cwd, "/") == 0) return false;
        leave_dir();
        return true;
    case INPUT_INTENT_ALT_PREV:
        if (kb) { leave_dir(); return true; }
        break;
    case INPUT_INTENT_ALT_NEXT:
        if (kb) { enter_selected(false); return true; }
        break;
    case INPUT_INTENT_PREV:
    case INPUT_INTENT_NEXT:
        break;
    default:
        return true;
    }
    if (ui_list_intent(&s_list, it) == UI_LIST_MOVED) {
        ui_list_draw(ui, &s_list);
        draw_preview();
        ui_flush(ui);
    }
    return true;
}

/* ----- main -------------------------------------------------------------- */

void app_main(void)
{
    g = gfx_open_mode(GFX_MODE_STREAM);
    if (!g) duneos_exit(10);
    if (duneos_input_open(&s_in) != 0) { gfx_close(g); duneos_exit(11); }
    ui = ui_create(g);
    if (!ui) { duneos_input_close(&s_in); gfx_close(g); duneos_exit(10); }

    ui_size(ui, &s_sw, &s_sh);
    s_bar_h = 8 + 2 * ui_theme(ui)->pad;
    s_lw    = s_sw * 44 / 100;

    ui_list_init(&s_list, 0, s_bar_h, s_lw, s_sh - 2 * s_bar_h);
    s_relaunched = relaunched_by_watch();
    scan_dir();
    restore_last();
    draw_browse();

    bool kb = duneos_input_has_keyboard(&s_in.topo);
    for (;;) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int n = duneos_input_read(&s_in, it, INPUT_INTENT_BATCH_MAX);
        for (int i = 0; i < n; i++) {
            if (s_mode == MODE_VIEW) view_intent(&it[i], kb);
            else if (!browse_intent(&it[i], kb)) goto done;
        }
    }

done:;
    char home[PATH_LEN];
    bool chain = s_relaunched && app_path("launcher", home, PATH_LEN) == 0;
    release();
    if (chain) duneos_supervisor_chain(home);
    duneos_exit(0);
}
