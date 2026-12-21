/*
 * test_bala_remote — a browser-less client of bala's web remote, for the peer boards.
 *
 *   test_bala_remote --host <ipv4> [--port <n>] --token <t> [--rate <hz>] [--seconds <s>]
 *                    [--pattern status|drive|badtoken|second]
 *
 * It prints one line at the end: ok= err= s200= s403= s409= s429= lat_ms p50= p95= max=.
 * A driving pattern ends with one zero command, on a normal end and on SIGINT/SIGTERM.
 */

#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "duneos/bin_args.h"
#include "duneos/httpc.h"
#include "duneos/libdune.h"

#include "tbr_core.h"

extern void duneos_exit(int code);
extern int  usleep(unsigned int useconds);

#define REQUEST_TIMEOUT_MS 1000

static volatile int s_stop;
static tbr_stats_t s_stats;

static void on_signal(int sig)
{
    (void)sig;
    s_stop = 1;
}

static void say(const char *s)
{
    write(STDOUT_FILENO, s, strlen(s));
}

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int drop_body(const void *data, size_t len, void *ctx)
{
    (void)data;
    (void)len;
    (void)ctx;
    return 0;
}

static void request(const char *url)
{
    int status = 0;
    int64_t t0 = now_ms();
    int rc = httpc_get(url, REQUEST_TIMEOUT_MS, drop_body, NULL, &status);
    uint32_t lat = (uint32_t)(now_ms() - t0);
    tbr_stats_add(&s_stats, rc == 0 ? status : 0, lat);
}

void app_main(void)
{
    char abuf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[16], *cwd;
    int argc = duneos_bin_args(abuf, sizeof(abuf), &cwd, argv, 16);

    static tbr_args_t a;
    if (tbr_parse_args(argc, argv, &a) != 0) {
        say("usage: test_bala_remote --host <ipv4> [--port <n>] --token <t> [--rate <hz>] "
            "[--seconds <s>] [--pattern status|drive|badtoken|second]\r\n");
        duneos_exit(2);
        return;
    }

    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    tbr_stats_init(&s_stats);

    char url[192];
    int64_t period = 1000 / a.rate;
    int64_t t_start = now_ms();
    uint32_t n = 0;
    while (!s_stop && now_ms() - t_start < (int64_t)a.seconds * 1000) {
        int64_t due = t_start + (int64_t)n * period;
        int64_t wait = due - now_ms();
        if (wait > 0) usleep((unsigned)(wait * 1000));
        if (tbr_url(&a, n, a.rate, url, sizeof(url)) < 0) break;
        request(url);
        n++;
    }

    if (tbr_stop_url(&a, n, url, sizeof(url)) > 0) {
        int status = 0;
        httpc_get(url, REQUEST_TIMEOUT_MS, drop_body, NULL, &status);
    }

    char line[160];
    if (tbr_stats_line(&s_stats, line, sizeof(line)) > 0) {
        say(line);
        say("\r\n");
    }
    duneos_exit(0);
}
