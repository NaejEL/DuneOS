/*
 * shell_jobs.h — the shell's background jobs (SCRIPT-04, ADR 037 / ADR 059
 * addenda): the table, its numbering and the lines it prints. A job is one to
 * SHELL_STREAM_MAX children of the shell (a command or a streaming pipeline).
 * No I/O, so tests/host/test_shell_jobs.c compiles it.
 */
#ifndef SHELL_JOBS_H
#define SHELL_JOBS_H

#include <stdio.h>
#include <string.h>

#include "shell_wait.h"

#define SHELL_JOBS_MAX      3    /* with a 4-stage pipeline: DUNEOS_CHILD_PER_PARENT (6) */
#define SHELL_JOB_TEXT_MAX  40   /* the command as shown by `jobs` and the report */

typedef struct {
    int           num;                   /* 1..SHELL_JOBS_MAX, 0 when the slot is free */
    int           n;                     /* stages */
    int           pids[SHELL_STREAM_MAX];
    unsigned      reaped;                /* bit i: stage i has been waited for */
    int           code;                  /* the last stage's status, once reaped */
    int           out_fd;                /* the `>` target the shell fills, or -1 */
    char          text[SHELL_JOB_TEXT_MAX];
} shell_job_t;

typedef struct {
    shell_job_t j[SHELL_JOBS_MAX];
} shell_jobs_t;

/* The lowest free number gets the job; NULL when the table is full. */
static inline shell_job_t *shell_jobs_add(shell_jobs_t *t, const int *pids, int n, int out_fd,
                                          const char *text)
{
    if (n < 1 || n > SHELL_STREAM_MAX) return NULL;
    for (int i = 0; i < SHELL_JOBS_MAX; i++) {
        shell_job_t *j = &t->j[i];
        if (j->num) continue;
        memset(j, 0, sizeof(*j));
        j->num = i + 1;
        j->n = n;
        memcpy(j->pids, pids, (size_t)n * sizeof(int));
        j->out_fd = out_fd;
        for (size_t k = 0; k + 1 < sizeof(j->text) && text[k]; k++) j->text[k] = text[k];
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
    for (int i = 0; i < SHELL_JOBS_MAX; i++)
        for (int k = 0; k < t->j[i].n && t->j[i].num; k++)
            if (t->j[i].pids[k] == pid) return &t->j[i];
    return NULL;
}

static inline int shell_jobs_count(const shell_jobs_t *t)
{
    int n = 0;
    for (int i = 0; i < SHELL_JOBS_MAX; i++) n += t->j[i].num != 0;
    return n;
}

/* `$!` and the pid `jobs` shows: the last stage's. */
static inline int shell_job_pid(const shell_job_t *j) { return j->pids[j->n - 1]; }

static inline int shell_job_done(const shell_job_t *j)
{
    return j->reaped == (1u << j->n) - 1u;
}

/* The report line printed once when a finished job is reaped (`[N] Done TEXT`,
 * or `[N] Exit S TEXT` for a status other than 0) and, with `list`, the `jobs`
 * line: the pid after the number, and `Running` for a live job. */
static inline void shell_job_fmt(char *out, size_t n, const shell_job_t *j, int list)
{
    char pid[16] = "", state[24] = "Running";
    if (list) snprintf(pid, sizeof(pid), " %d", shell_job_pid(j));
    if (shell_job_done(j)) {
        if (j->code == 0) snprintf(state, sizeof(state), "Done");
        else              snprintf(state, sizeof(state), "Exit %d", j->code);
    }
    snprintf(out, n, "[%d]%s %s %s", j->num, pid, state, j->text);
}

#endif
