/*
 * rb — receive a YMODEM batch on the shell's console into the current directory, as
 * lrzsz's `rb`. An existing file is refused unless -y; a name that is absolute or holds
 * `..` is always refused.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include <duneos/xym_posix.h>
#include <duneos/xym_tty.h>

#define USAGE "usage: rb [-y]"

void app_main(void)
{
    struct {
        char ab[DUNEOS_EXEC_ARGS_BUF_SIZE]; char m[160]; xym_posix_t px;
        char *argv[8]; duneos_opts_t o; xym_tty_t tty; xym_line_t line; xym_file_t file;
    } *w = malloc(sizeof(*w));
    if (!w) { duneos_bin_err("rb", "out of memory"); duneos_exit(1); }
    char *cwd;
    int argc = duneos_bin_args(w->ab, sizeof(w->ab), &cwd, w->argv, 8);
    if (argc == 0) {
        duneos_bin_err("rb", "no arguments received \xe2\x80\x94 command not run");
        duneos_exit(1);
    }

    if (duneos_bin_getopts(argc, w->argv, "y", &w->o) != 0) { duneos_bin_badopt("rb", w->o.bad, USAGE); duneos_exit(1); }
    if (argc - w->o.argi != 0) { duneos_bin_err("rb", USAGE); duneos_exit(1); }

    int rc = xym_tty_open(&w->tty, getenv("TTY"));
    if (rc == -ENOTTY) {
        duneos_bin_err("rb", "this shell has no serial console to receive on (telnet?)");
        duneos_exit(1);
    }
    if (rc != 0) {
        snprintf(w->m, sizeof(w->m), "console: %s", strerror(-rc));
        duneos_bin_err("rb", w->m);
        duneos_exit(1);
    }

    xym_posix_init(&w->px, strcmp(cwd, "/") == 0 ? "" : cwd, duneos_opt(&w->o, 'y'));
    w->line = xym_tty_line(&w->tty);
    w->file = xym_posix_file(&w->px);
    int files = 0;
    xym_status_t st = xym_recv_batch(&w->line, &w->file, &files);
    xym_tty_close(&w->tty);

    if (st != XYM_OK) {
        if (st == XYM_ERR_FILE && w->px.last_error)
            snprintf(w->m, sizeof(w->m), "%.80s: %s%s", w->px.final_path, strerror(-w->px.last_error),
                     w->px.last_error == -EEXIST ? " (-y replaces it)" : "");
        else snprintf(w->m, sizeof(w->m), "%s after %d file(s)", xym_status_text(st), files);
        duneos_bin_err("rb", w->m);
        duneos_exit(1);
    }
    snprintf(w->m, sizeof(w->m), "%d file(s) received", files);
    duneos_bin_err("rb", w->m);
    free(w);
}
