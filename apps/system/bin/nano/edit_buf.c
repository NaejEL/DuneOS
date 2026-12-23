/*
 * edit_buf — see edit_buf.h.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "edit_buf.h"

void edit_init(edit_buf_t *b, char *block)
{
    b->text   = block;
    b->gs     = 0;
    b->ge     = EDIT_BUF_CAP;
    b->goal   = -1;
    b->crlf   = 0;
    b->dirty  = 0;
    b->is_new = 0;
}

int edit_len(const edit_buf_t *b)    { return EDIT_BUF_CAP - (b->ge - b->gs); }
int edit_cursor(const edit_buf_t *b) { return b->gs; }

int edit_at(const edit_buf_t *b, int pos)
{
    if (pos < 0 || pos >= edit_len(b)) return -1;
    return (unsigned char)(pos < b->gs ? b->text[pos] : b->text[pos + (b->ge - b->gs)]);
}

int edit_load_inplace(edit_buf_t *b, int n)
{
    b->gs = 0;
    b->ge = EDIT_BUF_CAP;
    b->goal = -1;
    b->crlf = b->dirty = b->is_new = 0;

    if (n < 0 || n > EDIT_FILE_MAX) return -EFBIG;
    if (n > 0 && memchr(b->text, '\0', (size_t)n)) return EDIT_E_BINARY;

    const char *nl = memchr(b->text, '\n', (size_t)n);
    b->crlf = (nl && nl > b->text && nl[-1] == '\r');

    memmove(b->text + EDIT_BUF_CAP - n, b->text, (size_t)n);
    b->ge = EDIT_BUF_CAP - n;
    return 0;
}

int edit_load(edit_buf_t *b, const char *src, int n)
{
    if (n < 0 || n > EDIT_BUF_CAP) { edit_load_inplace(b, 0); return -EFBIG; }
    memcpy(b->text, src, (size_t)n);
    return edit_load_inplace(b, n);
}

void edit_spans(const edit_buf_t *b, const char **a, int *na,
                const char **c, int *nc)
{
    *a  = b->text;
    *na = b->gs;
    *c  = b->text + b->ge;
    *nc = EDIT_BUF_CAP - b->ge;
}

void edit_move_to(edit_buf_t *b, int pos)
{
    int len = edit_len(b);
    if (pos < 0) pos = 0;
    if (pos > len) pos = len;
    if (pos < b->gs) {
        int n = b->gs - pos;
        memmove(b->text + b->ge - n, b->text + pos, (size_t)n);
        b->gs = pos;
        b->ge -= n;
    } else if (pos > b->gs) {
        int n = pos - b->gs;
        memmove(b->text + b->gs, b->text + b->ge, (size_t)n);
        b->gs += n;
        b->ge += n;
    }
}

static int gap_room(const edit_buf_t *b) { return b->ge - b->gs; }

int edit_insert(edit_buf_t *b, char ch)
{
    if (gap_room(b) < 1) return -ENOSPC;
    b->text[b->gs++] = ch;
    b->dirty = 1;
    b->goal = -1;
    return 0;
}

static int eol_len(const edit_buf_t *b) { return b->crlf ? 2 : 1; }

static void put_eol(edit_buf_t *b)
{
    if (b->crlf) b->text[b->gs++] = '\r';
    b->text[b->gs++] = '\n';
    b->dirty = 1;
    b->goal = -1;
}

int edit_insert_newline(edit_buf_t *b)
{
    if (gap_room(b) < eol_len(b)) return -ENOSPC;
    put_eol(b);
    return 0;
}

int edit_erase(edit_buf_t *b)
{
    if (b->gs == 0) return 0;
    int n = 1;
    if (b->gs >= 2 && edit_at(b, b->gs - 1) == '\n' && edit_at(b, b->gs - 2) == '\r') n = 2;
    b->gs -= n;
    b->dirty = 1;
    b->goal = -1;
    return n;
}

void edit_move_byte(edit_buf_t *b, int dir)
{
    int p = b->gs;
    if (dir < 0) {
        if (p == 0) return;
        p -= (p >= 2 && edit_at(b, p - 1) == '\n' && edit_at(b, p - 2) == '\r') ? 2 : 1;
    } else {
        if (p >= edit_len(b)) return;
        p += (edit_at(b, p) == '\r' && edit_at(b, p + 1) == '\n') ? 2 : 1;
    }
    edit_move_to(b, p);
    b->goal = -1;
}

int edit_line_start(const edit_buf_t *b, int pos)
{
    int p = pos;
    int len = edit_len(b);
    if (p > len) p = len;
    while (p > 0 && edit_at(b, p - 1) != '\n') p--;
    return p;
}

int edit_line_end(const edit_buf_t *b, int pos)
{
    int len = edit_len(b);
    int p = pos < 0 ? 0 : pos;
    while (p < len && edit_at(b, p) != '\n') p++;
    if (p < len && p > 0 && edit_at(b, p - 1) == '\r' && p - 1 >= pos) p--;
    return p;
}

int edit_line_term(const edit_buf_t *b, int line_end)
{
    if (edit_at(b, line_end) == '\n') return 1;
    if (edit_at(b, line_end) == '\r' && edit_at(b, line_end + 1) == '\n') return 2;
    return 0;
}

int edit_cursor_line(const edit_buf_t *b)
{
    int n = 1;
    for (int p = 0; p < b->gs; p++)
        if (edit_at(b, p) == '\n') n++;
    return n;
}

int edit_cursor_col(const edit_buf_t *b)
{
    return b->gs - edit_line_start(b, b->gs) + 1;
}

int edit_move_line(edit_buf_t *b, int dir)
{
    int ls = edit_line_start(b, b->gs);
    int col = b->goal >= 0 ? b->goal : b->gs - ls;
    int ts;

    if (dir < 0) {
        if (ls == 0) return 0;
        ts = edit_line_start(b, ls - 1);
    } else {
        int le = edit_line_end(b, b->gs);
        int term = edit_line_term(b, le);
        if (term == 0) return 0;
        ts = le + term;
    }
    int tl = edit_line_end(b, ts) - ts;
    edit_move_to(b, ts + (col < tl ? col : tl));
    b->goal = col;
    return 1;
}

/* ----- whole lines ---------------------------------------------------------- */

int edit_line_len(const edit_buf_t *b)
{
    return edit_line_end(b, b->gs) - edit_line_start(b, b->gs);
}

int edit_line_copy(const edit_buf_t *b, char *out, int cap)
{
    int ls = edit_line_start(b, b->gs);
    int n = edit_line_end(b, b->gs) - ls;
    if (n > cap - 1) return -E2BIG;
    for (int i = 0; i < n; i++) out[i] = (char)edit_at(b, ls + i);
    out[n] = '\0';
    return n;
}

int edit_line_replace(edit_buf_t *b, const char *s)
{
    int ls = edit_line_start(b, b->gs);
    int le = edit_line_end(b, b->gs);
    int old = le - ls;
    int n = (int)strlen(s);

    if (n == old) {
        int same = 1;
        for (int i = 0; i < n && same; i++) same = edit_at(b, ls + i) == (unsigned char)s[i];
        if (same) { edit_move_to(b, le); return 0; }
    }
    if (edit_len(b) - old + n > EDIT_BUF_CAP) return -ENOSPC;

    edit_move_to(b, le);
    b->gs = ls;
    memcpy(b->text + b->gs, s, (size_t)n);
    b->gs += n;
    b->dirty = 1;
    b->goal = -1;
    return 0;
}

int edit_line_insert_below(edit_buf_t *b)
{
    if (gap_room(b) < eol_len(b)) return -ENOSPC;
    int le = edit_line_end(b, b->gs);
    int term = edit_line_term(b, le);

    edit_move_to(b, le + term);
    put_eol(b);
    if (term) edit_move_to(b, le + term);
    return 0;
}

static void drop_range(edit_buf_t *b, int from, int to)
{
    edit_move_to(b, to);
    b->gs = from;
    b->dirty = 1;
    b->goal = -1;
}

int edit_line_delete(edit_buf_t *b)
{
    if (edit_len(b) == 0) return -ENOENT;

    int ls = edit_line_start(b, b->gs);
    int le = edit_line_end(b, b->gs);
    int term = edit_line_term(b, le);

    if (term) {
        drop_range(b, ls, le + term);
        return 0;
    }
    if (ls == 0) {
        drop_range(b, 0, le);
        return 0;
    }
    int from = ls - 1;
    if (from > 0 && edit_at(b, from - 1) == '\r') from--;
    drop_range(b, from, le);
    edit_move_to(b, edit_line_start(b, from));
    return 0;
}

/* ----- the screen ---------------------------------------------------------- */

void edit_view_init(edit_view_t *v, int cols, int rows)
{
    v->top = 0;
    v->top_sub = 0;
    v->cols = cols < 1 ? 1 : cols;
    v->rows = rows < 1 ? 1 : rows;
}

static int glyph_width(int vcol, int c)
{
    return c == '\t' ? EDIT_TAB - (vcol % EDIT_TAB) : 1;
}

/* Display width of the line [ls, upto). */
static int disp_width(const edit_buf_t *b, int ls, int upto)
{
    int w = 0;
    for (int p = ls; p < upto; p++) w += glyph_width(w, edit_at(b, p));
    return w;
}

static int line_rows(const edit_buf_t *b, int ls, int cols)
{
    return disp_width(b, ls, edit_line_end(b, ls)) / cols + 1;
}

static int line_after(const edit_buf_t *b, int ls)
{
    int le = edit_line_end(b, ls);
    int term = edit_line_term(b, le);
    return term ? le + term : -1;
}

/* Rows from the view's first row to the cursor's row, -1 when above it. */
static int row_distance(const edit_buf_t *b, const edit_view_t *v, int cs, int crow)
{
    if (cs < v->top || (cs == v->top && crow < v->top_sub)) return -1;
    if (cs == v->top) return crow - v->top_sub;

    int d = line_rows(b, v->top, v->cols) - v->top_sub;
    int p = line_after(b, v->top);
    while (p >= 0 && p < cs) {
        d += line_rows(b, p, v->cols);
        p = line_after(b, p);
    }
    return d + crow;
}

void edit_view_follow(const edit_buf_t *b, edit_view_t *v)
{
    int cs = edit_line_start(b, b->gs);
    int crow = disp_width(b, cs, b->gs) / v->cols;

    if (v->top < 0) v->top = 0;
    if (v->top > edit_len(b)) v->top = edit_len(b);
    v->top = edit_line_start(b, v->top);
    int tr = line_rows(b, v->top, v->cols);
    if (v->top_sub >= tr) v->top_sub = tr - 1;
    if (v->top_sub < 0) v->top_sub = 0;

    int d = row_distance(b, v, cs, crow);
    if (d < 0) { v->top = cs; v->top_sub = crow; return; }
    if (d < v->rows) return;

    int tl = cs, ts = crow;
    for (int k = v->rows - 1; k > 0; k--) {
        if (ts > 0) { ts--; continue; }
        if (tl == 0) break;
        tl = edit_line_start(b, tl - 1);
        ts = line_rows(b, tl, v->cols) - 1;
    }
    v->top = tl;
    v->top_sub = ts;
}

int edit_view_cursor_row(const edit_buf_t *b, const edit_view_t *v)
{
    int cs = edit_line_start(b, b->gs);
    int crow = disp_width(b, cs, b->gs) / v->cols;
    int d = row_distance(b, v, cs, crow);
    return (d >= 0 && d < v->rows) ? d : -1;
}

int edit_render_row(const edit_buf_t *b, int ls, int sub, int cols, char *out)
{
    memset(out, ' ', (size_t)cols);

    int le = edit_line_end(b, ls);
    int cursor = (b->gs >= ls && b->gs <= le) ? b->gs : -1;
    int first = sub * cols, last = first + cols;
    int ccol = -1;
    int vcol = 0;

    for (int p = ls; p <= le; p++) {
        if (p == cursor) {
            int r = vcol / cols;
            if (r == sub) ccol = vcol - first;
        }
        if (p == le) break;
        int c = edit_at(b, p);
        int w = glyph_width(vcol, c);
        char g = c == '\t' ? ' ' : (c < 0x20 || c >= 0x7f) ? '?' : (char)c;
        for (int i = 0; i < w; i++) {
            int k = vcol + i;
            if (k >= first && k < last) out[k - first] = g;
        }
        vcol += w;
        if (vcol >= last && cursor < 0) break;
    }
    return ccol;
}

int edit_next_row(const edit_buf_t *b, int *ls, int *sub, int cols)
{
    if (*sub + 1 < line_rows(b, *ls, cols)) { (*sub)++; return 1; }
    int nx = line_after(b, *ls);
    if (nx < 0) return 0;
    *ls = nx;
    *sub = 0;
    return 1;
}

/* ----- refusals ------------------------------------------------------------ */

int edit_refusal(char *out, size_t n, const char *path, int reason, long nbytes)
{
    switch (reason) {
    case EDIT_REFUSE_LARGE:
        snprintf(out, n, "nano: %s: too large (%ld bytes, limit %d)", path, nbytes, EDIT_FILE_MAX);
        break;
    case EDIT_REFUSE_BINARY:
        snprintf(out, n, "nano: %s: binary file", path);
        break;
    default:
        snprintf(out, n, "nano: %s: is a directory", path);
        break;
    }
    return EDIT_EXIT_REFUSED;
}
