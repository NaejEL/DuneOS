/*
 * sh — DuneOS shell interpreter (SCRIPT-04, ADR 067).
 *
 *   sh FILE [ARGS]    run a script, `$1`.. its arguments
 *   sh -c TEXT        run TEXT
 *
 * The resident shells hand it every line that needs more than a simple command:
 * control flow, functions, `$(...)`, subshells, jobs. It is the one copy of that
 * interpreter, built from the same sources as the shells' line runner. It never
 * reads the console: a line typed at a shell arrives in a file, and its output goes
 * to the shell that started it.
 */

#define SHELL_INTERP 1

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>

static char s_cwd[256] = "/";

static void sh_write(const char *data, int len)
{
    while (len > 0) {
        int n = (int)write(STDOUT_FILENO, data, (size_t)len);
        if (n <= 0) break;
        data += n;
        len -= n;
    }
}

static void sh_out(const char *s)
{
    if (s && *s) sh_write(s, (int)strlen(s));
}

static void sh_outln(const char *s)
{
    sh_out(s);
    sh_write("\n", 1);
}

static int sh_poll_ctrl_c(void) { return 0; }

#include "../../shell_core/shell_cmds.c"

void app_main(void)
{
    char  ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[16];
    char *cwd = NULL;
    int   argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 16);
    if (argc <= 0) {
        sh_outln("sh: arguments not received");
        duneos_exit(2);
        return;
    }
    if (cwd) sh_strlcpy(s_cwd, cwd, sizeof(s_cwd));
    duneos_exit(sh_main(argc, argv));
}
