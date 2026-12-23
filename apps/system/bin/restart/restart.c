#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>

extern int duneos_supervisor_restart_by_name(const char *name);

#include <duneos/bin_args.h>

#define USAGE "usage: restart <name>"

void app_main(void)
{
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[4]; char *cwd;
    int argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, 4);
    (void)cwd;

    if (argc == 0) {
        duneos_bin_err("restart", "no arguments received \xe2\x80\x94 command not run");
        duneos_exit(1);
    }
    duneos_opts_t o;
    if (duneos_bin_getopts(argc, argv, "", &o) != 0) {
        duneos_bin_badopt("restart", o.bad, USAGE);
        duneos_exit(1);
    }
    if (argc - o.argi != 1) {
        duneos_bin_err("restart", USAGE);
        duneos_exit(1);
    }
    const char *name = argv[o.argi];

    int rc = duneos_supervisor_restart_by_name(name);
    char m[128];
    if (rc == 0) {
        int n = snprintf(m, sizeof(m), "restart: '%s' queued\r\n", name);
        write(STDOUT_FILENO, m, (size_t)(n < (int)sizeof(m) ? n : (int)sizeof(m) - 1));
        return;
    }
    const char *fmt;
    switch (rc) {
    case -ENOENT: fmt = "'%s' not found"; break;
    case -EAGAIN: fmt = "'%s' is still starting, try again"; break;
    case -EINVAL: fmt = USAGE; break;
    default:      fmt = "'%s' failed (%d)"; break;
    }
    snprintf(m, sizeof(m), fmt, name, rc);
    duneos_bin_err("restart", m);
    duneos_exit(1);
}
