/*
 * test_idle — board fixture: blocks for `ms` in nanosleep, duneos_recv or select, then
 * exits 0 (board runs of POSIX-05/06: RAM of several children, stack mark of a blocked task).
 *
 * The wait is cut in one-second chunks of the blocking wrappers, so a stop request ends
 * it at a safe point (ADR 060) and the software watchdog is fed between chunks.
 */

#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <time.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include <duneos/libdune.h>

#include "idle_cli.h"

#define IDLE_MAX_ARGS 4

extern void duneos_exit(int code);

static void say(const char *line)
{
    write(STDOUT_FILENO, line, strlen(line));
    write(STDOUT_FILENO, "\r\n", 2);
}

static void block_once(idle_mode_t mode, uint32_t ms)
{
    if (mode == IDLE_RECV) {
        duneos_msg_t msg;
        (void)duneos_recv(&msg, ms);
    } else if (mode == IDLE_SELECT) {
        struct timeval tv = { .tv_sec = (time_t)(ms / 1000u), .tv_usec = (suseconds_t)((ms % 1000u) * 1000u) };
        (void)select(0, NULL, NULL, NULL, &tv);
    } else {
        struct timespec ts = { .tv_sec = (time_t)(ms / 1000u), .tv_nsec = (long)((ms % 1000u) * 1000000u) };
        nanosleep(&ts, NULL);
    }
}

void app_main(void)
{
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[IDLE_MAX_ARGS + 1]; char *cwd;
    int argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, IDLE_MAX_ARGS + 1);

    idle_opts_t o = { .ms = IDLE_DEFAULT_MS, .mode = IDLE_SLEEP };
    if (argc > 0 && idle_parse(argc, argv, &o) != 0) {
        say(IDLE_USAGE);
        duneos_exit(1);
        return;
    }

    uint32_t left = o.ms;
    while (left > 0) {
        uint32_t chunk = idle_next_chunk(left);
        block_once(o.mode, chunk);
        duneos_wdt_reset();
        left -= chunk;
    }
    duneos_exit(0);
}
