/*
 * sdk/net/net_exclusive.c: one network daemon at a time on a board without PSRAM,
 * compiled from the shipped source with the slot list, the stop, the launch and
 * /board.info faked.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "duneos/net_exclusive.h"
#include "tassert.h"

typedef struct {
    bool psram;
    bool sta_up, ap_up;
    int  stop_rc;
    bool stop_works;           /* the stopped daemon leaves its slot */
    unsigned gone_after_ms;    /* how long its slot lingers */
    unsigned waited;
    bool stopping;
    char log[512];
} fake_t;

static void note(fake_t *f, const char *s)
{
    size_t n = strlen(f->log);
    snprintf(f->log + n, sizeof(f->log) - n, "%s;", s);
}

static bool f_running(const char *name, void *c)
{
    fake_t *f = c;
    if (strcmp(name, "wpa_supplicant") == 0) return f->sta_up;
    return f->ap_up;
}

static int f_stop(const char *name, void *c)
{
    fake_t *f = c;
    note(f, "stop");
    if (f->stop_rc != 0) return f->stop_rc;
    f->stopping = true;
    f->waited   = 0;
    (void)name;
    return 0;
}

static int f_launch(const char *name, void *c)
{
    fake_t *f = c;
    note(f, strcmp(name, "hostapd") == 0 ? "launch-hostapd" : "launch-wpa_supplicant");
    return 0;
}

static bool f_psram(void *c) { return ((fake_t *)c)->psram; }
static void f_say(const char *m, void *c) { (void)m; note(c, "say"); }

static void f_wait(unsigned ms, void *c)
{
    fake_t *f = c;
    f->waited += ms;
    if (f->stopping && f->stop_works && f->waited >= f->gone_after_ms) {
        f->sta_up = false;
        f->ap_up  = false;
        f->stopping = false;
    }
}

static netx_ops_t ops_for(fake_t *f)
{
    netx_ops_t o = { f_running, f_stop, f_launch, f_psram, f_say, f_wait, f };
    return o;
}

static void test_the_order_is_message_stop_gone_start(void)
{
    fake_t f = { .ap_up = true, .stop_works = true, .gone_after_ms = 300 };
    netx_ops_t o = ops_for(&f);
    CHECK_INT(netx_start(&o, NETX_STATION), 0);
    CHECK_STR(f.log, "say;stop;launch-wpa_supplicant;");
    CHECK(!f.ap_up);
}

static void test_the_access_point_replaces_the_station(void)
{
    fake_t f = { .sta_up = true, .stop_works = true, .gone_after_ms = 0 };
    netx_ops_t o = ops_for(&f);
    CHECK_INT(netx_start(&o, NETX_ACCESS_POINT), 0);
    CHECK_STR(f.log, "say;stop;launch-hostapd;");
}

static void test_a_stop_that_does_not_complete_starts_nothing(void)
{
    fake_t f = { .ap_up = true, .stop_works = false };
    netx_ops_t o = ops_for(&f);
    CHECK_INT(netx_start(&o, NETX_STATION), -ETIMEDOUT);
    CHECK(strstr(f.log, "launch") == NULL);
    CHECK(f.waited >= NETX_STOP_WAIT_MS);
    CHECK(f.waited <= NETX_STOP_WAIT_MS + NETX_POLL_MS);
}

static void test_a_stop_error_starts_nothing(void)
{
    fake_t f = { .ap_up = true, .stop_rc = -EAGAIN };
    netx_ops_t o = ops_for(&f);
    CHECK_INT(netx_start(&o, NETX_STATION), -EAGAIN);
    CHECK(strstr(f.log, "launch") == NULL);
}

static void test_psram_boards_keep_both(void)
{
    fake_t f = { .psram = true, .ap_up = true, .stop_works = true };
    netx_ops_t o = ops_for(&f);
    CHECK_INT(netx_start(&o, NETX_STATION), 0);
    CHECK_STR(f.log, "launch-wpa_supplicant;");
    f.log[0] = '\0';
    CHECK_INT(netx_release_access_point(&o), 0);
    CHECK_STR(f.log, "");
    CHECK(f.ap_up);
}

static void test_the_other_daemon_idle_says_and_stops_nothing(void)
{
    fake_t f = { 0 };
    netx_ops_t o = ops_for(&f);
    CHECK_INT(netx_start(&o, NETX_STATION), 0);
    CHECK_STR(f.log, "launch-wpa_supplicant;");
}

static void test_turning_the_access_point_off_frees_the_room(void)
{
    fake_t f = { .ap_up = true, .stop_works = true, .gone_after_ms = 200 };
    netx_ops_t o = ops_for(&f);
    CHECK_INT(netx_release_access_point(&o), 0);
    CHECK(!f.ap_up);
    CHECK_STR(f.log, "stop;");
}

static void test_would_stop_asks_without_acting(void)
{
    fake_t f = { .sta_up = true, .stop_works = true };
    netx_ops_t ops = ops_for(&f);
    CHECK(netx_would_stop(&ops, NETX_ACCESS_POINT));
    CHECK(!netx_would_stop(&ops, NETX_STATION));
    CHECK_STR(f.log, "");
    f.psram = true;
    CHECK(!netx_would_stop(&ops, NETX_ACCESS_POINT));
    f.psram = false;
    f.sta_up = false;
    CHECK(!netx_would_stop(&ops, NETX_ACCESS_POINT));
}

static void test_board_info_psram(void)
{
    CHECK(!netx_info_has_psram(NULL));
    CHECK(!netx_info_has_psram("board: m5stack-cardputer\npsram: 0\nheap: 120000\n"));
    CHECK(netx_info_has_psram("board: t-embed\npsram: 8\nheap: 120000\n"));
    CHECK(!netx_info_has_psram("board: x\nnopsram: 8\n"));
}

int main(void)
{
    test_would_stop_asks_without_acting();
    test_the_order_is_message_stop_gone_start();
    test_the_access_point_replaces_the_station();
    test_a_stop_that_does_not_complete_starts_nothing();
    test_a_stop_error_starts_nothing();
    test_psram_boards_keep_both();
    test_the_other_daemon_idle_says_and_stops_nothing();
    test_turning_the_access_point_off_frees_the_room();
    test_board_info_psram();
    return t_report("test_net_exclusive");
}
