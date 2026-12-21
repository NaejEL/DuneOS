#pragma once

/*
 * edit_buf — the text model of `edit`: one gap buffer of fixed capacity, a
 * cursor that is the gap, and the row layout the screen is drawn from. Pure: no
 * libc beyond string.h and errno, no fd, no allocation (the caller hands over
 * the one EDIT_BUF_CAP block), so tests/host compiles it as it runs on target.
 *
 * Positions are byte offsets into the logical text, 0..edit_len(). A line ends
 * at "\n" or "\r\n"; every other byte is content and is kept verbatim.
 */

#include <errno.h>
#include <stddef.h>
#include <stdint.h>

#define EDIT_FILE_MAX   12288   /* largest file that opens                       */
#define EDIT_BUF_CAP    16384   /* the block; the rest is room to type           */
#define EDIT_LINE_MAX   128     /* longest line the line editor takes (with NUL) */
#define EDIT_TAB        4

#define EDIT_E_BINARY   (-EILSEQ)

typedef struct {
    char   *text;     /* the EDIT_BUF_CAP block, owned by the caller */
    int     gs;       /* gap start == the cursor                      */
    int     ge;       /* gap end                                      */
    int     goal;     /* column a vertical move aims for, -1 for none */
    uint8_t crlf;     /* a newline typed here is "\r\n"               */
    uint8_t dirty;
    uint8_t is_new;
} edit_buf_t;

void edit_init(edit_buf_t *b, char *block);

int  edit_len(const edit_buf_t *b);
int  edit_cursor(const edit_buf_t *b);
int  edit_at(const edit_buf_t *b, int pos);

/* Load `n` bytes the caller placed at b->text[0..n): 0, -EFBIG when n exceeds
 * EDIT_FILE_MAX, EDIT_E_BINARY on a NUL byte. The model is empty on an error. */
int  edit_load_inplace(edit_buf_t *b, int n);
/* The same from a separate source (tests). */
int  edit_load(edit_buf_t *b, const char *src, int n);

/* The text as two runs, before and after the cursor, for writing out. */
void edit_spans(const edit_buf_t *b, const char **a, int *na,
                const char **c, int *nc);

int  edit_insert(edit_buf_t *b, char ch);        /* 0 or -ENOSPC           */
int  edit_insert_newline(edit_buf_t *b);         /* 0 or -ENOSPC           */
int  edit_erase(edit_buf_t *b);                  /* bytes removed, 0 at 0  */

void edit_move_byte(edit_buf_t *b, int dir);     /* -1 / +1, over a "\r\n" whole */
int  edit_move_line(edit_buf_t *b, int dir);     /* -1 / +1; 1 when it moved     */
void edit_move_to(edit_buf_t *b, int pos);

int  edit_line_start(const edit_buf_t *b, int pos);
int  edit_line_end(const edit_buf_t *b, int pos);          /* before the terminator */
int  edit_line_term(const edit_buf_t *b, int line_end);    /* 0, 1 or 2 bytes       */
int  edit_cursor_line(const edit_buf_t *b);                /* 1-based               */
int  edit_cursor_col(const edit_buf_t *b);                 /* 1-based, in bytes     */

/* Whole-line operations (the wheel board). */
int  edit_line_len(const edit_buf_t *b);
int  edit_line_copy(const edit_buf_t *b, char *out, int cap);  /* len or -E2BIG */
int  edit_line_replace(edit_buf_t *b, const char *s);          /* 0 or -ENOSPC  */
int  edit_line_insert_below(edit_buf_t *b);                    /* 0 or -ENOSPC  */
int  edit_line_delete(edit_buf_t *b);                          /* 0 or -ENOENT  */

/* ----- the screen ---------------------------------------------------------- */

typedef struct {
    int top;        /* start of the first visible logical line */
    int top_sub;    /* wrapped row of that line shown first    */
    int cols;
    int rows;
} edit_view_t;

void edit_view_init(edit_view_t *v, int cols, int rows);
/* Scroll so the cursor's row is inside the view. */
void edit_view_follow(const edit_buf_t *b, edit_view_t *v);
/* The cursor's row within the view, -1 when it is outside. */
int  edit_view_cursor_row(const edit_buf_t *b, const edit_view_t *v);

/* Row `sub` of the logical line starting at `ls`, as `cols` glyphs padded with
 * spaces (no NUL). Returns the cursor's column on that row, -1 when the cursor
 * is not on it. */
int  edit_render_row(const edit_buf_t *b, int ls, int sub, int cols, char *out);
/* Step to the next row; 0 when there is none. */
int  edit_next_row(const edit_buf_t *b, int *ls, int *sub, int cols);

/* ----- refusals ------------------------------------------------------------ */

#define EDIT_USAGE        "usage: edit <file>"
#define EDIT_EXIT_REFUSED 1
#define EDIT_EXIT_USAGE   2

enum { EDIT_REFUSE_LARGE = 1, EDIT_REFUSE_BINARY, EDIT_REFUSE_DIR };

/* The one-line reason (no newline) into `out`; returns the exit status. */
int  edit_refusal(char *out, size_t n, const char *path, int reason, long nbytes);
