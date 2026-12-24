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
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 8);
    if (argc == 0) {
        duneos_bin_err("rb", "no arguments received \xe2\x80\x94 command not run");
        duneos_exit(1);
    }

    duneos_opts_t o;
    if (duneos_bin_getopts(argc, argv, "y", &o) != 0) { duneos_bin_badopt("rb", o.bad, USAGE); duneos_exit(1); }
    if (argc - o.argi != 0) { duneos_bin_err("rb", USAGE); duneos_exit(1); }

    xym_tty_t tty;
    int rc = xym_tty_open(&tty, getenv("TTY"));
    if (rc == -ENOTTY) {
        duneos_bin_err("rb", "this shell has no serial console to receive on (telnet?)");
        duneos_exit(1);
    }
    if (rc != 0) {
        char m[96]; snprintf(m, sizeof(m), "console: %s", strerror(-rc));
        duneos_bin_err("rb", m);
        duneos_exit(1);
    }

    xym_posix_t px;
    xym_posix_init(&px, strcmp(cwd, "/") == 0 ? "" : cwd, duneos_opt(&o, 'y'));
    xym_line_t line = xym_tty_line(&tty);
    xym_file_t file = xym_posix_file(&px);
    int files = 0;
    xym_status_t st = xym_recv_batch(&line, &file, &files);
    xym_tty_close(&tty);

    if (st != XYM_OK) {
        char m[160];
        if (st == XYM_ERR_FILE && px.last_error)
            snprintf(m, sizeof(m), "%.80s: %s%s", px.final_path, strerror(-px.last_error),
                     px.last_error == -EEXIST ? " (-y replaces it)" : "");
        else snprintf(m, sizeof(m), "%s after %d file(s)", xym_status_text(st), files);
        duneos_bin_err("rb", m);
        duneos_exit(1);
    }
    char m[48];
    snprintf(m, sizeof(m), "%d file(s) received", files);
    duneos_bin_err("rb", m);
}
