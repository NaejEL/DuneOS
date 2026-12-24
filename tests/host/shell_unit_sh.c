/*
 * shell_unit_sh.c — shell_cmds.c as apps/system/bin/sh builds it.
 */
#define _GNU_SOURCE
#define SHELL_SH 1
#include <stdio.h>

#include "duneos/glob.h"
#include "duneos/tmpfs_store.h"
#include "shell_bg.h"
#include "shell_complete.h"
#include "shell_exec_args.h"
#include "shell_jobs.h"
#include "shell_redir_policy.h"
#include "shell_run_path.h"
#include "shell_script.h"
#include "shell_wait.h"
#include "shell_stubs.h"
#include "shell_units.h"

static char s_cwd[256] = "/";

#include "shell_cmds.c"

int sh_unit_main(int argc, char **argv)
{
    sh_unit_reset();
    /* the cwd the app's exec args carry */
    sh_strlcpy(s_cwd, g_exec_cwd, sizeof(s_cwd));
    return sh_main(argc, argv);
}

void sh_unit_reset(void)
{
    while (s_funcs) func_unlink(s_funcs);
    free(s_vars);
    s_vars = NULL;
    s_nvars = 0;
    s_status = 0;
    s_loop_ctl = LOOP_NONE;
    s_prompt_mode = 0;
    s_cmds_run = s_funcs_def = 0;
    s_state_out[0] = '\0';
    snprintf(s_cwd, sizeof(s_cwd), "/");
}

void        sh_unit_set_cwd(const char *cwd) { snprintf(s_cwd, sizeof(s_cwd), "%s", cwd); }
const char *sh_unit_var(const char *name) { return var_get(name); }
int         sh_unit_nvars(void) { return s_nvars; }
int         sh_unit_table(void) { return s_vars != NULL; }
const char *sh_unit_cwd(void) { return s_cwd; }
int         sh_unit_status(void) { return s_status; }
