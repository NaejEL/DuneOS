/*
 * shell_jobs.h — the shell's background jobs (SCRIPT-04, SHELL-RUN-01, ADR 037 /
 * ADR 059 addenda): the table, its numbering and the lines it prints. A job is
 * one to SHELL_STREAM_MAX children of the shell (a command or, in `sh`, a streaming
 * pipeline). No I/O, so tests/host/test_shell_jobs.c compiles it.
 */
#ifndef SHELL_JOBS_H
#define SHELL_JOBS_H

#include <stdio.h>
#include <string.h>

#include "shell_wait.h"

#define SHELL_JOBS_MAX      3    /* with a 4-stage pipeline: DUNEOS_CHILD_PER_PARENT (6) */
#define SHELL_JOB_TEXT_MAX  38   /* the command as shown by `jobs` and the report */

/* `err_fd` of a job whose fd 2 goes with fd 1; -1 is the console, a descriptor is a file. */
#define SHELL_JOB_ERR_MERGE (-2)

/* Only `sh` starts a pipeline as one job: every other build has one stage per job, and
 * the loops over the stages fold away (a resident shell is code in the exec pool). */
#ifdef SHELL_JOBS_ONE_STAGE
#define SHELL_JOB_N(j) 1
#else
#define SHELL_JOB_N(j) ((j)->n)
#endif

typedef struct {
    int            pids[SHELL_STREAM_MAX];
    int            code;                 /* the last stage's status, once reaped */
    int            out_fd;               /* the `>` target the shell fills, or -1 */
    int            err_fd;               /* the `2>` target the shell fills, -1 or SHELL_JOB_ERR_MERGE */
    unsigned char  num;                  /* 1..SHELL_JOBS_MAX, 0 when the slot is free */
    unsigned char  n;                    /* stages */
    unsigned char  reaped;               /* bit i: stage i has been waited for */
    unsigned short seq;                  /* start order: the current job has the highest */
    char           text[SHELL_JOB_TEXT_MAX];
} shell_job_t;

typedef struct {
    shell_job_t    j[SHELL_JOBS_MAX];
    unsigned short started;              /* jobs started so far: the next job's seq */
} shell_jobs_t;

/* The lowest free number gets the job; NULL when the table is full. */
static inline shell_job_t *shell_jobs_add(shell_jobs_t *t, const int *pids, int n, int out_fd,
                                          const char *text)
{
    if (n < 1 || n > SHELL_STREAM_MAX) return NULL;
    for (shell_job_t *j = t->j; j < t->j + SHELL_JOBS_MAX; j++) {
        if (j->num) continue;
        j->num = (unsigned char)(j - t->j + 1);
        j->n = (unsigned char)n;
        for (int k = 0; k < n; k++) j->pids[k] = pids[k];
        j->code = 0;
        j->reaped = 0;
        j->out_fd = out_fd;
        j->err_fd = -1;
        j->seq = ++t->started;
        strncpy(j->text, text, sizeof(j->text) - 1);
        j->text[sizeof(j->text) - 1] = '\0';
        return j;
    }
    return NULL;
}

static inline shell_job_t *shell_jobs_by_num(shell_jobs_t *t, int num)
{
    if (num < 1 || num > SHELL_JOBS_MAX || !t->j[num - 1].num) return NULL;
    return &t->j[num - 1];
}

/* The job one of whose stages has this pid. */
static inline shell_job_t *shell_jobs_by_pid(shell_jobs_t *t, int pid)
{
    for (shell_job_t *j = t->j; j < t->j + SHELL_JOBS_MAX; j++)
        for (int k = 0; k < SHELL_JOB_N(j) && j->num; k++)
            if (j->pids[k] == pid) return j;
    return NULL;
}

static inline int shell_jobs_count(const shell_jobs_t *t)
{
    int n = 0;
    for (const shell_job_t *j = t->j; j < t->j + SHELL_JOBS_MAX; j++) n += j->num != 0;
    return n;
}

/* `$!` and the pid of the job: the last stage's. */
static inline int shell_job_pid(const shell_job_t *j) { return j->pids[SHELL_JOB_N(j) - 1]; }

static inline int shell_job_done(const shell_job_t *j)
{
    return j->reaped == (1u << SHELL_JOB_N(j)) - 1u;
}

/* BusyBox's marker of the job: `+` the current one (the last started), `-` the one
 * before it, a blank for the rest. */
static inline char shell_job_mark(const shell_jobs_t *t, const shell_job_t *j)
{
    int newer = 0;
    for (const shell_job_t *o = t->j; o < t->j + SHELL_JOBS_MAX; o++) newer += o->num && o->seq > j->seq;
    return newer > 1 ? ' ' : "+-"[newer];
}

/* How a job that ended with `code` is told, as BusyBox ash's showjob() does: the
 * strsignal text of a status of the form 128 + signal, `Done` for 0, `Done(N)`
 * otherwise. */
static inline void shell_job_state(char *out, size_t n, int code)
{
    const char *sig = code == 129 ? "Hangup" : code == 130 ? "Interrupt" : code == 137 ? "Killed" :
                      code == 143 ? "Terminated" : code ? "Done(%d)" : "Done";
    snprintf(out, n, sig, code);
}

/* The line the shell prints for `j`: the report when a finished job is reaped, and,
 * with `list`, the `jobs` line (a live one is `Running`, with its ` &`). BusyBox's
 * form: `[1]+  Done                       sleep 5`, the text from column 33. */
static inline void shell_job_fmt(char *out, size_t n, const shell_jobs_t *t, const shell_job_t *j,
                                 int list)
{
    char state[24];
    int  done = shell_job_done(j);
    if (done) shell_job_state(state, sizeof(state), j->code);
    snprintf(out, n, "[%d]%c  %-27s%s%s", j->num, shell_job_mark(t, j), done ? state : "Running",
             j->text, list && !done ? " &" : "");
}

#endif
