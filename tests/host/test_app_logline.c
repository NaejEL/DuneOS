/*
 * A background app's stdout becomes one record per line, from the shipped source
 * (kernel/duneos_kernel/src/app_logline.c).
 */
#include <stdio.h>
#include <string.h>

#include "duneos/app_logline.h"
#include "tassert.h"

typedef struct {
    int  n;
    char line[8][DUNEOS_LOGLINE_MAX + 8];
} rec_t;

static void emit(void *ctx, const char *line)
{
    rec_t *r = ctx;
    if (r->n < 8) snprintf(r->line[r->n], sizeof(r->line[0]), "%s", line);
    r->n++;
}

#define PUSH(l, r, s) duneos_logline_push((l), (s), strlen(s), emit, (r))

static void test_split_writes_join_into_one_record(void)
{
    duneos_logline_t l;
    rec_t r = {0};
    duneos_logline_init(&l);
    PUSH(&l, &r, "http://10.");
    PUSH(&l, &r, "0.0.1/");
    CHECK_INT(r.n, 0);
    PUSH(&l, &r, "?t=ab\n");
    CHECK_INT(r.n, 1);
    CHECK_STR(r.line[0], "http://10.0.0.1/?t=ab");
}

static void test_crlf_is_one_record_and_text_then_crlf_too(void)
{
    duneos_logline_t l;
    rec_t r = {0};
    duneos_logline_init(&l);
    PUSH(&l, &r, "text");
    PUSH(&l, &r, "\r\n");
    CHECK_INT(r.n, 1);
    CHECK_STR(r.line[0], "text");
    PUSH(&l, &r, "a\r\nb\r\n");
    CHECK_INT(r.n, 3);
    CHECK_STR(r.line[1], "a");
    CHECK_STR(r.line[2], "b");
}

static void test_empty_lines_make_no_record(void)
{
    duneos_logline_t l;
    rec_t r = {0};
    duneos_logline_init(&l);
    PUSH(&l, &r, "\n\r\n\n");
    CHECK_INT(r.n, 0);
}

static void test_overlong_line_is_cut_and_marked(void)
{
    duneos_logline_t l;
    rec_t r = {0};
    char big[300];
    memset(big, 'x', sizeof(big) - 2);
    big[sizeof(big) - 2] = '\n';
    big[sizeof(big) - 1] = '\0';
    duneos_logline_init(&l);
    PUSH(&l, &r, big);
    CHECK_INT(r.n, 1);
    CHECK_INT(strlen(r.line[0]), DUNEOS_LOGLINE_MAX + 3);
    CHECK_STR(r.line[0] + DUNEOS_LOGLINE_MAX, "...");
    PUSH(&l, &r, "next\n");
    CHECK_STR(r.line[1], "next");
}

static void test_exact_length_line_is_not_marked(void)
{
    duneos_logline_t l;
    rec_t r = {0};
    char s[DUNEOS_LOGLINE_MAX + 2];
    memset(s, 'y', DUNEOS_LOGLINE_MAX);
    s[DUNEOS_LOGLINE_MAX] = '\n';
    s[DUNEOS_LOGLINE_MAX + 1] = '\0';
    duneos_logline_init(&l);
    PUSH(&l, &r, s);
    CHECK_INT(strlen(r.line[0]), DUNEOS_LOGLINE_MAX);
}

static void test_exit_with_a_partial_line_flushes_it(void)
{
    duneos_logline_t l;
    rec_t r = {0};
    duneos_logline_init(&l);
    PUSH(&l, &r, "done");
    duneos_logline_flush(&l, emit, &r);
    CHECK_INT(r.n, 1);
    CHECK_STR(r.line[0], "done");
    duneos_logline_flush(&l, emit, &r);
    CHECK_INT(r.n, 1);
}

static void test_assembly_buffer_is_bounded(void)
{
    CHECK(sizeof(duneos_logline_t) <= 128);
}

static void test_stderr_of_a_parentless_app_joins_stdout(void)
{
    CHECK_INT(duneos_logline_write_fd(2, 1, 0), 1);
    CHECK_INT(duneos_logline_write_fd(2, 1, 1), 2);
    CHECK_INT(duneos_logline_write_fd(2, 0, 0), 2);
    CHECK_INT(duneos_logline_write_fd(1, 1, 0), 1);
    CHECK_INT(duneos_logline_write_fd(5, 1, 0), 5);
}

int main(void)
{
    test_stderr_of_a_parentless_app_joins_stdout();
    test_split_writes_join_into_one_record();
    test_crlf_is_one_record_and_text_then_crlf_too();
    test_empty_lines_make_no_record();
    test_overlong_line_is_cut_and_marked();
    test_exact_length_line_is_not_marked();
    test_exit_with_a_partial_line_flushes_it();
    test_assembly_buffer_is_bounded();
    return t_report("test_app_logline");
}
