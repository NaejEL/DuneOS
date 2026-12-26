/*
 * libui — pager widget. See <duneos/ui_pager.h>.
 */

#include "duneos/ui_pager.h"
#include "duneos/ui_step.h"
#include "duneos/input_ioctl.h"

#include <stddef.h>

#define ROW_H 10

void ui_pager_init(ui_pager_t *p, int x, int y, int w, int h)
{
    p->x = x; p->y = y; p->w = w; p->h = h;
    p->text = NULL; p->len = 0; p->scroll = 0; p->nlines = 0;
    p->rows = h / ROW_H;
}

void ui_pager_set(ui_pager_t *p, const char *text, int len)
{
    p->text   = text;
    p->len    = len;
    p->scroll = 0;
    int n = (len > 0) ? 1 : 0;
    for (int i = 0; i < len; i++) if (text[i] == '\n') n++;
    p->nlines = n;
}

void ui_pager_draw(ui_t *ui, const ui_pager_t *p)
{
    gfx_ctx_t *g = ui_gfx(ui);
    uint16_t bg = ui_theme(ui)->bg, fg = ui_theme(ui)->fg;
    gfx_rect(g, p->x, p->y, p->w, p->h, bg);
    if (!p->text) return;

    int cols = p->w / 8;
    int i = 0, line = 0;
    while (i < p->len && line < p->scroll) if (p->text[i++] == '\n') line++;

    char out[80];
    for (int row = 0; i < p->len && row < p->rows; row++) {
        int c = 0;
        while (i < p->len && p->text[i] != '\n' && c < cols && c < (int)sizeof(out) - 1) {
            unsigned char ch = (unsigned char)p->text[i++];
            out[c++] = (ch >= 0x20 && ch < 0x7f) ? (char)ch : '.';
        }
        out[c] = '\0';
        gfx_text(g, p->x, p->y + row * ROW_H, out, fg, bg);
        while (i < p->len && p->text[i] != '\n') i++;   /* drop clipped tail */
        if (i < p->len) i++;                              /* skip newline      */
    }
}

int ui_pager_key(ui_pager_t *p, uint16_t key)
{
    int max = p->nlines > p->rows ? p->nlines - p->rows : 0;
    if (key != KEY_UP && key != KEY_DOWN) return 0;
    int to = ui_step(p->scroll, key == KEY_UP ? -1 : 1, max + 1);
    if (to == p->scroll) return 0;
    p->scroll = to;
    return 1;
}

/* One axis: both pairs scroll. */
int ui_pager_intent(ui_pager_t *p, const duneos_intent_t *it)
{
    if (!it) return 0;
    switch (it->kind) {
    case INPUT_INTENT_PREV:
    case INPUT_INTENT_ALT_PREV: return ui_pager_key(p, KEY_UP);
    case INPUT_INTENT_NEXT:
    case INPUT_INTENT_ALT_NEXT: return ui_pager_key(p, KEY_DOWN);
    default:                    return 0;
    }
}
