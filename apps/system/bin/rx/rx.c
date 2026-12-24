/*
 * rx — receive one file over XMODEM on the shell's console, as BusyBox's `rx FILE`.
 * The line is raw for the whole transfer and given back as it was.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include <duneos/xym_posix.h>
#include <duneos/xym_tty.h>

#define USAGE "usage: rx FILE"

void app_main(void)
{
    struct { char ab[DUNEOS_EXEC_ARGS_BUF_SIZE]; char path[XYM_PATH_MAX]; char m[160]; xym_posix_t px; } *w = malloc(sizeof(*w));
    if (!w) { duneos_bin_err("rx", "out of memory"); duneos_exit(1); }
    char *argv[8]; char *cwd;
    int argc = duneos_bin_args(w->ab, sizeof(w->ab), &cwd, argv, 8);
    if (argc == 0) {
        duneos_bin_err("rx", "no arguments received \xe2\x80\x94 command not run");
        duneos_exit(1);
    }

    duneos_opts_t o;
    if (duneos_bin_getopts(argc, argv, "", &o) != 0) { duneos_bin_badopt("rx", o.bad, USAGE); duneos_exit(1); }
    if (argc - o.argi != 1) { duneos_bin_err("rx", USAGE); duneos_exit(1); }

    duneos_bin_resolve(argv[o.argi], cwd, w->path, sizeof(w->path));

    xym_tty_t tty;
    int rc = xym_tty_open(&tty, getenv("TTY"));
    if (rc == -ENOTTY) {
        duneos_bin_err("rx", "this shell has no serial console to receive on (telnet?)");
        duneos_exit(1);
    }
    if (rc != 0) {
        snprintf(w->m, sizeof(w->m), "console: %s", strerror(-rc));
        duneos_bin_err("rx", w->m);
        duneos_exit(1);
    }

    xym_posix_init(&w->px, NULL, 1);
    xym_line_t line = xym_tty_line(&tty);
    xym_file_t file = xym_posix_file(&w->px);
    xym_status_t st = xym_recv_xmodem(&line, &file, w->path);
    xym_tty_close(&tty);

    if (st != XYM_OK) {
        if (st == XYM_ERR_FILE && w->px.last_error) snprintf(w->m, sizeof(w->m), "%.80s: %s", argv[o.argi], strerror(-w->px.last_error));
        else snprintf(w->m, sizeof(w->m), "%s", xym_status_text(st));
        duneos_bin_err("rx", w->m);
        duneos_exit(1);
    }
    free(w);
}
