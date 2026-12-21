/*
 * Pin-group probe. Every answer is one parsable line.
 *   run test_pinmux hold <node> <seconds>   open the node and keep it
 *   run test_pinmux open <node>             print ok or the errno name, then close
 *   run test_pinmux logic <gpio> <gpio>     open /dev/logic0, set the config, print ok or the errno name
 *   run test_pinmux cycle <n>               open and close /dev/uart1 and /dev/i2c-0 n times
 *   run test_pinmux handoff <node> <probe> <ms>
 *                                           wait until <node> opens (the group was released), then
 *                                           report when another app holds the group again, seen as
 *                                           <probe>, a function that conflicts with the one the
 *                                           other app takes, answering EBUSY (exit 1 past <ms>)
 * <node> is a path such as /dev/uart1.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include "duneos/logic_ioctl.h"
#include "duneos/meminfo.h"

extern void duneos_exit(int code);
extern int  usleep(unsigned int usec);

static void say(const char *fmt, ...)
{
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) write(STDOUT_FILENO, buf, (size_t)n);
}

static const char *errname(int e)
{
    switch (e) {
    case EBUSY:  return "EBUSY";
    case ENOENT: return "ENOENT";
    case EACCES: return "EACCES";
    case EIO:    return "EIO";
    case ENODEV: return "ENODEV";
    case EINVAL: return "EINVAL";
    default:     return "EOTHER";
    }
}

static uint32_t free_internal(void)
{
    duneos_meminfo_t mi;
    return duneos_meminfo(&mi) == 0 ? mi.internal_free : 0;
}

static int do_hold(const char *node, int seconds)
{
    int fd = open(node, O_RDWR);
    if (fd < 0) { say("hold: %s\r\n", errname(errno)); return 1; }
    say("hold: ok\r\n");
    for (int i = 0; i < seconds * 10; i++) usleep(100000);
    close(fd);
    return 0;
}

static int do_open(const char *node)
{
    int fd = open(node, O_RDWR);
    if (fd < 0) { say("%s\r\n", errname(errno)); return 1; }
    close(fd);
    say("ok\r\n");
    return 0;
}

static int do_logic(int a, int b)
{
    int fd = open("/dev/logic0", O_RDONLY);
    if (fd < 0) { say("%s\r\n", errname(errno)); return 1; }
    logic_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.channel_gpio[0] = (uint8_t)a;
    cfg.channel_gpio[1] = (uint8_t)b;
    cfg.n_channels      = 2;
    int rc = ioctl(fd, LOGIC_SET_CONFIG, &cfg);
    int e  = errno;
    close(fd);
    if (rc != 0) { say("%s\r\n", errname(e)); return 1; }
    say("ok\r\n");
    return 0;
}

static int do_cycle(int n)
{
    static const char *const k_nodes[] = { "/dev/uart1", "/dev/i2c-0" };
    int failures = 0;
    uint32_t before = free_internal();
    for (int i = 0; i < n; i++) {
        for (int k = 0; k < 2; k++) {
            int fd = open(k_nodes[k], O_RDWR);
            if (fd < 0) { failures++; continue; }
            close(fd);
        }
    }
    uint32_t after = free_internal();
    say("cycle: failures=%d free_before=%u free_after=%u\r\n",
        failures, (unsigned)before, (unsigned)after);
    return failures != 0;
}

static uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
}

/* Waits for node to open (the group was released), then polls probe until it is refused with
 * EBUSY, which means another app took the group, and says how long that took. Reopening node
 * would not show it: the same function is shared, so it opens beside its new holder. */
static int do_handoff(const char *node, const char *probe, int window_ms)
{
    uint32_t start = now_ms();
    for (;;) {
        int p = open(node, O_RDWR);
        if (p >= 0) { close(p); break; }
        if (now_ms() - start > 40000u) { say("handoff: never released\r\n"); return 1; }
        usleep(200000);   /* each refusal is a klog line */
    }
    uint32_t t0 = now_ms();
    for (;;) {
        uint32_t dt = now_ms() - t0;
        int p = open(probe, O_RDWR);
        if (p < 0 && errno == EBUSY) {
            say("handoff: taken after %u ms\r\n", (unsigned)dt);
            return dt > (uint32_t)window_ms;
        }
        if (p >= 0) close(p);
        if (dt > (uint32_t)window_ms + 3000u) { say("handoff: never taken\r\n"); return 1; }
        usleep(50000);
    }
}

static void usage(void)
{
    say("usage: test_pinmux hold <node> <s> | open <node> | logic <gpio> <gpio> | cycle <n> | "
        "handoff <node> <probe> <window_ms>\r\n");
}

void app_main(void)
{
    char abuf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8];
    char *cwd;
    int argc = duneos_bin_args(abuf, sizeof(abuf), &cwd, argv, 8);
    (void)cwd;

    int rc = 2;
    if (argc >= 4 && strcmp(argv[1], "hold") == 0)
        rc = do_hold(argv[2], atoi(argv[3]));
    else if (argc >= 3 && strcmp(argv[1], "open") == 0)
        rc = do_open(argv[2]);
    else if (argc >= 4 && strcmp(argv[1], "logic") == 0)
        rc = do_logic(atoi(argv[2]), atoi(argv[3]));
    else if (argc >= 5 && strcmp(argv[1], "handoff") == 0)
        rc = do_handoff(argv[2], argv[3], atoi(argv[4]));
    else if (argc >= 3 && strcmp(argv[1], "cycle") == 0)
        rc = do_cycle(atoi(argv[2]));
    else
        usage();
    duneos_exit(rc);
}
