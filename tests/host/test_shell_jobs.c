/*
 * test_shell_jobs.c — SCRIPT-04: the shell's job table, from the shipped header:
 * numbering, lookup by number and by the pid of any stage, the bound, the
 * stored text and the lines printed.
 */
#include <stdlib.h>

#include "shell_jobs.h"
#include "tassert.h"

static void test_numbering(void)
{
    shell_jobs_t t;
    memset(&t, 0, sizeof(t));
    int p1[] = { 10 }, p2[] = { 20, 21 }, p3[] = { 30, 31, 32 };

    shell_job_t *a = shell_jobs_add(&t, p1, 1, -1, "one");
    shell_job_t *b = shell_jobs_add(&t, p2, 2, -1, "two");
    shell_job_t *c = shell_jobs_add(&t, p3, 3, 7, "three");
    CHECK(a && b && c);
    CHECK_INT(a->num, 1);
    CHECK_INT(b->num, 2);
    CHECK_INT(c->num, 3);
    CHECK_INT(c->out_fd, 7);
    CHECK_INT(shell_jobs_count(&t), 3);

    a->num = 0;
    int p4[] = { 40 };
    shell_job_t *d = shell_jobs_add(&t, p4, 1, -1, "four");
    CHECK(d == &t.j[0]);
    CHECK_INT(d->num, 1);
    CHECK_INT(d->reaped, 0);
    CHECK_INT(d->code, 0);
}

static void test_lookup(void)
{
    shell_jobs_t t;
    memset(&t, 0, sizeof(t));
    int p2[] = { 20, 21 }, p1[] = { 10 };
    shell_jobs_add(&t, p1, 1, -1, "one");
    shell_job_t *b = shell_jobs_add(&t, p2, 2, -1, "two");

    CHECK(shell_jobs_by_num(&t, 2) == b);
    CHECK(shell_jobs_by_num(&t, 3) == NULL);
    CHECK(shell_jobs_by_num(&t, 0) == NULL);
    CHECK(shell_jobs_by_num(&t, -1) == NULL);
    CHECK(shell_jobs_by_num(&t, SHELL_JOBS_MAX + 1) == NULL);
    CHECK(shell_jobs_by_pid(&t, 20) == b);
    CHECK(shell_jobs_by_pid(&t, 21) == b);
    CHECK(shell_jobs_by_pid(&t, 10) == &t.j[0]);
    CHECK(shell_jobs_by_pid(&t, 99) == NULL);
    CHECK_INT(shell_job_pid(b), 21);

    t.j[0].num = 0;
    CHECK(shell_jobs_by_pid(&t, 10) == NULL);
}

static void test_bound(void)
{
    shell_jobs_t t;
    memset(&t, 0, sizeof(t));
    int p[] = { 1 };
    for (int i = 0; i < SHELL_JOBS_MAX; i++) CHECK(shell_jobs_add(&t, p, 1, -1, "x") != NULL);

    shell_jobs_t before = t;
    CHECK(shell_jobs_add(&t, p, 1, -1, "y") == NULL);
    CHECK(memcmp(&before, &t, sizeof(t)) == 0);

    int none[1] = { 0 };
    t.j[1].num = 0;
    CHECK(shell_jobs_add(&t, none, 0, -1, "z") == NULL);
    int many[SHELL_STREAM_MAX + 1] = { 0 };
    CHECK(shell_jobs_add(&t, many, SHELL_STREAM_MAX + 1, -1, "z") == NULL);
    CHECK_INT(shell_jobs_count(&t), SHELL_JOBS_MAX - 1);
}

static void test_text_is_truncated(void)
{
    shell_jobs_t t;
    memset(&t, 0, sizeof(t));
    int p[] = { 1 };
    char long_text[200];
    memset(long_text, 'q', sizeof(long_text));
    long_text[sizeof(long_text) - 1] = '\0';

    shell_job_t *j = shell_jobs_add(&t, p, 1, -1, long_text);
    CHECK_INT(strlen(j->text), SHELL_JOB_TEXT_MAX - 1);
    CHECK_INT(sizeof(j->text), SHELL_JOB_TEXT_MAX);
    CHECK(strncmp(j->text, long_text, SHELL_JOB_TEXT_MAX - 1) == 0);
}

/* BusyBox 1.36 ash showjob(): "[1]+  Done                       sleep 5", the text from
 * column 33; Done(N) for a status, the signal's text for 128 + signal. */
static void test_lines(void)
{
    shell_jobs_t t;
    memset(&t, 0, sizeof(t));
    int p[] = { 5, 6 };
    shell_job_t *j = shell_jobs_add(&t, p, 2, -1, "ls | wc");
    char l[96];

    CHECK(!shell_job_done(j));
    shell_job_fmt(l, sizeof(l), &t, j, 1);
    CHECK_STR(l, "[1]+  Running                    ls | wc &");
    shell_job_fmt(l, sizeof(l), &t, j, 0);
    CHECK_STR(l, "[1]+  Running                    ls | wc");

    j->reaped = 1;
    CHECK(!shell_job_done(j));
    j->reaped = 3;
    CHECK(shell_job_done(j));

    j->code = 0;
    shell_job_fmt(l, sizeof(l), &t, j, 0);
    CHECK_STR(l, "[1]+  Done                       ls | wc");
    CHECK_INT(strchr(l, 'l') - l, 33);
    shell_job_fmt(l, sizeof(l), &t, j, 1);
    CHECK_STR(l, "[1]+  Done                       ls | wc");

    j->code = 3;
    shell_job_fmt(l, sizeof(l), &t, j, 0);
    CHECK_STR(l, "[1]+  Done(3)                    ls | wc");
    j->code = 137;
    shell_job_fmt(l, sizeof(l), &t, j, 0);
    CHECK_STR(l, "[1]+  Killed                     ls | wc");
    j->code = 143;
    shell_job_fmt(l, sizeof(l), &t, j, 0);
    CHECK_STR(l, "[1]+  Terminated                 ls | wc");
    j->code = 130;
    shell_job_fmt(l, sizeof(l), &t, j, 0);
    CHECK_STR(l, "[1]+  Interrupt                  ls | wc");
}

static void test_marks(void)
{
    shell_jobs_t t;
    memset(&t, 0, sizeof(t));
    int p[] = { 1 };
    shell_job_t *a = shell_jobs_add(&t, p, 1, -1, "a");
    CHECK_INT(shell_job_mark(&t, a), '+');
    shell_job_t *b = shell_jobs_add(&t, p, 1, -1, "b");
    CHECK_INT(shell_job_mark(&t, a), '-');
    CHECK_INT(shell_job_mark(&t, b), '+');
    shell_job_t *c = shell_jobs_add(&t, p, 1, -1, "c");
    CHECK_INT(shell_job_mark(&t, a), ' ');
    CHECK_INT(shell_job_mark(&t, b), '-');
    CHECK_INT(shell_job_mark(&t, c), '+');
    c->num = 0;
    CHECK_INT(shell_job_mark(&t, b), '+');
    CHECK_INT(shell_job_mark(&t, a), '-');
}

static void test_size(void)
{
    /* the table exists on the heap only while a job does: at most 230 B */
    CHECK(sizeof(shell_jobs_t) <= 230);
}

static void test_limits_are_macros(void)
{
    CHECK(SHELL_JOBS_MAX >= 2 && SHELL_JOBS_MAX <= 4);
    CHECK(SHELL_JOB_TEXT_MAX >= 16);
    /* a streaming pipeline in the foreground beside the jobs stays under the kernel's 6 */
    CHECK(SHELL_JOBS_MAX + SHELL_STREAM_MAX - 1 <= 6);
}

int main(void)
{
    test_numbering();
    test_lookup();
    test_bound();
    test_text_is_truncated();
    test_lines();
    test_marks();
    test_size();
    test_limits_are_macros();
    return t_report("test_shell_jobs");
}
