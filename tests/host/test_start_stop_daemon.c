/*
 * SHELL-RUN-01 AC9: the argument handling of `start-stop-daemon`, compiled from the
 * shipped ssd_cli.c.
 */

#include <string.h>

#include "ssd_cli.h"
#include "tassert.h"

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

int main(void)
{
    test_accepted();
    test_args_after_dashes();
    test_refused();
    test_running();
    return t_report("test_start_stop_daemon");
}
