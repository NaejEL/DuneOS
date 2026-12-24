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

#define CMD "rx"
#define USAGE "usage: rx FILE"

static void put2(const char *s)
{
    if (write(STDERR_FILENO, s, strlen(s)) < 0) duneos_exit(1);
}

static void fail(const char *msg)
{
    put2(CMD ": ");
    put2(msg);
    put2("\r\n");
}

void app_main(void)
{
    struct {
        char ab[DUNEOS_EXEC_ARGS_BUF_SIZE]; char path[XYM_PATH_MAX]; char m[160]; xym_posix_t px;
        char *argv[8]; duneos_opts_t o; xym_tty_t tty; xym_line_t line; xym_file_t file;
    } *w = malloc(sizeof(*w));
    if (!w) { fail("out of memory"); duneos_exit(1); }
    char *cwd;
    int argc = duneos_bin_args_raw(w->ab, sizeof(w->ab), &cwd, w->argv, 8);
    if (argc <= 0) {
        fail("no arguments received \xe2\x80\x94 command not run");
        duneos_exit(1);
    }

    if (duneos_bin_getopts(argc, w->argv, "", &w->o) != 0) { snprintf(w->m, sizeof(w->m), "invalid option -- '%c'", w->o.bad); fail(w->m); put2(USAGE "\r\n"); duneos_exit(1); }
    if (argc - w->o.argi != 1) { fail(USAGE); duneos_exit(1); }

    duneos_bin_resolve(w->argv[w->o.argi], cwd, w->path, sizeof(w->path));

    int rc = xym_tty_open(&w->tty, getenv("TTY"));
    if (rc == -ENOTTY) {
        fail("this shell has no serial console to receive on (telnet?)");
        duneos_exit(1);
    }
    if (rc != 0) {
        snprintf(w->m, sizeof(w->m), "console: %s", strerror(-rc));
        fail(w->m);
        duneos_exit(1);
    }

    xym_posix_init(&w->px, NULL, 1);
    w->line = xym_tty_line(&w->tty);
    w->file = xym_posix_file(&w->px);
    xym_status_t st = xym_recv_xmodem(&w->line, &w->file, w->path);
    xym_tty_close(&w->tty);

    if (st != XYM_OK) {
        if (st == XYM_ERR_FILE && w->px.kept)
            snprintf(w->m, sizeof(w->m), "cannot take the name (%s); the data is kept in %.80s",
                     strerror(-w->px.last_error), w->px.tmp_path);
        else if (st == XYM_ERR_FILE && w->px.last_error == -EBUSY)
            snprintf(w->m, sizeof(w->m), "%.80s: left by an earlier transfer; remove it first", w->px.tmp_path);
        else if (st == XYM_ERR_FILE && w->px.last_error) snprintf(w->m, sizeof(w->m), "%.80s: %s", w->argv[w->o.argi], strerror(-w->px.last_error));
        else snprintf(w->m, sizeof(w->m), "%s", xym_status_text(st));
        fail(w->m);
        duneos_exit(1);
    }
    free(w);
}
