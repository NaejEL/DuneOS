#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>

extern int duneos_supervisor_stop_by_name(const char *name);

#include <duneos/bin_args.h>

#define USAGE "usage: stop <name>"

void app_main(void)
{
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[4]; char *cwd;
    int argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, 4);
    (void)cwd;

    if (argc == 0) {
        duneos_bin_err("stop", "no arguments received \xe2\x80\x94 command not run");
        duneos_exit(1);
    }
    duneos_opts_t o;
    if (duneos_bin_getopts(argc, argv, "", &o) != 0) {
        duneos_bin_badopt("stop", o.bad, USAGE);
        duneos_exit(1);
    }
    if (argc - o.argi != 1) {
        duneos_bin_err("stop", USAGE);
        duneos_exit(1);
    }
    const char *name = argv[o.argi];

    int rc = duneos_supervisor_stop_by_name(name);
    char m[128];
    if (rc == 0) {
        int n = snprintf(m, sizeof(m), "stop: '%s' stopped\r\n", name);
        write(STDOUT_FILENO, m, (size_t)(n < (int)sizeof(m) ? n : (int)sizeof(m) - 1));
        return;
    }
    const char *fmt;
    switch (rc) {
    case -ENOENT: fmt = "'%s' not found"; break;
    case -EBUSY:  fmt = "'%s' is this shell"; break;
    case -EAGAIN: fmt = "'%s' is still starting, try again"; break;
    case -EINVAL: fmt = USAGE; break;
    default:      fmt = "'%s' failed (%d)"; break;
    }
    snprintf(m, sizeof(m), fmt, name, rc);
    duneos_bin_err("stop", m);
    duneos_exit(1);
}
