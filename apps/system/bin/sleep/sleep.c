/*
 * sleep — wait N[smhd]..., BusyBox's operands added up. The wait is one blocking
 * nanosleep(): a stop request ends it at the sleep wrapper, which is how Ctrl-C reaches it.
 */

#include <stdint.h>
#include <time.h>
#include <unistd.h>

#include <duneos/bin_args.h>

#include "sleep_cli.h"

#define SLEEP_MAX_ARGS 16

void app_main(void)
{
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[SLEEP_MAX_ARGS]; char *cwd;
    int argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, SLEEP_MAX_ARGS);
    if (argc == 0) {
        duneos_bin_err("sleep", "no arguments received \xe2\x80\x94 command not run");
        duneos_exit(1);
    }
    if (argc > 1 && argv[1][0] == '-' && argv[1][1] && argv[1][1] != '.') {
        duneos_bin_badopt("sleep", argv[1][1], SLEEP_USAGE);
        duneos_exit(1);
    }

    uint64_t ms;
    if (sleep_parse(argc, argv, &ms) != 0) {
        duneos_bin_err("sleep", SLEEP_USAGE);
        duneos_exit(1);
    }

    struct timespec ts = { .tv_sec = (time_t)(ms / 1000), .tv_nsec = (long)(ms % 1000) * 1000000L };
    if (nanosleep(&ts, NULL) != 0) duneos_exit(1);
}
