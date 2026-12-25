/*
 * ntpd's flags, /etc/ntp.conf and server choice, and the scheduler's link rule, from the
 * SHIPPED apps/system/ntpd/ntpd_conf.c and sntp.c (pure half).
 */

#include <errno.h>
#include <string.h>

#include "ntpd_conf.h"
#include "sntp.h"
#include "tassert.h"

static void test_server_lines_give_the_hosts(void)
{
    ntpd_servers_t s;
    char msg[96];
    CHECK_INT(ntpd_conf_parse("server a iburst\nserver b\n", &s, msg, sizeof msg), 0);
    CHECK_INT(s.n, 2);
    CHECK_STR(s.host[0], "a");
    CHECK_STR(s.host[1], "b");

    CHECK_INT(ntpd_conf_parse("# c\n\n  server\tpool.ntp.org   iburst  \n", &s, msg, sizeof msg), 0);
    CHECK_INT(s.n, 1);
    CHECK_STR(s.host[0], "pool.ntp.org");
}

static void test_another_keyword_is_refused_by_name_and_line(void)
{
    ntpd_servers_t s;
    char msg[96];
    CHECK_INT(ntpd_conf_parse("server a\ndriftfile x\n", &s, msg, sizeof msg), -EINVAL);
    CHECK(strstr(msg, "driftfile") != NULL);
    CHECK(strstr(msg, "line 2") != NULL);

    CHECK_INT(ntpd_conf_parse("server a prefer\n", &s, msg, sizeof msg), -EINVAL);
    CHECK(strstr(msg, "prefer") != NULL);
    CHECK_INT(ntpd_conf_parse("server\n", &s, msg, sizeof msg), -EINVAL);
}

static void test_dash_p_overrides_the_file(void)
{
    char *v[] = { "ntpd", "-n", "-p", "c" };
    ntpd_args_t a;
    CHECK_INT(ntpd_parse_args(4, v, &a), 0);
    CHECK_INT(a.quit, 0);

    ntpd_servers_t file, out;
    char msg[96];
    ntpd_conf_parse("server a iburst\nserver b\n", &file, msg, sizeof msg);
    ntpd_servers_pick(&a.peers, &file, &out);
    CHECK_INT(out.n, 1);
    CHECK_STR(out.host[0], "c");

    ntpd_servers_t none = { .n = 0 };
    ntpd_servers_pick(&none, &file, &out);
    CHECK_INT(out.n, 2);
    ntpd_servers_pick(&none, &none, &out);
    CHECK_INT(out.n, 1);
    CHECK_STR(out.host[0], NTPD_DEFAULT_SERVER);
}

static void test_dash_p_repeats_and_dash_q_quits(void)
{
    char *v[] = { "ntpd", "-q", "-p", "a", "-p", "b" };
    ntpd_args_t a;
    CHECK_INT(ntpd_parse_args(6, v, &a), 0);
    CHECK_INT(a.quit, 1);
    CHECK_INT(a.peers.n, 2);
    CHECK_STR(a.peers.host[1], "b");

    char *bad[] = { "ntpd", "-x" };
    CHECK_INT(ntpd_parse_args(2, bad, &a), -EINVAL);
    CHECK_INT(a.bad, 'x');
    char *miss[] = { "ntpd", "-p" };
    CHECK_INT(ntpd_parse_args(2, miss, &a), -EINVAL);
}

static void test_a_sync_is_due_when_only_eth0_has_a_default_route(void)
{
    const ntpd_iface_t only_eth[] = { { "wlan0", 0 }, { "eth0", 1 } };
    const ntpd_iface_t none[] = { { "wlan0", 0 }, { "eth0", 0 } };
    sntp_sched_t s;
    sntp_sched_reset(&s);

    CHECK(!ntpd_link_up(none, 2));
    CHECK(!sntp_due(&s, ntpd_link_up(none, 2) != 0, 100));
    CHECK(ntpd_link_up(only_eth, 2));
    CHECK(sntp_due(&s, ntpd_link_up(only_eth, 2) != 0, 100));

    sntp_sched_note(&s, 1, 100);
    CHECK(!sntp_due(&s, true, 200));
    CHECK(sntp_due(&s, true, 100 + SNTP_RESYNC_S));
}

int main(void)
{
    test_server_lines_give_the_hosts();
    test_another_keyword_is_refused_by_name_and_line();
    test_dash_p_overrides_the_file();
    test_dash_p_repeats_and_dash_q_quits();
    test_a_sync_is_due_when_only_eth0_has_a_default_route();
    return t_report("test_ntpd_conf");
}
