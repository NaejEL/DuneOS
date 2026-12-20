/*
 * apps/system/bin/iw/iw_join.c as shipped: `iw join` and its session-only form.
 */
#include <string.h>

#include "iw_join.h"
#include "tassert.h"

static void test_join_temp_makes_the_temporary_command(void)
{
    char *argv[] = { "iw", "join", "--temp", "peer-open", NULL };
    iw_join_t j;
    CHECK_INT(iw_join_parse(4, argv, &j), IW_JOIN_OK);
    CHECK(j.temp);
    CHECK_STR(j.ssid, "peer-open");
    CHECK(j.psk == NULL);
    CHECK_STR(j.cmd, "JOINTEMP peer-open");
}

static void test_join_temp_takes_no_password_and_needs_an_ssid(void)
{
    iw_join_t j;
    char *with_psk[] = { "iw", "join", "--temp", "peer-open", "secret", NULL };
    CHECK_INT(iw_join_parse(5, with_psk, &j), IW_JOIN_USAGE);
    char *alone[] = { "iw", "join", "--temp", NULL };
    CHECK_INT(iw_join_parse(3, alone, &j), IW_JOIN_USAGE);
    char *bare[] = { "iw", "join", NULL };
    CHECK_INT(iw_join_parse(2, bare, &j), IW_JOIN_USAGE);
}

static void test_a_long_ssid_is_refused(void)
{
    char ssid[40];
    memset(ssid, 'a', sizeof(ssid));
    ssid[33] = '\0';
    char *temp[] = { "iw", "join", "--temp", ssid, NULL };
    iw_join_t j;
    CHECK_INT(iw_join_parse(4, temp, &j), IW_JOIN_TOO_LONG);
    char *saved[] = { "iw", "join", ssid, NULL };
    CHECK_INT(iw_join_parse(3, saved, &j), IW_JOIN_TOO_LONG);

    ssid[32] = '\0';
    CHECK_INT(iw_join_parse(4, temp, &j), IW_JOIN_OK);
}

static void test_the_saved_join_is_unchanged(void)
{
    iw_join_t j;
    char *plain[] = { "iw", "join", "home", NULL };
    CHECK_INT(iw_join_parse(3, plain, &j), IW_JOIN_OK);
    CHECK(!j.temp);
    CHECK(j.psk == NULL);
    CHECK_STR(j.cmd, "JOIN home");

    char *with_psk[] = { "iw", "join", "home", "hunter22", NULL };
    CHECK_INT(iw_join_parse(4, with_psk, &j), IW_JOIN_OK);
    CHECK_STR(j.psk, "hunter22");
    CHECK_STR(j.cmd, "JOIN home");
}

int main(void)
{
    test_join_temp_makes_the_temporary_command();
    test_join_temp_takes_no_password_and_needs_an_ssid();
    test_a_long_ssid_is_refused();
    test_the_saved_join_is_unchanged();
    return t_report("test_iw_join");
}
