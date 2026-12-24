/*
 * tests/host/test_hostapd.c — hostapd: the configuration parser (sdk/net/hostapd_conf.c) and
 * the daemon logic (apps/system/hostapd/hostapd_core.c) over a fake AP API, fake files, a fake
 * clock and a fake interface registry, compiled from the shipped sources.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "duneos/hostapd_conf.h"
#include "duneos/wifi.h"
#include "hostapd_core.h"
#include "hostapd_cli_core.h"
#include "tassert.h"

#define SENTINEL "SENTINEL-PSK-not-a-secret"
#define BUILTIN_ADDR 0x0104A8C0u
#define IFUPDOWN_ADDR 0x0105A8C0u

static struct {
    struct { const char *path; const char *text; } files[4];
    int  nfiles;

    int  start_calls, stop_calls, status_calls;
    char last_ssid[40];
    int  last_channel;
    unsigned last_flags;
    int  last_psk_null;
    const char *psk_ptr;
    int  start_rc;
    int  start_rc_once;
    int  reads;

    int  ap_up, ap_owner, ap_stations;
    char ap_ip[16];
    int  statik;
    uint32_t addr;

    char state[HOSTAPD_STATE_MAX + 1];
    int  publishes;
    int  first_publish_len;
    uint32_t now;
    char logs[4096];
    int  log_lines;
    char out[4096];
} F;

static void log_add(char *dst, size_t cap, const char *line)
{
    size_t n = strlen(dst);
    snprintf(dst + n, cap - n, "%s\n", line);
}

static int f_read(void *ctx, const char *path, char *buf, size_t cap)
{
    (void)ctx;
    F.reads++;
    for (int i = 0; i < F.nfiles; i++) {
        if (strcmp(F.files[i].path, path) == 0) {
            size_t n = strlen(F.files[i].text);
            if (n >= cap) return -E2BIG;
            memcpy(buf, F.files[i].text, n);
            buf[n] = '\0';
            return (int)n;
        }
    }
    return -ENOENT;
}

static int f_start(void *ctx, const char *ssid, const char *psk, int channel, unsigned flags)
{
    (void)ctx;
    F.start_calls++;
    snprintf(F.last_ssid, sizeof(F.last_ssid), "%s", ssid);
    F.last_channel = channel;
    F.last_flags = flags;
    F.last_psk_null = psk == NULL;
    F.psk_ptr = psk;
    int rc = F.start_rc;
    if (F.start_rc_once) {
        rc = F.start_rc_once;
        F.start_rc_once = 0;
    }
    if (rc != 0) return rc;
    F.ap_up = 1;
    F.ap_owner = 100;
    snprintf(F.ap_ip, sizeof(F.ap_ip), "192.168.4.1");
    if (!(flags & DUNEOS_WIFI_AP_LINK_ONLY)) {
        F.statik = 1;
        F.addr = BUILTIN_ADDR;
    }
    return 0;
}

static int f_stop(void *ctx)
{
    (void)ctx;
    F.stop_calls++;
    if (F.ap_up && F.addr == BUILTIN_ADDR) {
        F.statik = 0;
        F.addr = 0;
    }
    F.ap_up = 0;
    return 0;
}

static int f_status(void *ctx, duneos_wifi_ap_status_t *out)
{
    (void)ctx;
    F.status_calls++;
    memset(out, 0, sizeof(*out));
    out->up = (uint8_t)F.ap_up;
    out->owner_pid = F.ap_owner;
    out->stations = (uint8_t)F.ap_stations;
    snprintf(out->ip, sizeof(out->ip), "%s", F.ap_ip);
    return 0;
}

static int f_static(void *ctx, uint32_t *addr)
{
    (void)ctx;
    if (!F.statik) return 0;
    *addr = F.addr;
    return 1;
}

static int f_publish(void *ctx, const char *buf, size_t len)
{
    (void)ctx;
    if (F.publishes == 0) F.first_publish_len = (int)len;
    F.publishes++;
    snprintf(F.state, sizeof(F.state), "%.*s", (int)len, buf);
    return 0;
}

static uint32_t f_now(void *ctx)
{
    (void)ctx;
    return F.now;
}

static void f_log(void *ctx, const char *line)
{
    (void)ctx;
    F.log_lines++;
    log_add(F.logs, sizeof(F.logs), line);
}

static int f_pid(void *ctx)
{
    (void)ctx;
    return 100;
}

static const hostapd_env_t ENV = {
    .read_file = f_read, .ap_start = f_start, .ap_stop = f_stop, .ap_status = f_status,
    .if_static = f_static, .publish = f_publish, .now_ms = f_now, .log = f_log, .getpid = f_pid,
};

static hostapd_t H;

static void reset(void)
{
    memset(&F, 0, sizeof(F));
    F.now = 1000;
}

static void put_file(const char *path, const char *text)
{
    for (int i = 0; i < F.nfiles; i++) {
        if (strcmp(F.files[i].path, path) == 0) {
            F.files[i].text = text;
            return;
        }
    }
    F.files[F.nfiles].path = path;
    F.files[F.nfiles].text = text;
    F.nfiles++;
}

static int has(const char *hay, const char *needle)
{
    return strstr(hay, needle) != NULL;
}

static const char OPEN_CONF[] = "interface=ap0\nssid=duneos-ap-test\nchannel=1\nhw_mode=g\n";

static int parse(const char *text, hostapd_conf_t *c, char *err)
{
    return hostapd_conf_parse(text, c, err, HOSTAPD_ERR_MAX);
}

static void test_ac4_parse_full_file_and_crlf(void)
{
    const char *lf =
        "# a comment\n\ninterface=ap0\nssid=my net\nchannel=6\nhw_mode=g\nwpa=2\n"
        "wpa_passphrase=" SENTINEL "\nwpa_key_mgmt=WPA-PSK\nrsn_pairwise=CCMP\nieee80211w=1\n";
    const char *crlf =
        "# a comment\r\n\r\ninterface=ap0\r\nssid=my net\r\nchannel=6\r\nhw_mode=g\r\nwpa=2\r\n"
        "wpa_passphrase=" SENTINEL "\r\nwpa_key_mgmt=WPA-PSK\r\nrsn_pairwise=CCMP\r\nieee80211w=1\r\n";
    hostapd_conf_t a, b;
    char err[HOSTAPD_ERR_MAX];
    CHECK_INT(parse(lf, &a, err), 0);
    CHECK_INT(parse(crlf, &b, err), 0);
    CHECK_STR(a.ssid, "my net");
    CHECK_INT(a.channel, 6);
    CHECK_INT(a.wpa, 2);
    CHECK(!a.open);
    CHECK_STR(a.psk, SENTINEL);
    CHECK_STR(a.key_mgmt, "WPA-PSK");
    CHECK_STR(a.pairwise, "CCMP");
    CHECK_INT(a.flags, DUNEOS_WIFI_AP_KM_WPA2 | DUNEOS_WIFI_AP_CIPHER_CCMP | DUNEOS_WIFI_AP_PMF_CAPABLE);
    CHECK(hostapd_conf_same(&a, &b));
    CHECK_STR(b.ssid, a.ssid);
    CHECK_STR(b.psk, a.psk);
    CHECK_INT(b.flags, a.flags);
}

static void refused(const char *text, const char *msg)
{
    hostapd_conf_t c;
    char err[HOSTAPD_ERR_MAX];
    CHECK_INT(parse(text, &c, err), -EINVAL);
    CHECK_STR(err, msg);
}

static void test_ac4_refusals(void)
{
    refused("ssid=x\ndriver=nl80211\n", "hostapd: unsupported key 'driver' (line 2)");
    refused("ssid=x\nctrl_interface=/var/run/hostapd\n", "hostapd: unsupported key 'ctrl_interface' (line 2)");
    refused("ssid=x\nwpa_psk=0123456789abcdef\n", "hostapd: unsupported key 'wpa_psk' (line 2)");
    refused("ssid=x\nsae_password=abcdefgh\n", "hostapd: unsupported key 'sae_password' (line 2)");
    refused("ssid=x\nwep_key0=abcde\n", "hostapd: unsupported key 'wep_key0' (line 2)");
    refused("ssid=x\nignore_broadcast_ssid=1\n", "hostapd: unsupported key 'ignore_broadcast_ssid' (line 2)");
    refused("ssid=x\nchannel=0\n", "hostapd: invalid value for 'channel' (line 2)");
    refused("ssid=x\nchannel=14\n", "hostapd: invalid value for 'channel' (line 2)");
    refused("ssid=x\nhw_mode=a\n", "hostapd: invalid value for 'hw_mode' (line 2)");
    refused("ssid=x\ninterface=wlan0\n",
            "hostapd: invalid value for 'interface' (line 2): the AP interface is ap0");
    refused("ssid=x\nwpa=2\nwpa_passphrase=12345678\nwpa_key_mgmt=WPA-EAP\n",
            "hostapd: invalid value for 'wpa_key_mgmt' (line 4)");
    refused("ssid=x\nwpa=2\nwpa_passphrase=12345678\nwpa_key_mgmt=WPA-PSK-SHA256\n",
            "hostapd: invalid value for 'wpa_key_mgmt' (line 4)");
    refused("ssid=x\nwpa=2\nwpa_passphrase=12345678\nwpa_key_mgmt=FT-PSK\n",
            "hostapd: invalid value for 'wpa_key_mgmt' (line 4)");
    refused("ssid=x\nwpa=2\nwpa_passphrase=12345678\nwpa_key_mgmt=SAE-EXT-KEY\n",
            "hostapd: invalid value for 'wpa_key_mgmt' (line 4)");
    refused("ssid=x\nwpa=2\nwpa_passphrase=12345678\nrsn_pairwise=CCMP-256\n",
            "hostapd: invalid value for 'rsn_pairwise' (line 4)");
    refused("ssid=x\nwpa=2\nwpa_passphrase=12345678\nieee80211w=0\n",
            "hostapd: invalid value for 'ieee80211w' (line 4)");
    refused("ssid=x\nwpa=2\nwpa_passphrase=1234567\n", "hostapd: invalid value for 'wpa_passphrase' (line 3)");
    refused("ssid=x\nwpa=2\nwpa_passphrase=0123456789012345678901234567890123456789012345678901234567890123\n",
            "hostapd: invalid value for 'wpa_passphrase' (line 3)");
    refused("ssid=x\nwpa=2\n", "hostapd: invalid value for 'wpa_passphrase' (line 0)");
    refused("channel=1\n", "hostapd: invalid value for 'ssid' (line 0)");
    refused("ssid=012345678901234567890123456789012\n", "hostapd: invalid value for 'ssid' (line 1)");
    refused("ssid=x\nwpa=4\n", "hostapd: invalid value for 'wpa' (line 2)");
    refused("ssid=x\nnot a line\n", "hostapd: invalid line (line 2)");
}

static void test_ac4_a_refused_file_does_not_start(void)
{
    reset();
    put_file(HOSTAPD_DATA_CONF, "ssid=x\ndriver=nl80211\n");
    hostapd_init(&H, &ENV, NULL);
    CHECK_INT(F.start_calls, 0);
    CHECK(has(F.state, "state=DISABLED\n"));
    CHECK(has(F.state, "error=EINVAL\n"));
    CHECK(has(F.state, "detail=hostapd: unsupported key 'driver' (line 2)\n"));
}

static void test_oversized_file_is_refused_by_name(void)
{
    static char big[HOSTAPD_TEXT_MAX + 64];
    memset(big, 'a', sizeof(big) - 1);
    memcpy(big, "ssid=", 5);
    reset();
    put_file(HOSTAPD_DATA_CONF, big);
    hostapd_init(&H, &ENV, NULL);
    CHECK_INT(F.start_calls, 0);
    CHECK(has(F.state, "error=E2BIG\n"));
    CHECK(has(F.state, "detail=hostapd: /data/hostapd/hostapd.conf is larger than 1536 bytes\n"));
}

static unsigned flags_of(const char *conf, int *rc)
{
    hostapd_conf_t c;
    char err[HOSTAPD_ERR_MAX];
    *rc = parse(conf, &c, err);
    return c.flags;
}

static void test_ac5_security_semantics(void)
{
    int rc;
    unsigned f;
    const char *pw = "wpa_passphrase=12345678\n";
    char text[256];

    snprintf(text, sizeof(text), "ssid=x\nwpa=1\n%s", pw);
    f = flags_of(text, &rc);
    CHECK_INT(rc, 0);
    CHECK_INT(f, DUNEOS_WIFI_AP_KM_WPA | DUNEOS_WIFI_AP_CIPHER_TKIP);

    snprintf(text, sizeof(text), "ssid=x\nwpa=2\n%srsn_pairwise=CCMP\n", pw);
    f = flags_of(text, &rc);
    CHECK_INT(f, DUNEOS_WIFI_AP_KM_WPA2 | DUNEOS_WIFI_AP_CIPHER_CCMP);

    snprintf(text, sizeof(text), "ssid=x\nwpa=2\n%s", pw);
    f = flags_of(text, &rc);
    CHECK_INT(f, DUNEOS_WIFI_AP_KM_WPA2 | DUNEOS_WIFI_AP_CIPHER_TKIP);

    snprintf(text, sizeof(text), "ssid=x\nwpa=3\n%swpa_pairwise=TKIP CCMP\n", pw);
    f = flags_of(text, &rc);
    CHECK_INT(rc, 0);
    CHECK_INT(f, DUNEOS_WIFI_AP_KM_WPA_WPA2 | DUNEOS_WIFI_AP_CIPHER_TKIP_CCMP);

    snprintf(text, sizeof(text), "ssid=x\nwpa=3\n%swpa_pairwise=TKIP\nrsn_pairwise=CCMP\n", pw);
    refused(text, "hostapd: invalid value for 'rsn_pairwise' (line 5)");

    snprintf(text, sizeof(text), "ssid=x\nwpa=2\n%swpa_key_mgmt=SAE\nrsn_pairwise=CCMP\n", pw);
    f = flags_of(text, &rc);
    CHECK_INT(rc, 0);
    CHECK_INT(f, DUNEOS_WIFI_AP_KM_SAE | DUNEOS_WIFI_AP_CIPHER_CCMP | DUNEOS_WIFI_AP_PMF_REQUIRED);

    snprintf(text, sizeof(text), "ssid=x\nwpa=2\n%swpa_key_mgmt=SAE\nrsn_pairwise=CCMP\nieee80211w=1\n", pw);
    refused(text, "hostapd: invalid value for 'ieee80211w' (line 6)");

    snprintf(text, sizeof(text), "ssid=x\nwpa=2\n%swpa_key_mgmt=SAE\nrsn_pairwise=TKIP\n", pw);
    refused(text, "hostapd: invalid value for 'rsn_pairwise' (line 5)");

    snprintf(text, sizeof(text), "ssid=x\nwpa=2\n%swpa_key_mgmt=WPA-PSK SAE\nrsn_pairwise=CCMP\n", pw);
    f = flags_of(text, &rc);
    CHECK_INT(rc, 0);
    CHECK_INT(f, DUNEOS_WIFI_AP_KM_WPA2_SAE | DUNEOS_WIFI_AP_CIPHER_CCMP | DUNEOS_WIFI_AP_PMF_CAPABLE);

    snprintf(text, sizeof(text), "ssid=x\nwpa=1\n%swpa_key_mgmt=SAE\n", pw);
    refused(text, "hostapd: invalid value for 'wpa_key_mgmt' (line 4)");

    snprintf(text, sizeof(text), "ssid=x\nwpa=2\n%srsn_pairwise=GCMP-256\n", pw);
    f = flags_of(text, &rc);
    CHECK_INT(f, DUNEOS_WIFI_AP_KM_WPA2 | DUNEOS_WIFI_AP_CIPHER_GCMP256);
}

static void test_ac5_open_when_wpa_absent(void)
{
    reset();
    put_file(HOSTAPD_DATA_CONF, "ssid=duneos-ap-test\nwpa_passphrase=" SENTINEL "\n");
    hostapd_init(&H, &ENV, NULL);
    CHECK_INT(F.start_calls, 1);
    CHECK_INT(F.last_flags & DUNEOS_WIFI_AP_OPEN, DUNEOS_WIFI_AP_OPEN);
    CHECK(F.last_psk_null);
    CHECK(has(F.state, "state=ENABLED\n"));
    CHECK(has(F.state, "key_mgmt=NONE\n"));
}

static void test_ac5_enotsup_is_named(void)
{
    reset();
    F.start_rc = -ENOTSUP;
    put_file(HOSTAPD_DATA_CONF,
             "ssid=x\nwpa=2\nwpa_passphrase=12345678\nrsn_pairwise=GCMP\n");
    hostapd_init(&H, &ENV, NULL);
    CHECK(has(F.state, "state=DISABLED\n"));
    CHECK(has(F.state, "error=ENOTSUP\n"));
    CHECK(has(F.state, "'rsn_pairwise'"));
    CHECK_INT(F.start_calls, 1);

    reset();
    F.start_rc = -ENOTSUP;
    put_file(HOSTAPD_DATA_CONF, "ssid=x\nwpa=2\nwpa_passphrase=12345678\nwpa_key_mgmt=SAE\nrsn_pairwise=CCMP\n");
    hostapd_init(&H, &ENV, NULL);
    CHECK(has(F.state, "error=ENOTSUP\n"));
    CHECK(has(F.state, "'wpa_key_mgmt'"));
}

static void test_ac6_precedence(void)
{
    reset();
    put_file(HOSTAPD_ETC_CONF, "ssid=from-etc\n");
    put_file(HOSTAPD_DATA_CONF, "ssid=from-data\n");
    put_file("/tmp/x.conf", "ssid=from-arg\n");

    hostapd_init(&H, &ENV, NULL);
    CHECK_STR(F.last_ssid, "from-data");

    reset();
    put_file(HOSTAPD_ETC_CONF, "ssid=from-etc\n");
    put_file(HOSTAPD_DATA_CONF, "ssid=from-data\n");
    put_file("/tmp/x.conf", "ssid=from-arg\n");
    hostapd_init(&H, &ENV, "/tmp/x.conf");
    CHECK_STR(F.last_ssid, "from-arg");

    reset();
    put_file(HOSTAPD_ETC_CONF, "ssid=from-etc\n");
    hostapd_init(&H, &ENV, NULL);
    CHECK_STR(F.last_ssid, "from-etc");

    reset();
    put_file(HOSTAPD_ETC_CONF, "ssid=from-etc\n");
    put_file(HOSTAPD_DATA_CONF, "ssid=x\ndriver=nl80211\n");
    hostapd_init(&H, &ENV, NULL);
    CHECK_INT(F.start_calls, 0);

    reset();
    hostapd_init(&H, &ENV, NULL);
    CHECK_INT(F.start_calls, 0);
    CHECK(has(F.state, "state=DISABLED\nerror=ENOENT\n"));
}

static void test_ac7_verbs(void)
{
    reset();
    put_file(HOSTAPD_DATA_CONF, OPEN_CONF);
    hostapd_init(&H, &ENV, NULL);
    CHECK_INT(F.start_calls, 1);
    CHECK(has(F.state, "state=ENABLED\n"));

    hostapd_verb(&H, "ENABLE");
    CHECK_INT(F.start_calls, 1);

    hostapd_verb(&H, "RELOAD");
    CHECK_INT(F.start_calls, 1);
    CHECK_INT(F.stop_calls, 0);

    put_file(HOSTAPD_DATA_CONF, "interface=ap0\nssid=renamed\nchannel=1\n");
    hostapd_verb(&H, "RELOAD");
    CHECK_INT(F.stop_calls, 1);
    CHECK_INT(F.start_calls, 2);
    CHECK_STR(F.last_ssid, "renamed");
    CHECK(has(F.state, "ssid=renamed\n"));

    put_file(HOSTAPD_DATA_CONF, "interface=ap0\nssid=renamed\ndriver=nl80211\n");
    hostapd_verb(&H, "RELOAD");
    CHECK_INT(F.stop_calls, 1);
    CHECK_INT(F.start_calls, 2);
    CHECK(has(F.state, "state=ENABLED\n"));
    CHECK(has(F.state, "error=EINVAL\n"));
    CHECK(has(F.state, "'driver'"));

    put_file(HOSTAPD_DATA_CONF, "interface=ap0\nssid=renamed\n");
    hostapd_verb(&H, "RELOAD");
    CHECK(has(F.state, "error=none\n"));

    int status_before = F.status_calls;
    int starts = F.start_calls, stops = F.stop_calls;
    hostapd_verb(&H, "STATUS");
    CHECK_INT(F.status_calls, status_before);
    CHECK_INT(F.start_calls, starts);
    CHECK_INT(F.stop_calls, stops);

    hostapd_verb(&H, "DISABLE");
    CHECK_INT(F.stop_calls, stops + 1);
    CHECK(has(F.state, "state=DISABLED\n"));
    hostapd_verb(&H, "DISABLE");
    CHECK_INT(F.stop_calls, stops + 1);

    hostapd_verb(&H, "ENABLE");
    CHECK_INT(F.start_calls, starts + 1);
    CHECK(has(F.state, "state=ENABLED\n"));
}

static void test_ac7_every_verb_changes_seq(void)
{
    reset();
    put_file(HOSTAPD_DATA_CONF, OPEN_CONF);
    hostapd_init(&H, &ENV, NULL);
    char a[16], b[16];
    CHECK_INT(hostapd_state_get(F.state, "seq", a, sizeof(a)), 0);
    hostapd_verb(&H, "STATUS");
    CHECK_INT(hostapd_state_get(F.state, "seq", b, sizeof(b)), 0);
    CHECK(strcmp(a, b) != 0);
}

static void test_ac8_retry_schedule_and_ebusy(void)
{
    reset();
    F.start_rc = -ENOMEM;
    put_file(HOSTAPD_DATA_CONF, OPEN_CONF);
    hostapd_init(&H, &ENV, NULL);
    CHECK_INT(F.start_calls, 1);
    CHECK(has(F.state, "error=ENOMEM\n"));

    static const unsigned gaps[] = { 5, 10, 20, 40, 60, 60 };
    for (unsigned i = 0; i < sizeof(gaps) / sizeof(gaps[0]); i++) {
        int calls = F.start_calls;
        F.now += gaps[i] * 1000 - 1;
        hostapd_tick(&H);
        CHECK_INT(F.start_calls, calls);
        F.now += 1;
        hostapd_tick(&H);
        CHECK_INT(F.start_calls, calls + 1);
    }

    F.start_rc = 0;
    F.now += 60000;
    hostapd_tick(&H);
    CHECK(has(F.state, "state=ENABLED\nerror=none\n"));

    reset();
    F.start_rc = -EIO;
    put_file(HOSTAPD_DATA_CONF, OPEN_CONF);
    hostapd_init(&H, &ENV, NULL);
    F.now += 5000;
    hostapd_tick(&H);
    CHECK_INT(F.start_calls, 2);

    reset();
    F.start_rc = -EBUSY;
    F.ap_up = 1;
    F.ap_owner = 77;
    put_file(HOSTAPD_DATA_CONF, OPEN_CONF);
    hostapd_init(&H, &ENV, NULL);
    CHECK(has(F.state, "error=EBUSY\n"));
    CHECK(has(F.state, "owner=77\n"));
    CHECK(has(F.state, "state=DISABLED\n"));
    for (int i = 0; i < 20; i++) {
        F.now += 30000;
        hostapd_tick(&H);
    }
    CHECK_INT(F.start_calls, 1);
    hostapd_verb(&H, "ENABLE");
    CHECK_INT(F.start_calls, 2);

    reset();
    F.start_rc = -EINVAL;
    put_file(HOSTAPD_DATA_CONF, OPEN_CONF);
    hostapd_init(&H, &ENV, NULL);
    F.now += 600000;
    hostapd_tick(&H);
    CHECK_INT(F.start_calls, 1);
}

static void test_a_start_that_keeps_failing_logs_a_bounded_number_of_lines(void)
{
    reset();
    F.start_rc = -ENOMEM;
    put_file(HOSTAPD_DATA_CONF, OPEN_CONF);
    hostapd_init(&H, &ENV, NULL);
    for (int i = 0; i < 1000; i++) {
        F.now += 60000;
        hostapd_tick(&H);
    }
    CHECK(F.start_calls > 900);
    CHECK_INT(F.log_lines, LOG_REPEAT_LIMIT);

    F.start_rc = 0;
    F.now += 60000;
    hostapd_tick(&H);
    CHECK(has(F.state, "state=ENABLED\nerror=none\n"));

    hostapd_verb(&H, "DISABLE");
    F.start_rc = -EIO;
    hostapd_verb(&H, "ENABLE");
    CHECK_INT(F.log_lines, LOG_REPEAT_LIMIT + 1);
}

static void test_ac9_addressing(void)
{
    reset();
    put_file(HOSTAPD_DATA_CONF, OPEN_CONF);
    hostapd_init(&H, &ENV, NULL);
    CHECK_INT(F.last_flags & DUNEOS_WIFI_AP_LINK_ONLY, 0);

    reset();
    F.statik = 1;
    F.addr = IFUPDOWN_ADDR;
    put_file(HOSTAPD_DATA_CONF, OPEN_CONF);
    hostapd_init(&H, &ENV, NULL);
    CHECK_INT(F.last_flags & DUNEOS_WIFI_AP_LINK_ONLY, DUNEOS_WIFI_AP_LINK_ONLY);
    CHECK_INT(F.start_calls, 1);
    F.now += 5000;
    hostapd_tick(&H);
    CHECK_INT(F.start_calls, 1);

    reset();
    put_file(HOSTAPD_DATA_CONF, OPEN_CONF);
    hostapd_init(&H, &ENV, NULL);
    CHECK_INT(F.addr, BUILTIN_ADDR);
    F.now += 3000;
    hostapd_tick(&H);
    CHECK_INT(F.start_calls, 1);
    CHECK_INT(F.stop_calls, 0);

    F.addr = IFUPDOWN_ADDR;
    F.now += 1000;
    hostapd_tick(&H);
    CHECK_INT(F.stop_calls, 1);
    CHECK_INT(F.start_calls, 2);
    CHECK_INT(F.last_flags & DUNEOS_WIFI_AP_LINK_ONLY, DUNEOS_WIFI_AP_LINK_ONLY);
    CHECK(has(F.state, "state=ENABLED\n"));

    F.now += 5000;
    hostapd_tick(&H);
    CHECK_INT(F.start_calls, 2);
}

static int cli_read(void *ctx, char *buf, size_t cap)
{
    (void)ctx;
    size_t n = strlen(F.state);
    if (n >= cap) n = cap - 1;
    memcpy(buf, F.state, n);
    return (int)n;
}

static int cli_send(void *ctx, const char *verb)
{
    (void)ctx;
    hostapd_verb(&H, verb);
    return 0;
}

static int cli_clients(void *ctx, duneos_wifi_ap_client_t *out, int max)
{
    (void)ctx; (void)out; (void)max;
    return 0;
}

static uint32_t cli_now(void *ctx)
{
    (void)ctx;
    return F.now;
}

static void cli_sleep(void *ctx, unsigned ms)
{
    (void)ctx;
    F.now += ms;
}

static void cli_out(void *ctx, const char *line)
{
    (void)ctx;
    log_add(F.out, sizeof(F.out), line);
}

static int cli_running(void *ctx)
{
    (void)ctx;
    return 1;
}

static void cli(const char *cmd)
{
    static const hcli_env_t env = {
        .running = cli_running, .err = cli_out,
        .read_state = cli_read, .send_verb = cli_send, .clients = cli_clients,
        .now_ms = cli_now, .sleep_ms = cli_sleep, .out = cli_out,
    };
    char *argv[2] = { (char *)"hostapd_cli", (char *)cmd };
    hcli_run(&env, 2, argv);
}

static void test_ac10_the_passphrase_stays_out(void)
{
    reset();
    put_file(HOSTAPD_DATA_CONF,
             "ssid=secret-net\nwpa=2\nwpa_passphrase=" SENTINEL "\nrsn_pairwise=CCMP\n");
    hostapd_init(&H, &ENV, NULL);
    CHECK_INT(F.start_calls, 1);
    CHECK(F.psk_ptr != NULL);
    CHECK_INT(F.psk_ptr == H.work.psk, 1);
    for (size_t i = 0; i < sizeof(H.work.psk); i++) CHECK_INT(H.work.psk[i], 0);
    for (size_t i = 0; i < sizeof(H.cfg.psk); i++) CHECK_INT(H.cfg.psk[i], 0);
    for (size_t i = 0; i < sizeof(H.text); i++) CHECK_INT(H.text[i], 0);

    hostapd_verb(&H, "STATUS");
    put_file(HOSTAPD_DATA_CONF,
             "ssid=secret-net2\nwpa=2\nwpa_passphrase=" SENTINEL "\nrsn_pairwise=CCMP\n");
    hostapd_verb(&H, "RELOAD");
    CHECK_INT(F.start_calls, 2);
    put_file(HOSTAPD_DATA_CONF,
             "ssid=secret-net2\nwpa=2\nwpa_passphrase=" SENTINEL "\nrsn_pairwise=CCMP\ndriver=x\n");
    hostapd_verb(&H, "RELOAD");
    for (size_t i = 0; i < sizeof(H.text); i++) CHECK_INT(H.text[i], 0);
    for (size_t i = 0; i < sizeof(H.work.psk); i++) CHECK_INT(H.work.psk[i], 0);
    cli("status");
    hostapd_verb(&H, "DISABLE");
    cli("status");

    CHECK(!has(F.logs, SENTINEL));
    CHECK(!has(F.state, SENTINEL));
    CHECK(!has(F.out, SENTINEL));
    CHECK(has(F.out, "state=ENABLED"));
    CHECK(has(F.out, "ssid=secret-net2"));
}

static void test_ac10_a_changed_passphrase_restarts(void)
{
    reset();
    put_file(HOSTAPD_DATA_CONF, "ssid=n\nwpa=2\nwpa_passphrase=aaaaaaaa\nrsn_pairwise=CCMP\n");
    hostapd_init(&H, &ENV, NULL);
    put_file(HOSTAPD_DATA_CONF, "ssid=n\nwpa=2\nwpa_passphrase=bbbbbbbb\nrsn_pairwise=CCMP\n");
    hostapd_verb(&H, "RELOAD");
    CHECK_INT(F.stop_calls, 1);
    CHECK_INT(F.start_calls, 2);
}

static void test_state_is_published_in_place(void)
{
    reset();
    put_file(HOSTAPD_DATA_CONF, OPEN_CONF);
    hostapd_init(&H, &ENV, NULL);
    hostapd_verb(&H, "STATUS");
    CHECK(F.publishes >= 2);
    CHECK(strlen(F.state) <= (size_t)(F.first_publish_len + 8));
}

int main(void)
{
    test_ac4_parse_full_file_and_crlf();
    test_ac4_refusals();
    test_ac4_a_refused_file_does_not_start();
    test_oversized_file_is_refused_by_name();
    test_ac5_security_semantics();
    test_ac5_open_when_wpa_absent();
    test_ac5_enotsup_is_named();
    test_ac6_precedence();
    test_ac7_verbs();
    test_ac7_every_verb_changes_seq();
    test_ac8_retry_schedule_and_ebusy();
    test_a_start_that_keeps_failing_logs_a_bounded_number_of_lines();
    test_ac9_addressing();
    test_ac10_the_passphrase_stays_out();
    test_ac10_a_changed_passphrase_restarts();
    test_state_is_published_in_place();
    return t_report("test_hostapd");
}
