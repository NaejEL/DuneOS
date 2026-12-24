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

#define CMD "rb"
#define USAGE "usage: rb [-y]"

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
        char ab[DUNEOS_EXEC_ARGS_BUF_SIZE]; char m[160]; xym_posix_t px;
        char *argv[8]; duneos_opts_t o; xym_tty_t tty; xym_line_t line; xym_file_t file;
    } *w = malloc(sizeof(*w));
    if (!w) { fail("out of memory"); duneos_exit(1); }
    char *cwd;
    int argc = duneos_bin_args_raw(w->ab, sizeof(w->ab), &cwd, w->argv, 8);
    if (argc <= 0) {
        fail("no arguments received \xe2\x80\x94 command not run");
        duneos_exit(1);
    }

    if (duneos_bin_getopts(argc, w->argv, "y", &w->o) != 0) { snprintf(w->m, sizeof(w->m), "invalid option -- '%c'", w->o.bad); fail(w->m); put2(USAGE "\r\n"); duneos_exit(1); }
    if (argc - w->o.argi != 0) { fail(USAGE); duneos_exit(1); }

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

    xym_posix_init(&w->px, strcmp(cwd, "/") == 0 ? "" : cwd, duneos_opt(&w->o, 'y'));
    w->line = xym_tty_line(&w->tty);
    w->file = xym_posix_file(&w->px);
    int files = 0;
    xym_status_t st = xym_recv_batch(&w->line, &w->file, &files);
    xym_tty_close(&w->tty);

    if (st != XYM_OK) {
        if (st == XYM_ERR_FILE && w->px.kept)
            snprintf(w->m, sizeof(w->m), "%.80s: cannot take its name (%s); the data is kept in %.80s",
                     w->px.final_path, strerror(-w->px.last_error), w->px.tmp_path);
        else if (st == XYM_ERR_FILE && w->px.last_error == -EBUSY)
            snprintf(w->m, sizeof(w->m), "%.80s: left by an earlier transfer; remove it first", w->px.tmp_path);
        else if (st == XYM_ERR_FILE && w->px.last_error)
            snprintf(w->m, sizeof(w->m), "%.80s: %s%s", w->px.final_path, strerror(-w->px.last_error),
                     w->px.last_error == -EEXIST ? " (-y replaces it)" : "");
        else snprintf(w->m, sizeof(w->m), "%s after %d file(s)", xym_status_text(st), files);
        fail(w->m);
        duneos_exit(1);
    }
    snprintf(w->m, sizeof(w->m), "%d file(s) received", files);
    fail(w->m);
    free(w);
}
