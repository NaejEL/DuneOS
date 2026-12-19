/*
 * test_idle — board fixture, for the board runs of POSIX-05/06:
 *   test_idle [ms] [sleep|recv|select]  blocks in nanosleep, duneos_recv or select
 *   test_idle sock <ms>                 blocks in recvfrom() on a UDP socket (stack mark of a socket wait)
 *   test_idle spawn <n> <ms>            posix_spawn()s n sleeping children of itself, prints
 *                                       `spawned <n>`, sleeps <ms>, waitpid()s them, prints `reaped <n>`
 * Every mode exits 0 once the time is up.
 *
 * The wait is cut in one-second chunks of the blocking wrappers, so a stop request ends
 * it at a safe point (ADR 060) and the software watchdog is fed between chunks.
 */

#include <arpa/inet.h>
#include <netinet/in.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include <duneos/libdune.h>
#include <duneos/wifi.h>

#include "idle_cli.h"

#define IDLE_MAX_ARGS 4

extern void duneos_exit(int code);
extern char **environ;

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

static void say_count(const char *word, uint32_t n)
{
    char line[32];
    snprintf(line, sizeof line, "%s %u", word, (unsigned)n);
    say(line);
}

static void wait_chunks(idle_mode_t mode, uint32_t ms)
{
    uint32_t left = ms;
    while (left > 0) {
        uint32_t chunk = idle_next_chunk(left);
        block_once(mode, chunk);
        duneos_wdt_reset();
        left -= chunk;
    }
}

static int run_sock(uint32_t ms)
{
    (void)duneos_wifi_init();   /* the stack must be up before a socket exists */
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) { say("test_idle: socket failed"); return 1; }
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = 0 };
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    struct timeval tv = { .tv_sec = 1, .tv_usec = 0 };
    if (bind(fd, (struct sockaddr *)&a, sizeof a) != 0 ||
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) != 0) {
        say("test_idle: bind or SO_RCVTIMEO failed");
        close(fd);
        return 1;
    }
    char b[16];
    uint32_t left = ms;
    while (left > 0) {
        (void)recvfrom(fd, b, sizeof b, 0, NULL, NULL);
        duneos_wdt_reset();
        uint32_t chunk = idle_next_chunk(left);
        left -= chunk;
    }
    close(fd);
    return 0;
}

static int run_spawn(uint32_t n, uint32_t ms)
{
    char msbuf[12];
    snprintf(msbuf, sizeof msbuf, "%u", (unsigned)ms);
    char *cargv[] = { (char *)"test_idle", msbuf, (char *)"sleep", NULL };
    int pids[IDLE_MAX_CHILDREN];
    uint32_t up = 0;
    for (; up < n; up++) {
        if (posix_spawnp(&pids[up], "test_idle", NULL, NULL, cargv, environ) != 0) break;
    }
    say_count("spawned", up);
    wait_chunks(IDLE_SLEEP, ms);
    uint32_t done = 0;
    for (uint32_t i = 0; i < up; i++) {
        int st = 0;
        if (waitpid(pids[i], &st, 0) == pids[i] && WIFEXITED(st) && WEXITSTATUS(st) == 0) done++;
    }
    say_count("reaped", done);
    return (up == n && done == n) ? 0 : 1;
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

    if (o.mode == IDLE_SOCK) duneos_exit(run_sock(o.ms));
    else if (o.mode == IDLE_SPAWN) duneos_exit(run_spawn(o.children, o.ms));
    else {
        wait_chunks(o.mode, o.ms);
        duneos_exit(0);
    }
}
