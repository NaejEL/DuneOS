#pragma once

/*
 * DuneOS SDK — libui: a minimal retained-less widget toolkit on top of libgfx.
 *
 * Goal: give every app a consistent, themeable look (think a very small GTK)
 * without the memory cost of a full toolkit. Widgets are plain structs the
 * caller owns; libui only draws them and runs their navigation logic. There
 * is no global state, no allocation per widget, and no LVGL.
 *
 * Why not LVGL: a DuneOS app's code lives in a shared 64 KiB IRAM exec pool
 * (see kernel/duneos_loader). LVGL's .text alone overflows it. libui is a few
 * KiB of code and is meant to be linked into the app like any other SDK source.
 *
 * Drawing goes through a gfx_ctx_t (see <duneos/gfx.h>). libui works in either
 * gfx mode; in GFX_MODE_BUFFERED the caller must ui_flush() to present a frame,
 * in GFX_MODE_STREAM every call paints immediately, except on a /dev/fb0 board where
 * it paints the kernel framebuffer and ui_flush() presents it (one per update).
 * In GFX_MODE_AUTO / BANDED (ADR 058) draw the whole screen inside a gfx_frame
 * callback: libui clips to the band like any gfx_* call, and the frame flushes.
 * Each widget draw touches only its own rectangle, so after one full repaint a
 * navigation step can redraw just the affected widget — cheap even over SPI.
 *
 * Usage:
 *   gfx_ctx_t *g = gfx_open_mode(GFX_MODE_STREAM);
 *   ui_t *ui = ui_create(g);
 *   ui_clear(ui);
 *   ui_titlebar(ui, "Launcher");
 *   ui_list_t list;
 *   ui_list_init(&list, 0, 12, 240, 135 - 24);
 *   ui_list_set_items(&list, names, n);
 *   ui_list_draw(ui, &list);
 *   ui_statusbar(ui, "Up/Down  Enter=run");
 *   ui_flush(ui);
 *   ... read keys, feed ui_list_key(), redraw on change ...
 */

#include <stdint.h>
#include <stdbool.h>
#include "duneos/gfx.h"
#include "duneos/input_ioctl.h"
#include "duneos/ui_text_scale.h"

/* ----- theme ------------------------------------------------------------- */

typedef struct {
    uint16_t bg;          /* screen background                         */
    uint16_t fg;          /* default text                             */
    uint16_t accent;      /* selection / highlight fill               */
    uint16_t accent_fg;   /* text drawn on accent                     */
    uint16_t bar_bg;      /* title / status bar fill                  */
    uint16_t bar_fg;      /* title / status bar text                  */
    uint16_t panel_bg;    /* ui_panel fill                            */
    uint16_t border;      /* panel / divider lines                    */
    uint8_t  pad;         /* inner padding, px                        */
    uint16_t bar_over;    /* bar fill laid over a wallpaper            */
    uint8_t  bar_alpha;   /* its opacity, 0..GFX_ALPHA_MAX             */
    uint16_t shadow;      /* behind a text drawn without a box         */
} ui_theme_t;

/* A dark navy palette to copy and tweak; ui_create() no longer starts on it. */
ui_theme_t ui_theme_default(void);

/* The libui palette of one of the system themes (<duneos/ui_themes.h>,
 * link $SDK/ui/ui_themes.c to look one up): the panel colour fills the bars and
 * panels, the line colour is the border. */
struct ui_theme_def;
ui_theme_t ui_theme_from_def(const struct ui_theme_def *def);

/* ----- context ----------------------------------------------------------- */

typedef struct ui ui_t;

/* Borrow an open gfx context. Does not take ownership — the caller still
 * gfx_close()s it. Starts on the system theme (ui_icon_theme(), SETTINGS-02);
 * ui_set_theme() overrides it. Returns NULL on allocation failure or if gfx is
 * NULL. */
ui_t *ui_create(gfx_ctx_t *gfx);
void  ui_destroy(ui_t *ui);

void              ui_set_theme(ui_t *ui, const ui_theme_t *theme);
const ui_theme_t *ui_theme(const ui_t *ui);
void              ui_size(const ui_t *ui, uint16_t *w, uint16_t *h);

/* The borrowed gfx context (for widgets that need raw blits, e.g. ui_carousel). */
gfx_ctx_t *ui_gfx(const ui_t *ui);

/* Responsive layout helpers (ADR 024): derive sizes from the screen rather than
 * hardcoding pixels, so an app lays out correctly on any board's panel.
 *   ui_pct_w(ui, 50)  → half the screen width, etc. */
int ui_screen_w(const ui_t *ui);
int ui_screen_h(const ui_t *ui);
int ui_pct_w(const ui_t *ui, int pct);
int ui_pct_h(const ui_t *ui, int pct);

/* Present the frame (gfx_flush passthrough; no-op in STREAM mode). */
void ui_flush(ui_t *ui);

typedef struct { int x, y, w, h; } ui_rect_t;

/* Present one rectangle after a partial repaint (gfx_region passthrough): on
 * /dev/fb0 a flush of that rectangle only. */
void ui_flush_rect(ui_t *ui, const ui_rect_t *r);

/* ----- over a wallpaper -------------------------------------------------- */

/*
 * By default every widget paints opaque: a bar is `bar_bg`, a label fills a box of
 * its background colour first, an icon is a rectangle. An app can let the picture
 * behind its widgets (the launcher's wallpaper) show through, in two steps.
 *
 * ui_set_blend() hands libui the blend table, &gfx_blend_ops (<duneos/gfx.h>): libui
 * does not link the blend itself, so an app that never calls it carries none of it
 * (link $SDK/display/gfx_alpha.c). That is what lets a widget blend an image that
 * has alpha (ui_carousel_t.alpha_fn). `backdrop`, if set, repaints what lies behind
 * a rectangle just before a bar is laid over it, so a repaint of the bar does not
 * blend over its previous self.
 *
 * ui_set_over(ui, true) is the app saying there is a picture behind: then
 *   - the bars are laid over it translucent, in the theme's `bar_over` colour at
 *     `bar_alpha` (the theme's bar roles, <duneos/ui_themes.h>);
 *   - text is drawn without a box, one pixel of the theme's `shadow` colour behind
 *     it so it reads on any picture.
 * Without a picture, leave it off: the bars stay opaque.
 *
 * Both take effect only where the pixels under can be read (gfx_can_blend()): on a
 * context that cannot, which is the streaming CardPuter launcher, every call keeps
 * its opaque form and ui_blend() and ui_over() answer NULL and false. NULL `ops`
 * turns the blend off.
 */
typedef void (*ui_backdrop_fn)(ui_t *ui, int x, int y, int w, int h, void *ctx);
void ui_set_blend(ui_t *ui, const gfx_blend_ops_t *ops, ui_backdrop_fn backdrop,
                  void *ctx);
void ui_set_over(ui_t *ui, bool over);

/* The blend table where it can be used right now, else NULL. */
const gfx_blend_ops_t *ui_blend(const ui_t *ui);

/* True when bars are translucent and text boxless right now. */
bool ui_over(const ui_t *ui);

/* A bar's fill: `bar_bg` opaque, or over a wallpaper the backdrop, then `bar_over`
 * at `bar_alpha`. */
void ui_bar_fill(ui_t *ui, int x, int y, int w, int h);

/* gfx_text(), or over a wallpaper the boxed-less shadowed text: `bg` is then
 * not drawn. */
void ui_text(ui_t *ui, int x, int y, const char *s, uint16_t fg, uint16_t bg);

/* The glyph scale of the labels, the bars and ui_message (<duneos/ui_text_scale.h>):
 * 1 by default; a screen built for a large panel sets ui_text_scale(ui_short_side(w, h)). Widgets
 * that lay their own rows out (lists, text views, input lines, spans) keep the 8 px
 * glyph and are not meant for a scaled ui_t. Over a wallpaper (ui_over) text stays 1x.
 * On a board that can only be scale 1 these are constants and cost nothing. */
#ifdef UI_TEXT_SCALE_FIXED_ONE
static inline void ui_set_text_scale(ui_t *ui, int scale) { (void)ui; (void)scale; }
static inline int  ui_glyph_w(const ui_t *ui) { (void)ui; return GFX_FONT_W; }
static inline int  ui_glyph_h(const ui_t *ui) { (void)ui; return GFX_FONT_H; }
#else
void ui_set_text_scale(ui_t *ui, int scale);
int  ui_glyph_w(const ui_t *ui);
int  ui_glyph_h(const ui_t *ui);
#endif

/* ----- primitives -------------------------------------------------------- */

typedef enum {
    UI_ALIGN_LEFT = 0,
    UI_ALIGN_CENTER,
    UI_ALIGN_RIGHT,
} ui_align_t;

/* Fill the whole screen with the theme background. */
void ui_clear(ui_t *ui);

/* Filled rectangle in panel_bg, optional 1px border. */
void ui_panel(ui_t *ui, int x, int y, int w, int h, bool border);

/* One line of text aligned within [x, x+w). Truncated to fit; never wraps. */
void ui_label(ui_t *ui, int x, int y, int w, const char *s,
              ui_align_t align, uint16_t fg, uint16_t bg);

/* Full-width bar at the top showing centred title text. */
void ui_titlebar(ui_t *ui, const char *title);

/* Where the text of a bar at the top or the bottom of the screen starts, and how far from the right it ends: the
 * theme's padding, and on a panel with rounded corners (board.yaml display.corner_radius) also what the corner hides
 * at that height. `th` is ui_theme(ui). */
#ifdef DUNEOS_DISPLAY_CORNER_RADIUS
int ui_bar_side(const ui_t *ui);
#define UI_BAR_SIDE(ui, th)  ui_bar_side(ui)
#else
#define UI_BAR_SIDE(ui, th)  ((th)->pad)
#endif

/* Full-width bar at the bottom showing left-aligned hint text. */
void ui_statusbar(ui_t *ui, const char *text);

/*
 * System status bar at the TOP: an optional app title on the left, and on the
 * right the ambient indicators (WiFi signal, battery, modifier locks, clock)
 * read from their tmpfs producers (ADR 027). Each slot renders only if its
 * producer is present — no WiFi glyph until WiFi runs, no clock until the
 * realtime clock is set. Drawn opt-in by the foreground app, in place of
 * ui_titlebar; games omit it to keep the whole panel. Requires linking
 * $SDK/ui/ui_statusbar.c. title may be NULL for indicators only.
 */
void ui_statusbar_top(ui_t *ui, const char *title);

/* Poll the bar's ambient inputs (modifiers, WiFi, battery, clock) and repaint
 * via ui_statusbar_top only when one changed since the last call. Call it from
 * the app's idle tick — one-shot modifiers arm on key RELEASE without emitting
 * an input event, so event-driven repaints alone cannot track the indicator.
 * Returns 1 if it repainted, 0 otherwise. */
int ui_statusbar_top_poll(ui_t *ui, const char *title);

/* Clear the screen and draw a centred title + body (split on '\n'). Handy for
 * "Loading…" / error / empty-state screens. body may be NULL. */
void ui_message(ui_t *ui, const char *title, const char *body);

/* ----- list / menu widget ------------------------------------------------ */

typedef struct {
    int x, y, w, h;             /* geometry in px                          */
    int row_h;                  /* row height in px (>= 8); init sets 13   */
    const char *const *items;   /* borrowed array of NUL-terminated labels */
    int count;
    int sel;                    /* selected index, clamped to [0,count-1]  */
    int top;                    /* first visible row (scroll offset)       */
} ui_list_t;

/* row_h defaults to 13; override the field after init to change row height. */
void ui_list_init(ui_list_t *l, int x, int y, int w, int h);
void ui_list_set_items(ui_list_t *l, const char *const *items, int count);
void ui_list_draw(ui_t *ui, const ui_list_t *l);

typedef enum {
    UI_LIST_NONE = 0,   /* key ignored, no state change                    */
    UI_LIST_MOVED,      /* selection or scroll changed — redraw the list   */
    UI_LIST_SELECT,     /* Enter pressed on items[sel]                     */
    UI_LIST_CANCEL,     /* Esc pressed                                     */
} ui_list_event_t;

/* Feed a key code (KEY_UP/KEY_DOWN/KEY_ENTER/KEY_ESC from <duneos/input_ioctl.h>).
 * Updates sel/top and reports what happened. UP/DOWN wrap around the ends. */
ui_list_event_t ui_list_key(ui_list_t *l, uint16_t key);

/* Portable entry point: feed an intent from sdk/input instead of a key code, so
 * one .dap navigates a keyboard board and a rotary board alike. Behaviour is
 * ui_list_key's — this only names the gesture rather than the hardware. */
ui_list_event_t ui_list_intent(ui_list_t *l, const duneos_intent_t *it);

/* ----- text view widget (scrolling line buffer) -------------------------- */

/*
 * A terminal-style scrolling text area. The caller owns the line storage: a
 * flat buffer of `max_lines * stride` bytes, each line a NUL-terminated slot
 * of `stride` bytes. push() appends a line (overwriting the oldest when full);
 * draw() shows the most recent lines that fit, newest at the bottom.
 */
typedef struct {
    int   x, y, w, h;
    int   row_h;        /* row height in px (>= 8); init sets 8 */
    char *buf;          /* caller storage: max_lines * stride bytes */
    int   max_lines;
    int   stride;       /* bytes per line slot (text + NUL) */
    int   count;        /* lines currently stored (<= max_lines) */
    int   head;         /* ring index of the oldest stored line */
} ui_textview_t;

void ui_textview_init(ui_textview_t *tv, int x, int y, int w, int h,
                      char *buf, int max_lines, int stride);
void ui_textview_clear(ui_textview_t *tv);
void ui_textview_push(ui_textview_t *tv, const char *line);   /* truncates to stride-1 */
void ui_textview_draw(ui_t *ui, const ui_textview_t *tv);

/* ----- input line widget ------------------------------------------------- */

/*
 * A single editable line with a prompt and a block cursor. The caller owns the
 * text buffer (`buf`, capacity `cap`). Feed key codes to ui_input_key().
 */
typedef struct {
    int         x, y, w;
    const char *prompt;   /* drawn before the text, e.g. "$ " (may be NULL) */
    char       *buf;      /* caller storage */
    int         cap;      /* buf capacity incl NUL */
    int         len;      /* current text length */
    int         pos;      /* cursor index in buf, 0..len */
} ui_input_t;

void ui_input_init(ui_input_t *in, int x, int y, int w,
                   char *buf, int cap, const char *prompt);
void ui_input_clear(ui_input_t *in);
void ui_input_draw(ui_t *ui, const ui_input_t *in);

typedef enum {
    UI_INPUT_NONE = 0,    /* key ignored                                     */
    UI_INPUT_CHANGED,     /* text edited (printable / backspace) — redraw    */
    UI_INPUT_SUBMIT,      /* Enter — read in->buf                            */
    UI_INPUT_CANCEL,      /* Esc                                             */
} ui_input_event_t;

/* Printable ASCII appends; KEY_BACKSPACE deletes; KEY_ENTER submits;
 * KEY_ESC cancels. */
ui_input_event_t ui_input_key(ui_input_t *in, uint16_t key);

/* Portable entry point — see ui_list_intent. INPUT_INTENT_TEXT inserts it->ch. */
ui_input_event_t ui_input_intent(ui_input_t *in, const duneos_intent_t *it);

/* ----- colored spans ----------------------------------------------------- */

/* One run of text with its own colour. */
typedef struct {
    const char *text;
    uint16_t    fg;
} ui_span_t;

/*
 * Draw a sequence of colour-coded text runs left-to-right on one 8px row,
 * filling [x, x+w) with bg first. Runs are clipped to the right edge. Handy for
 * mixed-colour lines (e.g. an I2C decode: address in one colour, data in
 * another, ACK/NACK in a third). For a single colour use ui_label instead.
 */
void ui_spans(ui_t *ui, int x, int y, int w,
              const ui_span_t *spans, int n, uint16_t bg);
