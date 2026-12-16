#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <errno.h>

extern int duneos_supervisor_restart_by_name(const char *name);
extern void duneos_exit(int code);

static void out(const char *s) { write(STDOUT_FILENO, s, strlen(s)); }
static void outf(const char *fmt, ...)
{
    char buf[128]; va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap); out(buf);
}

#include <duneos/bin_args.h>

void app_main(void)
{
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[4]; char *cwd;
    int argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, 4);
    (void)cwd;

    if (argc == 0) {
        out("restart: no arguments received — command not run\r\n");
        duneos_exit(1);
        return;
    }
    if (argc < 2) {
        out("usage: restart <name>\r\n");
        return;
    }

    int rc = duneos_supervisor_restart_by_name(argv[1]);
    switch (rc) {
    case 0:       outf("restart: '%s' queued\r\n", argv[1]); break;
    case -ENOENT: outf("restart: '%s' not found\r\n", argv[1]); break;
    case -EAGAIN: outf("restart: '%s' is still starting, try again\r\n", argv[1]); break;
    case -EINVAL: out("usage: restart <name>\r\n"); break;
    default:      outf("restart: '%s' failed (%d)\r\n", argv[1], rc); break;
    }
}
