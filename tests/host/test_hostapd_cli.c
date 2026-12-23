/*
 * tests/host/test_hostapd_cli.c — hostapd_cli over a fake state file, daemon and clock,
 * compiled from apps/system/bin/hostapd_cli/hostapd_cli_core.c.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "hostapd_cli_core.h"
#include "tassert.h"

static struct {
    char state[512];
    int  have_state;
    int  dead;          /* no hostapd slot is running; the state file may still be there */
    int  send_rc;
    char sent[16];
    char answer[512];
    int  answer_after_ms;
    int  clients;
    uint32_t now;
    uint32_t answer_at;
    int  answered;
    char out[2048];
    char err[512];
} F;

static int f_running(void *ctx)
{
    (void)ctx;
    return !F.dead;
}

static int f_read(void *ctx, char *buf, size_t cap)
{
    (void)ctx;
    if (F.sent[0] && F.answer[0] && !F.answered && F.now >= F.answer_at) {
        snprintf(F.state, sizeof(F.state), "%s", F.answer);
        F.answered = 1;
    }
    if (!F.have_state) return -ENOENT;
    size_t n = strlen(F.state);
    if (n >= cap) n = cap - 1;
    memcpy(buf, F.state, n);
    return (int)n;
}

static int f_send(void *ctx, const char *verb)
{
    (void)ctx;
    snprintf(F.sent, sizeof(F.sent), "%s", verb);
    F.answer_at = F.now + (uint32_t)F.answer_after_ms;
    return F.send_rc;
}

static int f_clients(void *ctx, duneos_wifi_ap_client_t *out, int max)
{
    (void)ctx;
    memset(out, 0, sizeof(*out) * (size_t)max);
    if (F.clients >= 1) {
        uint8_t m[6] = { 0xaa, 0xbb, 0xcc, 0x00, 0x11, 0x22 };
        memcpy(out[0].mac, m, 6);
        snprintf(out[0].ip, sizeof(out[0].ip), "192.168.4.2");
    }
    if (F.clients >= 2) {
        uint8_t m[6] = { 0xde, 0xad, 0xbe, 0xef, 0x00, 0x01 };
        memcpy(out[1].mac, m, 6);
    }
    return F.clients;
}

static uint32_t f_now(void *ctx)
{
    (void)ctx;
    return F.now;
}

static void f_sleep(void *ctx, unsigned ms)
{
    (void)ctx;
    F.now += ms;
}

static void f_out(void *ctx, const char *line)
{
    (void)ctx;
    size_t n = strlen(F.out);
    snprintf(F.out + n, sizeof(F.out) - n, "%s\n", line);
}

static void f_err(void *ctx, const char *line)
{
    (void)ctx;
    size_t n = strlen(F.err);
    snprintf(F.err + n, sizeof(F.err) - n, "%s\n", line);
}

static const hcli_env_t ENV = {
    .running = f_running, .read_state = f_read, .send_verb = f_send, .clients = f_clients,
    .now_ms = f_now, .sleep_ms = f_sleep, .out = f_out, .err = f_err,
};

static int run(const char *a, const char *b, const char *c)
{
    char *argv[4] = { (char *)"hostapd_cli", (char *)a, (char *)b, (char *)c };
    int argc = c ? 4 : b ? 3 : a ? 2 : 1;
    return hcli_run(&ENV, argc, argv);
}

static void state(const char *text)
{
    snprintf(F.state, sizeof(F.state), "%s", text);
    F.have_state = 1;
}

static int has(const char *needle)
{
    return strstr(F.out, needle) != NULL;
}

static int err_has(const char *needle)
{
    return strstr(F.err, needle) != NULL;
}

#define DOWN "state=DISABLED\nerror=none\ndetail=\nssid=\nchannel=0\nwpa=0\nkey_mgmt=\npairwise=\nnum_sta=0\naddress=\nowner=0\nseq=1\n"
#define UP2 "state=ENABLED\nerror=none\ndetail=\nssid=duneos\nchannel=6\nwpa=2\nkey_mgmt=WPA-PSK\npairwise=CCMP\nnum_sta=2\naddress=192.168.4.1\nowner=100\nseq=3\n"

static void test_status_down(void)
{
    memset(&F, 0, sizeof(F));
    state(DOWN);
    CHECK_INT(run("status", NULL, NULL), 0);
    CHECK(has("state=DISABLED\n"));
    CHECK(has("error=none\n"));
}

static void test_status_up_wpa2_with_two_stations(void)
{
    memset(&F, 0, sizeof(F));
    state(UP2);
    CHECK_INT(run("-i", "ap0", NULL), 1);
    memset(F.out, 0, sizeof(F.out));
    char *argv[4] = { (char *)"hostapd_cli", (char *)"-i", (char *)"ap0", (char *)"status" };
    CHECK_INT(hcli_run(&ENV, 4, argv), 0);
    CHECK(has("state=ENABLED\n"));
    CHECK(has("key_mgmt=WPA-PSK\n"));
    CHECK(has("pairwise=CCMP\n"));
    CHECK(has("num_sta=2\n"));
    CHECK(has("address=192.168.4.1\n"));
}

static void test_status_owned_by_another_pid(void)
{
    memset(&F, 0, sizeof(F));
    state("state=DISABLED\nerror=EBUSY\ndetail=\nssid=x\nchannel=1\nwpa=0\nkey_mgmt=NONE\npairwise=\nnum_sta=0\naddress=\nowner=77\nseq=4\n");
    CHECK_INT(run("status", NULL, NULL), 1);
    CHECK(has("error=EBUSY\n"));
    CHECK(has("owner=77\n"));
}

static void test_not_running(void)
{
    memset(&F, 0, sizeof(F));
    CHECK_INT(run("status", NULL, NULL), 1);
    CHECK(err_has("hostapd_cli: hostapd not running\n"));
    CHECK_STR(F.out, "");

    memset(&F, 0, sizeof(F));
    state(DOWN);
    F.send_rc = -1;
    CHECK_INT(run("enable", NULL, NULL), 1);
    CHECK(err_has("hostapd_cli: hostapd not running\n"));
    CHECK_STR(F.out, "");

    memset(&F, 0, sizeof(F));
    CHECK_INT(run("all_sta", NULL, NULL), 1);
    CHECK(err_has("hostapd_cli: hostapd not running\n"));
    CHECK_STR(F.out, "");
}

static void test_stale_state_after_kill(void)
{
    memset(&F, 0, sizeof(F));
    state(UP2);
    F.dead = 1;
    CHECK_INT(run("status", NULL, NULL), 1);
    CHECK(err_has("hostapd_cli: hostapd not running\n"));
    CHECK_STR(F.out, "");
    CHECK(!has("state=ENABLED"));

    memset(F.err, 0, sizeof(F.err));
    CHECK_INT(run("all_sta", NULL, NULL), 1);
    CHECK(err_has("hostapd_cli: hostapd not running\n"));
    CHECK_STR(F.out, "");

    memset(F.err, 0, sizeof(F.err));
    CHECK_INT(run("enable", NULL, NULL), 1);
    CHECK(err_has("hostapd_cli: hostapd not running\n"));
    CHECK_STR(F.out, "");
    CHECK_STR(F.sent, "");
}

static void test_all_sta_with_and_without_a_lease(void)
{
    memset(&F, 0, sizeof(F));
    state(UP2);
    F.clients = 2;
    CHECK_INT(run("all_sta", NULL, NULL), 0);
    CHECK_STR(F.out, "aa:bb:cc:00:11:22\nip=192.168.4.2\nde:ad:be:ef:00:01\n");

    memset(&F, 0, sizeof(F));
    state(UP2);
    CHECK_INT(run("all_sta", NULL, NULL), 0);
    CHECK_STR(F.out, "");
}

static void test_enable_waits_for_the_answer(void)
{
    memset(&F, 0, sizeof(F));
    state(DOWN);
    snprintf(F.answer, sizeof(F.answer), "%s", UP2);
    F.answer_after_ms = 1500;
    CHECK_INT(run("enable", NULL, NULL), 0);
    CHECK_STR(F.sent, "ENABLE");
    CHECK_STR(F.out, "OK\n");
    CHECK(F.now >= 1500 && F.now < 3000);
}

static void test_enable_error_gives_exit_1(void)
{
    memset(&F, 0, sizeof(F));
    state(DOWN);
    snprintf(F.answer, sizeof(F.answer),
             "state=DISABLED\nerror=EBUSY\ndetail=\nssid=x\nchannel=1\nwpa=0\nkey_mgmt=NONE\npairwise=\nnum_sta=0\naddress=\nowner=77\nseq=2\n");
    CHECK_INT(run("enable", NULL, NULL), 1);
    CHECK(has("error=EBUSY\n"));
    CHECK(has("owner=77\n"));
}

static void test_reload_names_the_refused_key(void)
{
    memset(&F, 0, sizeof(F));
    state(UP2);
    snprintf(F.answer, sizeof(F.answer),
             "state=ENABLED\nerror=EINVAL\ndetail=hostapd: unsupported key 'driver' (line 4)\nssid=duneos\nchannel=6\nwpa=2\nkey_mgmt=WPA-PSK\npairwise=CCMP\nnum_sta=0\naddress=\nowner=100\nseq=4\n");
    CHECK_INT(run("reload", NULL, NULL), 1);
    CHECK(has("error=EINVAL\n"));
    CHECK(has("'driver'"));
}

static void test_disable_ok_and_timeout(void)
{
    memset(&F, 0, sizeof(F));
    state(UP2);
    snprintf(F.answer, sizeof(F.answer), "%s", DOWN);
    CHECK_INT(run("disable", NULL, NULL), 0);
    CHECK_STR(F.sent, "DISABLE");

    memset(&F, 0, sizeof(F));
    state(UP2);
    CHECK_INT(run("disable", NULL, NULL), 1);
    CHECK(err_has("no answer"));
    CHECK(F.now >= HCLI_WAIT_MS);
}

static void test_usage(void)
{
    memset(&F, 0, sizeof(F));
    state(DOWN);
    CHECK_INT(run("bogus", NULL, NULL), 1);
    CHECK(err_has("usage: hostapd_cli"));
    CHECK_STR(F.out, "");
    memset(&F, 0, sizeof(F));
    CHECK_INT(run("-i", "wlan0", "status"), 1);
    CHECK(err_has("the AP interface is ap0"));
    memset(&F, 0, sizeof(F));
    CHECK_INT(run(NULL, NULL, NULL), 1);
    memset(&F, 0, sizeof(F));
    state(DOWN);
    CHECK_INT(run("-x", "status", NULL), 1);
    CHECK_STR(F.err, "hostapd_cli: invalid option -- 'x'\n" HCLI_USAGE "\n");
    CHECK_STR(F.out, "");
}

int main(void)
{
    test_status_down();
    test_status_up_wpa2_with_two_stations();
    test_status_owned_by_another_pid();
    test_not_running();
    test_stale_state_after_kill();
    test_all_sta_with_and_without_a_lease();
    test_enable_waits_for_the_answer();
    test_enable_error_gives_exit_1();
    test_reload_names_the_refused_key();
    test_disable_ok_and_timeout();
    test_usage();
    return t_report("test_hostapd_cli");
}
