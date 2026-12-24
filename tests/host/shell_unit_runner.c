/*
 * shell_unit_runner.c — shell_cmds.c as the resident shells build it.
 */
#define _GNU_SOURCE
#define SHELL_THIN 1
#include <stdio.h>

#include "duneos/glob.h"
#include "duneos/tmpfs_store.h"
#include "shell_bg.h"
#include "shell_complete.h"
#include "shell_exec_args.h"
#include "shell_redir_policy.h"
#include "shell_run_path.h"
#include "shell_script.h"
#include "shell_wait.h"
#include "shell_stubs.h"
#include "shell_units.h"

static char s_cwd[256] = "/";

#include "shell_cmds.c"

void runner_reset(void)
{
    if (s_jobs) {
        for (int i = 0; i < SHELL_JOBS_MAX; i++)
            if (s_jobs->j[i].num) job_drop(&s_jobs->j[i]);
        jobs_trim();
    }
    s_last_bg = 0;
    free(s_vars);
    s_vars = NULL;
    s_nvars = 0;
    s_status = 0;
    snprintf(s_cwd, sizeof(s_cwd), "/");
}

void runner_line(const char *text)
{
    char *buf = malloc(strlen(text) + 1);
    strcpy(buf, text);
    exec_line(buf);
    free(buf);
}

void runner_feed(char **blk, int *blen, const char *line)
{
    char b[512];
    snprintf(b, sizeof(b), "%s", line);
    shell_feed(blk, blen, b);
}

int         runner_status(void) { return s_status; }
void        runner_set_status(int st) { s_status = st; }
const char *runner_var(const char *name) { return var_get(name); }
void        runner_set_var(const char *name, const char *val) { var_set(name, val); }
int         runner_nvars(void) { return s_nvars; }
int         runner_table(void) { return s_vars != NULL; }
int         runner_maxvars(void) { return SH_MAXVARS; }
const char *runner_cwd(void) { return s_cwd; }
void        runner_set_cwd(const char *cwd) { snprintf(s_cwd, sizeof(s_cwd), "%s", cwd); }
int         runner_completions(const char *line, int len, int *tok_start, int *base_off)
{
    return shell_completions(line, len, tok_start, base_off);
}
int         runner_comp_lcp(char *out, int outsz) { return shell_comp_lcp(out, outsz); }
const char *runner_comp_name(int i, int *isdir) { return shell_comp_name(i, isdir); }
