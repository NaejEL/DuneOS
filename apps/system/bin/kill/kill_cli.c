#include "kill_cli.h"

#include <errno.h>
#include <stdio.h>

const char KILL_CLI_USAGE[] = "usage: kill <name>...";

static void diag(kill_say_fn say, const char *line, void *ctx) { say(line, 1, ctx); }

static void report(const char *name, int rc, kill_say_fn say, void *ctx)
{
    char line[160];
    switch (rc) {
    case 0:
        snprintf(line, sizeof line, "kill: '%s' stopped (start %s relaunches it)", name, name);
        break;
    case -ENOENT:
        snprintf(line, sizeof line, "kill: no running app '%s' (see ps)", name);
        break;
    case -EBUSY:
        snprintf(line, sizeof line, "kill: '%s' is this shell", name);
        break;
    case -EAGAIN:
        snprintf(line, sizeof line, "kill: '%s' is still starting, try again", name);
        break;
    default:
        snprintf(line, sizeof line, "kill: '%s' failed (%d)", name, rc);
        break;
    }
    say(line, rc != 0, ctx);
}

int kill_cli_run(int argc, char **argv, kill_stop_fn stop, kill_say_fn say, void *ctx)
{
    if (argc == 0) {
        diag(say, "kill: no arguments received — command not run", ctx);
        return KILL_EXIT_FAIL;
    }
    if (argc < 2) {
        say(KILL_CLI_USAGE, 1, ctx);
        return KILL_EXIT_FAIL;
    }
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-') {
            diag(say, "kill: signals are not supported", ctx);
            say(KILL_CLI_USAGE, 1, ctx);
            return KILL_EXIT_FAIL;
        }
    }

    int status = KILL_EXIT_OK;
    for (int i = 1; i < argc; i++) {
        int rc = stop(argv[i]);
        if (rc != 0) status = KILL_EXIT_FAIL;
        report(argv[i], rc, say, ctx);
    }
    return status;
}
