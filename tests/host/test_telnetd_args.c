/*
 * telnetd's command line, from the SHIPPED apps/system/telnetd/telnetd_args.c.
 */

#include <errno.h>
#include <string.h>

#include "telnetd_args.h"
#include "tassert.h"

static int run(int argc, char **argv, telnetd_args_t *a)
{
    return telnetd_parse_args(argc, argv, a);
}

static void test_no_flags_is_port_23(void)
{
    char *v[] = { "telnetd" };
    telnetd_args_t a;
    CHECK_INT(run(1, v, &a), 0);
    CHECK_INT(a.port, 23);
}

static void test_dash_p_sets_the_port(void)
{
    char *v[] = { "telnetd", "-p", "2323" };
    telnetd_args_t a;
    CHECK_INT(run(3, v, &a), 0);
    CHECK_INT(a.port, 2323);
}

static void test_a_port_out_of_range_is_refused(void)
{
    telnetd_args_t a;
    char *zero[] = { "telnetd", "-p", "0" };
    CHECK_INT(run(3, zero, &a), -EINVAL);
    CHECK_INT(a.bad, 'p');
    char *big[] = { "telnetd", "-p", "70000" };
    CHECK_INT(run(3, big, &a), -EINVAL);
    char *word[] = { "telnetd", "-p", "http" };
    CHECK_INT(run(3, word, &a), -EINVAL);
    char *none[] = { "telnetd", "-p" };
    CHECK_INT(run(2, none, &a), -EINVAL);
    CHECK_INT(a.bad, 'p');
    char *top[] = { "telnetd", "-p", "65535" };
    CHECK_INT(run(3, top, &a), 0);
    CHECK_INT(a.port, 65535);
}

static void test_dash_l_takes_only_the_login(void)
{
    telnetd_args_t a;
    char *ok[] = { "telnetd", "-l", "/bin/login" };
    CHECK_INT(run(3, ok, &a), 0);
    char *ls[] = { "telnetd", "-l", "/bin/ls" };
    CHECK_INT(run(3, ls, &a), -EINVAL);
    CHECK_INT(a.bad, 'l');
    /* a shell with no login is what this service stopped offering */
    char *sh[] = { "telnetd", "-l", "/bin/sh" };
    CHECK_INT(run(3, sh, &a), -EINVAL);
    CHECK_INT(a.bad, 'l');
    char *none[] = { "telnetd", "-l" };
    CHECK_INT(run(2, none, &a), -EINVAL);
}

static void test_dash_b_listens_on_one_address(void)
{
    telnetd_args_t a;
    char *none[] = { "telnetd" };
    CHECK_INT(run(1, none, &a), 0);
    CHECK_INT(a.has_addr, 0);
    char *ok[] = { "telnetd", "-b", "10.9.8.7", "-p", "2323" };
    CHECK_INT(run(5, ok, &a), 0);
    CHECK_INT(a.has_addr, 1);
    CHECK_INT(a.addr[0], 10); CHECK_INT(a.addr[1], 9); CHECK_INT(a.addr[2], 8); CHECK_INT(a.addr[3], 7);
    CHECK_INT(a.port, 2323);
    char *edge[] = { "telnetd", "-b", "0.0.0.0" };
    CHECK_INT(run(3, edge, &a), 0);
    CHECK_INT(a.has_addr, 1);
    char *top[] = { "telnetd", "-b", "255.255.255.255" };
    CHECK_INT(run(3, top, &a), 0);
    CHECK_INT(a.addr[3], 255);

    const char *bad[] = { "256.1.1.1", "1.2.3", "1.2.3.4.5", "1.2.3.", ".1.2.3", "a.b.c.d", "1.2.3.4x",
                          "1..2.3", "0001.2.3.4", "", "-1.2.3.4", "1.2.3.-4", "1 .2.3.4" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        char *v[] = { "telnetd", "-b", (char *)bad[i] };
        CHECK_INT(run(3, v, &a), -EINVAL);
        CHECK_INT(a.bad, 'b');
    }
    char *miss[] = { "telnetd", "-b" };
    CHECK_INT(run(2, miss, &a), -EINVAL);
}

static void test_the_usage_line_names_the_new_options(void)
{
    CHECK(strstr(TELNETD_USAGE, "-b ADDR") != NULL);
    CHECK(strstr(TELNETD_USAGE, "/bin/login") != NULL);
    CHECK(strstr(TELNETD_USAGE, "/bin/sh") == NULL);
}

static void test_dash_f_is_accepted_and_other_flags_are_not(void)
{
    telnetd_args_t a;
    char *ok[] = { "telnetd", "-F", "-p", "2323", "-l", "/bin/login" };
    CHECK_INT(run(6, ok, &a), 0);
    CHECK_INT(a.port, 2323);
    char *bad[] = { "telnetd", "-x" };
    CHECK_INT(run(2, bad, &a), -EINVAL);
    CHECK_INT(a.bad, 'x');
    char *op[] = { "telnetd", "2323" };
    CHECK_INT(run(2, op, &a), -EINVAL);
}

static void test_a_bare_dash_is_refused_without_reading_past_it(void)
{
    telnetd_args_t a;
    char *dash[] = { "telnetd", "-" };
    CHECK_INT(run(2, dash, &a), -EINVAL);
    CHECK_INT(a.bad, '-');
    char *tail[] = { "telnetd", "-p", "2323", "-" };
    CHECK_INT(run(4, tail, &a), -EINVAL);
}

int main(void)
{
    test_no_flags_is_port_23();
    test_dash_p_sets_the_port();
    test_a_port_out_of_range_is_refused();
    test_dash_l_takes_only_the_login();
    test_dash_b_listens_on_one_address();
    test_the_usage_line_names_the_new_options();
    test_dash_f_is_accepted_and_other_flags_are_not();
    test_a_bare_dash_is_refused_without_reading_past_it();
    return t_report("test_telnetd_args");
}
