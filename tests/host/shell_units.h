/*
 * shell_units.h — the two builds of apps/system/shell_core/shell_cmds.c that
 * test_shell_handoff drives in one process: the line runner the resident shells
 * include (shell_unit_runner.c) and `sh` (shell_unit_sh.c). Each is its own
 * translation unit, so each has its own variables, cwd and functions: what one
 * knows of the other it learns through the files of the hand-off, as on the board.
 */
#ifndef SHELL_UNITS_H
#define SHELL_UNITS_H

/* the runner */
void        runner_reset(void);
void        runner_line(const char *text);                 /* exec_line on a copy of `text` */
void        runner_feed(char **blk, int *blen, const char *line);
int         runner_status(void);
void        runner_set_status(int st);
const char *runner_var(const char *name);                  /* "" when unset */
void        runner_set_var(const char *name, const char *val);
int         runner_nvars(void);
int         runner_table(void);                            /* 1 while the variable table is allocated */
int         runner_maxvars(void);
const char *runner_cwd(void);
void        runner_set_cwd(const char *cwd);
int         runner_completions(const char *line, int len, int *tok_start, int *base_off);
int         runner_comp_lcp(char *out, int outsz);
const char *runner_comp_name(int i, int *isdir);

/* sh: the entry the stub child "sh" runs, with the argv the runner staged */
int         sh_unit_main(int argc, char **argv);
void        sh_unit_reset(void);
void        sh_unit_set_cwd(const char *cwd);
const char *sh_unit_var(const char *name);
int         sh_unit_nvars(void);
int         sh_unit_table(void);
const char *sh_unit_cwd(void);
int         sh_unit_status(void);

#endif
