/*
 * apps/system/bin/edit/edit_buf.c — the text model of `edit`: gap buffer,
 * cursor and layout. Pure, so this runs the shipped file.
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "edit_buf.h"
#include "tassert.h"

static char block[EDIT_BUF_CAP];

static edit_buf_t fresh(void)
{
    edit_buf_t b;
    memset(block, 0xAA, sizeof(block));
    edit_init(&b, block);
    return b;
}

static void text_of(const edit_buf_t *b, char *out)
{
    int n = edit_len(b);
    for (int i = 0; i < n; i++) out[i] = (char)edit_at(b, i);
    out[n] = '\0';
}

static edit_buf_t loaded(const char *s)
{
    edit_buf_t b = fresh();
    CHECK_INT(edit_load(&b, s, (int)strlen(s)), 0);
    return b;
}

static void test_limits_and_size(void)
{
    CHECK(sizeof(edit_buf_t) <= 64);
    CHECK_INT(EDIT_FILE_MAX, 12288);
    CHECK_INT(EDIT_BUF_CAP, 16384);
    CHECK_INT(EDIT_LINE_MAX, 128);
    CHECK(EDIT_BUF_CAP - EDIT_FILE_MAX >= 4096);

    static char big[EDIT_FILE_MAX + 1];
    memset(big, 'x', sizeof(big));
    edit_buf_t b = fresh();
    CHECK_INT(edit_load(&b, big, EDIT_FILE_MAX), 0);
    CHECK_INT(edit_len(&b), EDIT_FILE_MAX);

    b = fresh();
    CHECK_INT(edit_load(&b, big, EDIT_FILE_MAX + 1), -EFBIG);
    CHECK_INT(edit_len(&b), 0);
    CHECK_INT(edit_cursor(&b), 0);
}

static void test_insert_erase_basic(void)
{
    char t[64];
    edit_buf_t b = loaded("abcd");
    CHECK_INT(edit_insert(&b, 'X'), 0);              /* start */
    text_of(&b, t); CHECK_STR(t, "Xabcd");
    edit_move_to(&b, 3);
    CHECK_INT(edit_insert(&b, 'Y'), 0);              /* middle */
    text_of(&b, t); CHECK_STR(t, "XabYcd");
    edit_move_to(&b, edit_len(&b));
    CHECK_INT(edit_insert(&b, 'Z'), 0);              /* end */
    text_of(&b, t); CHECK_STR(t, "XabYcdZ");

    CHECK_INT(edit_erase(&b), 1);
    text_of(&b, t); CHECK_STR(t, "XabYcd");

    edit_move_to(&b, 0);
    CHECK_INT(edit_erase(&b), 0);                    /* at offset 0: a no-op */
    text_of(&b, t); CHECK_STR(t, "XabYcd");
    CHECK_INT(edit_cursor(&b), 0);
}

static void test_erase_at_a_line_start_joins_lines(void)
{
    char t[64];
    edit_buf_t b = loaded("ab\ncd");
    edit_move_to(&b, 3);
    CHECK_INT(edit_erase(&b), 1);
    text_of(&b, t); CHECK_STR(t, "abcd");
    CHECK_INT(edit_cursor(&b), 2);

    b = loaded("ab\r\ncd");
    edit_move_to(&b, 4);
    CHECK_INT(edit_erase(&b), 2);
    text_of(&b, t); CHECK_STR(t, "abcd");
}

static void test_a_full_buffer_refuses_and_changes_nothing(void)
{
    static char ref[EDIT_BUF_CAP + 1];
    edit_buf_t b = fresh();
    for (int i = 0; i < EDIT_BUF_CAP; i++) CHECK_INT(edit_insert(&b, (char)('a' + i % 26)), 0);
    CHECK_INT(edit_len(&b), EDIT_BUF_CAP);

    text_of(&b, ref);
    int cur = edit_cursor(&b);
    CHECK_INT(edit_insert(&b, 'q'), -ENOSPC);
    CHECK_INT(edit_insert_newline(&b), -ENOSPC);
    CHECK_INT(edit_line_insert_below(&b), -ENOSPC);
    static char after[EDIT_BUF_CAP + 1];
    text_of(&b, after);
    CHECK(strcmp(ref, after) == 0);
    CHECK_INT(edit_cursor(&b), cur);

    /* One byte of room is not enough for a CRLF. */
    b = fresh();
    b.crlf = 1;
    for (int i = 0; i < EDIT_BUF_CAP - 1; i++) edit_insert(&b, 'a');
    CHECK_INT(edit_insert_newline(&b), -ENOSPC);
    CHECK_INT(edit_len(&b), EDIT_BUF_CAP - 1);
    CHECK_INT(edit_insert(&b, 'a'), 0);
}

/* ----- a reference model ---------------------------------------------------- */

typedef struct { char t[EDIT_BUF_CAP + 8]; int n, cur, crlf; } ref_t;

static void ref_insert(ref_t *r, const char *s, int k)
{
    memmove(r->t + r->cur + k, r->t + r->cur, (size_t)(r->n - r->cur));
    memcpy(r->t + r->cur, s, (size_t)k);
    r->n += k; r->cur += k;
}

static int ref_erase(ref_t *r)
{
    if (r->cur == 0) return 0;
    int k = (r->cur >= 2 && r->t[r->cur - 1] == '\n' && r->t[r->cur - 2] == '\r') ? 2 : 1;
    memmove(r->t + r->cur - k, r->t + r->cur, (size_t)(r->n - r->cur));
    r->n -= k; r->cur -= k;
    return k;
}

static unsigned rng_state;
static unsigned rnd(void) { rng_state = rng_state * 1664525u + 1013904223u; return rng_state >> 8; }

static void run_sequence(int crlf, int cols, int rows)
{
    static ref_t r;
    memset(&r, 0, sizeof(r));
    r.crlf = crlf;
    edit_buf_t b = fresh();
    b.crlf = (uint8_t)crlf;
    edit_view_t v;
    edit_view_init(&v, cols, rows);
    rng_state = 12345u + (unsigned)crlf;

    for (int step = 0; step < 1000; step++) {
        unsigned op = rnd() % 10;
        if (op < 4) {
            char c = (char)('a' + rnd() % 26);
            if (rnd() % 7 == 0) c = '\t';
            CHECK_INT(edit_insert(&b, c), 0);
            ref_insert(&r, &c, 1);
        } else if (op == 4) {
            CHECK_INT(edit_insert_newline(&b), 0);
            ref_insert(&r, crlf ? "\r\n" : "\n", crlf ? 2 : 1);
        } else if (op == 5) {
            CHECK_INT(edit_erase(&b), ref_erase(&r));
        } else if (op == 6) {
            edit_move_byte(&b, -1);
            r.cur = edit_cursor(&b);
        } else if (op == 7) {
            edit_move_byte(&b, +1);
            r.cur = edit_cursor(&b);
        } else {
            edit_move_line(&b, op == 8 ? -1 : +1);
            r.cur = edit_cursor(&b);
        }
        CHECK(r.cur >= 0 && r.cur <= r.n);
        CHECK_INT(edit_cursor(&b), r.cur);
        CHECK_INT(edit_len(&b), r.n);

        edit_view_follow(&b, &v);
        int row = edit_view_cursor_row(&b, &v);
        CHECK(row >= 0 && row < rows);
    }

    static char got[EDIT_BUF_CAP + 8];
    text_of(&b, got);
    r.t[r.n] = '\0';
    CHECK(strcmp(got, r.t) == 0);
}

static void test_a_thousand_mixed_operations_match_a_reference(void)
{
    run_sequence(0, 30, 13);
    run_sequence(1, 30, 13);
    run_sequence(0, 40, 18);
    run_sequence(1, 40, 18);
}

/* ----- cursor ---------------------------------------------------------------- */

static void test_vertical_moves_keep_the_column_clamped(void)
{
    edit_buf_t b = loaded("abcdef\nab\nabcdef");
    edit_move_to(&b, 5);
    CHECK_INT(edit_move_line(&b, +1), 1);
    CHECK_INT(edit_cursor(&b), 7 + 2);              /* clamped to "ab" */
    CHECK_INT(edit_move_line(&b, +1), 1);
    CHECK_INT(edit_cursor(&b), 10 + 5);             /* the column comes back */
    CHECK_INT(edit_move_line(&b, +1), 0);           /* last line */
    CHECK_INT(edit_move_line(&b, -1), 1);
    CHECK_INT(edit_move_line(&b, -1), 1);
    CHECK_INT(edit_cursor(&b), 5);
    CHECK_INT(edit_move_line(&b, -1), 0);           /* first line */
}

static void test_byte_moves_cross_line_ends(void)
{
    edit_buf_t b = loaded("ab\ncd");
    edit_move_to(&b, 2);
    edit_move_byte(&b, +1);
    CHECK_INT(edit_cursor(&b), 3);
    edit_move_byte(&b, -1);
    CHECK_INT(edit_cursor(&b), 2);
    edit_move_byte(&b, -1); edit_move_byte(&b, -1); edit_move_byte(&b, -1);
    CHECK_INT(edit_cursor(&b), 0);

    b = loaded("a\r\nb");
    edit_move_to(&b, 1);
    edit_move_byte(&b, +1);
    CHECK_INT(edit_cursor(&b), 3);                   /* over the whole "\r\n" */
    edit_move_byte(&b, -1);
    CHECK_INT(edit_cursor(&b), 1);
    edit_move_to(&b, edit_len(&b));
    edit_move_byte(&b, +1);
    CHECK_INT(edit_cursor(&b), edit_len(&b));
}

/* ----- bytes ------------------------------------------------------------------ */

static void test_bytes_are_preserved_verbatim(void)
{
    char src[] = "one\r\ntwo\tx\r\n\x80\xff\x01 end";
    int n = (int)sizeof(src) - 1;
    edit_buf_t b = fresh();
    CHECK_INT(edit_load(&b, src, n), 0);
    CHECK_INT(b.crlf, 1);

    edit_move_to(&b, 5);                             /* the gap moves, the bytes do not */
    const char *a; int na; const char *c; int nc;
    edit_spans(&b, &a, &na, &c, &nc);
    static char out[EDIT_BUF_CAP];
    memcpy(out, a, (size_t)na);
    memcpy(out + na, c, (size_t)nc);
    CHECK_INT(na + nc, n);
    CHECK(memcmp(out, src, (size_t)n) == 0);
    CHECK_INT(b.dirty, 0);
}

static void test_a_newline_follows_the_files_line_ending(void)
{
    char t[32];
    edit_buf_t b = loaded("a\r\nb");
    edit_move_to(&b, 1);
    CHECK_INT(edit_insert_newline(&b), 0);
    text_of(&b, t); CHECK_STR(t, "a\r\n\r\nb");

    b = loaded("a\nb");
    edit_move_to(&b, 1);
    edit_insert_newline(&b);
    text_of(&b, t); CHECK_STR(t, "a\n\nb");

    b = fresh();
    CHECK_INT(edit_load(&b, "", 0), 0);
    edit_insert_newline(&b);
    text_of(&b, t); CHECK_STR(t, "\n");

    b = loaded("no newline at all");
    CHECK_INT(b.crlf, 0);
    b = loaded("\r\nsecond\n");                      /* the first line decides */
    CHECK_INT(b.crlf, 1);
    b = loaded("first\nsecond\r\n");
    CHECK_INT(b.crlf, 0);
}

static void test_a_nul_byte_is_refused_with_its_own_code(void)
{
    char src[] = "abc\0def";
    edit_buf_t b = fresh();
    int rc = edit_load(&b, src, 7);
    CHECK_INT(rc, EDIT_E_BINARY);
    CHECK(rc != -EFBIG);
    CHECK_INT(edit_len(&b), 0);
}

/* ----- line operations (the wheel board) -------------------------------------- */

static void test_replace_line(void)
{
    char t[64];
    edit_buf_t b = loaded("one\ntwo\nthree");
    edit_move_to(&b, 5);
    CHECK_INT(edit_line_replace(&b, "TWO TWO"), 0);
    text_of(&b, t); CHECK_STR(t, "one\nTWO TWO\nthree");
    CHECK_INT(b.dirty, 1);
    CHECK_INT(edit_cursor(&b), 4 + 7);

    CHECK_INT(edit_line_replace(&b, ""), 0);
    text_of(&b, t); CHECK_STR(t, "one\n\nthree");

    b = loaded("x\ny\n");
    CHECK_INT(edit_line_replace(&b, "x"), 0);        /* same text: nothing changes */
    CHECK_INT(b.dirty, 0);

    char cp[8];
    b = loaded("abc\ndef");
    CHECK_INT(edit_line_copy(&b, cp, sizeof(cp)), 3);
    CHECK_STR(cp, "abc");
    CHECK_INT(edit_line_copy(&b, cp, 3), -E2BIG);
}

static void test_insert_line_below(void)
{
    char t[64];
    edit_buf_t b = loaded("a\nb");
    CHECK_INT(edit_line_insert_below(&b), 0);
    text_of(&b, t); CHECK_STR(t, "a\n\nb");
    CHECK_INT(edit_cursor(&b), 2);

    b = loaded("a\nb");
    edit_move_to(&b, 2);                             /* last line, no final newline */
    CHECK_INT(edit_line_insert_below(&b), 0);
    text_of(&b, t); CHECK_STR(t, "a\nb\n");
    CHECK_INT(edit_cursor(&b), 4);

    b = loaded("a\r\nb\r\n");
    CHECK_INT(edit_line_insert_below(&b), 0);
    text_of(&b, t); CHECK_STR(t, "a\r\n\r\nb\r\n");
    CHECK_INT(edit_cursor(&b), 3);
}

static void test_delete_line(void)
{
    char t[64];
    edit_buf_t b = loaded("a\nb\nc");
    edit_move_to(&b, 2);
    CHECK_INT(edit_line_delete(&b), 0);
    text_of(&b, t); CHECK_STR(t, "a\nc");
    CHECK_INT(edit_cursor(&b), 2);

    b = loaded("a\nb\nc");
    edit_move_to(&b, 4);                             /* the last line */
    CHECK_INT(edit_line_delete(&b), 0);
    text_of(&b, t); CHECK_STR(t, "a\nb");
    CHECK_INT(edit_cursor(&b), 2);

    b = loaded("a\r\nb\r\nc");
    edit_move_to(&b, 6);
    CHECK_INT(edit_line_delete(&b), 0);
    text_of(&b, t); CHECK_STR(t, "a\r\nb");

    b = loaded("only");                              /* a one-line file */
    CHECK_INT(edit_line_delete(&b), 0);
    CHECK_INT(edit_len(&b), 0);
    CHECK_INT(edit_line_delete(&b), -ENOENT);

    b = loaded("only\n");
    CHECK_INT(edit_line_delete(&b), 0);
    CHECK_INT(edit_len(&b), 0);
}

static void test_line_operations_refuse_what_does_not_fit(void)
{
    static char big[EDIT_BUF_CAP + 1];
    static char before[EDIT_BUF_CAP + 1], after[EDIT_BUF_CAP + 1];
    memset(big, 'z', EDIT_FILE_MAX);
    big[0] = 'a';
    big[1] = '\n';
    edit_buf_t b = fresh();
    CHECK_INT(edit_load(&b, big, EDIT_FILE_MAX), 0);

    /* The first line is one byte, so the room is 4096 + 1 bytes. */
    static char fill[EDIT_BUF_CAP];
    memset(fill, 'y', sizeof(fill));
    fill[EDIT_BUF_CAP - EDIT_FILE_MAX + 2] = '\0';
    text_of(&b, before);
    CHECK_INT(edit_line_replace(&b, fill), -ENOSPC);
    text_of(&b, after);
    CHECK(strcmp(before, after) == 0);
    CHECK_INT(b.dirty, 0);

    fill[EDIT_BUF_CAP - EDIT_FILE_MAX + 1] = '\0';
    CHECK_INT(edit_line_replace(&b, fill), 0);
    CHECK_INT(edit_len(&b), EDIT_BUF_CAP);

    text_of(&b, before);
    CHECK_INT(edit_line_insert_below(&b), -ENOSPC);
    text_of(&b, after);
    CHECK(strcmp(before, after) == 0);
}

/* ----- layout ------------------------------------------------------------------ */

static void test_render_rows_wrap_tabs_and_unprintables(void)
{
    char row[16];
    edit_buf_t b = loaded("ab\tc\x01\x80");
    edit_move_to(&b, 2);

    int cc = edit_render_row(&b, 0, 0, 10, row);
    CHECK(memcmp(row, "ab  c??   ", 10) == 0);
    CHECK_INT(cc, 2);                                /* the cursor sits on the tab */

    edit_buf_t w = loaded("0123456789ABCDEF");
    edit_move_to(&w, 16);
    CHECK_INT(edit_render_row(&w, 0, 0, 10, row), -1);
    CHECK(memcmp(row, "0123456789", 10) == 0);
    CHECK_INT(edit_render_row(&w, 0, 1, 10, row), 6);
    CHECK(memcmp(row, "ABCDEF    ", 10) == 0);

    int ls = 0, sub = 0;
    CHECK_INT(edit_next_row(&w, &ls, &sub, 10), 1);
    CHECK_INT(sub, 1);
    CHECK_INT(edit_next_row(&w, &ls, &sub, 10), 0);

    /* A line that exactly fills the row keeps a cell for the cursor at its end. */
    edit_buf_t f = loaded("0123456789");
    edit_move_to(&f, 10);
    CHECK_INT(edit_render_row(&f, 0, 1, 10, row), 0);
}

static void test_the_view_follows_the_cursor_both_ways(void)
{
    char src[600] = "";
    for (int i = 0; i < 40; i++) strcat(src, "line of text\n");
    edit_buf_t b = loaded(src);
    edit_view_t v;
    edit_view_init(&v, 30, 13);

    edit_move_to(&b, edit_len(&b));
    edit_view_follow(&b, &v);
    CHECK(edit_view_cursor_row(&b, &v) >= 0);
    CHECK(v.top > 0);

    edit_move_to(&b, 0);
    edit_view_follow(&b, &v);
    CHECK_INT(v.top, 0);
    CHECK_INT(edit_view_cursor_row(&b, &v), 0);

    CHECK_INT(edit_cursor_line(&b), 1);
    edit_move_to(&b, 13 * 5 + 2);
    CHECK_INT(edit_cursor_line(&b), 6);
    CHECK_INT(edit_cursor_col(&b), 3);
}

static void test_refusal_lines(void)
{
    char m[96];
    CHECK_INT(edit_refusal(m, sizeof(m), "/sd/e13k.txt", EDIT_REFUSE_LARGE, 12289), 1);
    CHECK_STR(m, "edit: /sd/e13k.txt: too large (12289 bytes, limit 12288)");
    CHECK_INT(edit_refusal(m, sizeof(m), "/sd/ebin.bin", EDIT_REFUSE_BINARY, 0), 1);
    CHECK_STR(m, "edit: /sd/ebin.bin: binary file");
    CHECK_INT(edit_refusal(m, sizeof(m), "/sd", EDIT_REFUSE_DIR, 0), 1);
    CHECK_STR(m, "edit: /sd: is a directory");
    CHECK_STR(EDIT_USAGE, "usage: edit <file>");
    CHECK_INT(EDIT_EXIT_USAGE, 2);
}

int main(void)
{
    test_limits_and_size();
    test_insert_erase_basic();
    test_erase_at_a_line_start_joins_lines();
    test_a_full_buffer_refuses_and_changes_nothing();
    test_a_thousand_mixed_operations_match_a_reference();
    test_vertical_moves_keep_the_column_clamped();
    test_byte_moves_cross_line_ends();
    test_bytes_are_preserved_verbatim();
    test_a_newline_follows_the_files_line_ending();
    test_a_nul_byte_is_refused_with_its_own_code();
    test_replace_line();
    test_insert_line_below();
    test_delete_line();
    test_line_operations_refuse_what_does_not_fit();
    test_render_rows_wrap_tabs_and_unprintables();
    test_the_view_follows_the_cursor_both_ways();
    test_refusal_lines();
    return t_report("test_edit_buf");
}
