/*
 * SHELL-RUN-01 AC9: the argument handling of `start-stop-daemon`, compiled from the
 * shipped ssd_cli.c, and its write_args()/full_path(), compiled from the shipped
 * start-stop-daemon.c.
 */

#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ssd_cli.h"
#include "tassert.h"

#define EXEC_ARGS_PATH ".exec_args_test"
#define app_main       ssd_app_main
#include "../../apps/system/bin/ps/proc_list.h"

void duneos_exit(int code) { exit(code); }
int proc_list_each(proc_visit_fn fn, void *ctx) { (void)fn; (void)ctx; return 0; }
int duneos_supervisor_launch(const char *path) { (void)path; return 0; }
#include "start-stop-daemon.c"

static int parse(ssd_req_t *r, char *msg, int argc, ...)
{
    static char *argv[16];
    __builtin_va_list ap;
    __builtin_va_start(ap, argc);
    for (int i = 0; i < argc; i++) argv[i] = __builtin_va_arg(ap, char *);
    __builtin_va_end(ap);
    return ssd_parse(argc, argv, r, msg, 160);
}

static void test_accepted(void)
{
    ssd_req_t r;
    char msg[160];

    CHECK_INT(parse(&r, msg, 6, "start-stop-daemon", "-S", "-b", "-x", "/bin/dnsmasq", "--"), 0);
    CHECK_STR(r.exec, "/bin/dnsmasq");
    CHECK_INT(r.nargs, 0);

    CHECK_INT(parse(&r, msg, 5, "start-stop-daemon", "-S", "-b", "-x", "wifi_daemon"), 0);
    CHECK_STR(r.exec, "wifi_daemon");
    CHECK_INT(r.nargs, 0);

    CHECK_INT(parse(&r, msg, 5, "start-stop-daemon", "-Sb", "-x", "a", "--"), 0);
    CHECK_STR(r.exec, "a");

    CHECK_INT(parse(&r, msg, 3, "start-stop-daemon", "-Sbx", "/bin/a"), 0);
    CHECK_STR(r.exec, "/bin/a");

    CHECK_INT(parse(&r, msg, 3, "start-stop-daemon", "-S", "-bx/bin/a"), 0);
    CHECK_STR(r.exec, "/bin/a");
}

static void test_args_after_dashes(void)
{
    ssd_req_t r;
    char msg[160];

    CHECK_INT(parse(&r, msg, 9, "start-stop-daemon", "-S", "-b", "-x", "/bin/hostapd",
                    "--", "-B", "/etc/hostapd.conf", "-x"), 0);
    CHECK_STR(r.exec, "/bin/hostapd");
    CHECK_INT(r.nargs, 3);
    CHECK_STR(r.args[0], "-B");
    CHECK_STR(r.args[1], "/etc/hostapd.conf");
    CHECK_STR(r.args[2], "-x");
}

static void test_refused(void)
{
    ssd_req_t r;
    char msg[160];

    CHECK_INT(parse(&r, msg, 6, "start-stop-daemon", "-K", "-b", "-x", "/bin/a", "--"), -1);
    CHECK_STR(msg, "start-stop-daemon: -K is not supported");

    const char *flags[] = { "-p", "-n", "-a", "-d", "-c", "-N", "-m", "-t", "-o", "-q", "-v" };
    for (size_t i = 0; i < sizeof flags / sizeof flags[0]; i++) {
        char want[64];
        snprintf(want, sizeof want, "start-stop-daemon: %s is not supported", flags[i]);
        CHECK_INT(parse(&r, msg, 6, "start-stop-daemon", "-S", "-b", "-x", "/bin/a", (char *)flags[i]), -1);
        CHECK_STR(msg, want);
    }

    CHECK_INT(parse(&r, msg, 4, "start-stop-daemon", "-S", "-x", "/bin/a"), -1);
    CHECK_STR(msg, "start-stop-daemon: -S without -b is not supported");

    CHECK_INT(parse(&r, msg, 3, "start-stop-daemon", "-S", "-b"), -1);
    CHECK_STR(msg, SSD_USAGE);
    CHECK_INT(parse(&r, msg, 1, "start-stop-daemon"), -1);
    CHECK_STR(msg, SSD_USAGE);
    CHECK_INT(parse(&r, msg, 4, "start-stop-daemon", "-b", "-x", "/bin/a"), -1);
    CHECK_STR(msg, SSD_USAGE);
    CHECK_INT(parse(&r, msg, 4, "start-stop-daemon", "-S", "-b", "-x"), -1);
    CHECK_STR(msg, SSD_USAGE);
    CHECK_INT(parse(&r, msg, 3, "start-stop-daemon", "-S", "plain"), -1);
    CHECK_STR(msg, SSD_USAGE);
}

static void test_running(void)
{
    char out[96];

    ssd_running_msg("/bin/dnsmasq", 7, out, sizeof out);
    CHECK_STR(out, "/bin/dnsmasq is already running\r\n7");

    ssd_name("/bin/dnsmasq", out, sizeof out);
    CHECK_STR(out, "dnsmasq");
    ssd_name("/sd/apps/snake.dap", out, sizeof out);
    CHECK_STR(out, "snake");
    ssd_name("wifi_daemon", out, sizeof out);
    CHECK_STR(out, "wifi_daemon");
}

static void test_write_args(void)
{
    char *argv[] = { "dnsmasq", "-C", "/etc/dnsmasq.conf" };
    char  got[256];

    CHECK_INT(write_args("/sd", 3, argv), 0);
    int fd = open(EXEC_ARGS_PATH, O_RDONLY);
    CHECK(fd >= 0);
    ssize_t n = read(fd, got, sizeof got - 1);
    close(fd);
    CHECK(n > 0);
    got[n > 0 ? n : 0] = 0;
    CHECK_STR(got, "/sd\n3\ndnsmasq\n-C\n/etc/dnsmasq.conf\n");
    unlink(EXEC_ARGS_PATH);

    struct rlimit old, lim = { 8, 8 };
    getrlimit(RLIMIT_FSIZE, &old);
    signal(SIGXFSZ, SIG_IGN);
    setrlimit(RLIMIT_FSIZE, &lim);
    int rc = write_args("/sd", 3, argv);
    setrlimit(RLIMIT_FSIZE, &old);
    CHECK(rc != 0);
    CHECK_INT(access(EXEC_ARGS_PATH, F_OK), -1);
}

static void test_full_path(void)
{
    char out[SSD_PATH_MAX];
    char exec[300];

    CHECK_INT(full_path("/bin/a", "/sd", out, sizeof out), 0);
    CHECK_STR(out, "/bin/a.dap");
    CHECK_INT(full_path("x/a.dap", "/sd", out, sizeof out), 0);
    CHECK_STR(out, "/sd/x/a.dap");

    memset(exec, 'a', sizeof exec);
    exec[0] = '/';
    exec[200] = 0;
    CHECK_INT(full_path(exec, "/", out, sizeof out), 0);
    CHECK_INT((int)strlen(out), 204);
    exec[200] = 'a';
    exec[260] = 0;
    CHECK_INT(full_path(exec, "/", out, sizeof out), -1);
}

int main(void)
{
    test_write_args();
    test_full_path();
    test_accepted();
    test_args_after_dashes();
    test_refused();
    test_running();
    return t_report("test_start_stop_daemon");
}
