/*
 * power — deep sleep and wake locks (ADR 067), through /dev/power.
 *
 *   power status                 lock counts and holders, wake pin, how this boot began
 *   power sleep [-f] [-t <s>]    deep sleep; -t wakes by itself after <s> seconds,
 *                                -f sleeps although a CPU lock is held
 *   power hold cpu|display       take the lock until the command is stopped (a test
 *                                and inhibit tool; Ctrl-C or kill releases it)
 *
 * Exit status: 0 done, 1 refused, failed or bad usage.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include <duneos/pm_ioctl.h>

#include "power_msg.h"

extern void duneos_exit(int code);
extern int  usleep(unsigned int usec);

#define EXIT_FAIL   1

#define USAGE "usage: power status | sleep [-f] [-t seconds] | hold cpu|display"

static void say(const char *s)
{
    write(STDOUT_FILENO, s, strlen(s));
}

static int fail(const char *msg)
{
    duneos_bin_err("power", msg);
    return EXIT_FAIL;
}

static const char *wake_text(uint32_t w)
{
    switch (w) {
    case PM_WAKE_PIN:   return "wake pin";
    case PM_WAKE_TIMER: return "timer";
    case PM_WAKE_OTHER: return "deep sleep";
    default:            return "no (cold boot or reset)";
    }
}

static void say_holders(const pm_status_t *st)
{
    char line[96];
    uint32_t n = st->holder_count < PM_HOLDERS_REPORT ? st->holder_count : PM_HOLDERS_REPORT;
    for (uint32_t i = 0; i < n; i++) {
        snprintf(line, sizeof line, "  holder %.*s:%s%s\n", PM_HOLDER_NAME_MAX,
                 st->holder[i].name,
                 (st->holder[i].mask & PM_LOCK_CPU) ? " cpu" : "",
                 (st->holder[i].mask & PM_LOCK_DISPLAY) ? " display" : "");
        say(line);
    }
    if (st->holder_count > n)
        say("  ...\n");
}

static int do_status(int fd)
{
    pm_status_t st;
    if (ioctl(fd, PM_GET_STATUS, &st) != 0)
        return fail(strerror(errno));
    char line[96];
    snprintf(line, sizeof line, "cpu locks: %u\ndisplay locks: %u\nscreen: %s\n",
             (unsigned)st.cpu_count, (unsigned)st.display_count,
             st.screen_off ? "off" : "on");
    say(line);
    say_holders(&st);
    if (st.wake_pin >= 0) {
        snprintf(line, sizeof line, "wake pin: GPIO%d, active %s\n", (int)st.wake_pin,
                 st.wake_active_low ? "low" : "high");
    } else {
        snprintf(line, sizeof line, "wake pin: none (this board cannot deep-sleep)\n");
    }
    say(line);
    snprintf(line, sizeof line, "woke from deep sleep: %s\n", wake_text(st.boot_wake));
    say(line);
    return 0;
}

static int do_sleep(int fd, uint32_t flags, uint32_t timer_s)
{
    pm_suspend_t req = { .flags = flags, .timer_s = timer_s };
    if (ioctl(fd, PM_SUSPEND, &req) == 0)
        return 0;
    int err = errno;
    uint32_t cpu = 0;
    pm_status_t st;
    if (err == EBUSY && ioctl(fd, PM_GET_STATUS, &st) == 0)
        cpu = st.cpu_count;
    char msg[160];
    power_sleep_msg(err, flags, cpu, strerror(err), msg, sizeof msg);
    return fail(msg);
}

static int parse_sleep(int argc, char **argv, uint32_t *flags, uint32_t *timer_s)
{
    *flags = 0;
    *timer_s = 0;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "-f") == 0) {
            *flags |= PM_SUSPEND_FORCE;
        } else if (strcmp(argv[i], "-t") == 0 && i + 1 < argc) {
            char *end;
            unsigned long v = strtoul(argv[++i], &end, 10);
            if (*end != '\0' || v == 0 || v > PM_SUSPEND_TIMER_MAX_S)
                return -1;
            *timer_s = (uint32_t)v;
        } else {
            return -1;
        }
    }
    return 0;
}

static int do_hold(int fd, uint32_t mask)
{
    if (ioctl(fd, PM_LOCK_ACQUIRE, &mask) != 0)
        return fail(strerror(errno));
    say("lock held; Ctrl-C releases it\n");
    for (;;)
        usleep(250 * 1000);
}

/* The exit status, or -1 for a command line it does not know. */
static int run(int argc, char **argv)
{
    int fd = open("/dev/power", O_RDWR);
    if (fd < 0)
        return fail(errno == EACCES ? "no POWER permission" : strerror(errno));

    int rc = -1;
    if (strcmp(argv[1], "status") == 0 && argc == 2) {
        rc = do_status(fd);
    } else if (strcmp(argv[1], "sleep") == 0) {
        uint32_t flags, timer_s;
        if (parse_sleep(argc, argv, &flags, &timer_s) == 0)
            rc = do_sleep(fd, flags, timer_s);
    } else if (strcmp(argv[1], "hold") == 0 && argc == 3) {
        if (strcmp(argv[2], "cpu") == 0)
            rc = do_hold(fd, PM_LOCK_CPU);
        else if (strcmp(argv[2], "display") == 0)
            rc = do_hold(fd, PM_LOCK_DISPLAY);
    }
    close(fd);
    return rc;
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 8);

    int rc = argc >= 2 ? run(argc, argv) : -1;
    if (rc < 0)
        rc = fail(USAGE);
    if (rc != 0)
        duneos_exit(rc);
}
