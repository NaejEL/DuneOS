/*
 * ifupdown (sdk/net/ifupdown.c): the interfaces file parser, the apply step and the
 * ifup/ifdown command, over a fake file system, a fake interface registry and a fake
 * ioctl layer that records every call.
 */

#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/ifupdown.h"
#include "tassert.h"

#define IP4(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)

typedef struct {
    const char *path;
    const char *text;
} file_t;

static struct {
    file_t      files[4];
    int         nfiles;
    const char *registry[8];
    int         nreg;
    char        calls[2048];
    char        said[2048];
    char        printed[2048];
    char        state[512];
    int         fail_on;   /* the -errno the next set_addr returns */
    const char *fail_if;   /* when set, fail_on applies to that interface only */
    bool        srv_on[8]; /* the kernel DHCP server per registry slot: set_addr is -EBUSY while on */
} w;

static void reset(void)
{
    memset(&w, 0, sizeof(w));
}

static void add_file(const char *path, const char *text)
{
    w.files[w.nfiles++] = (file_t){ path, text };
}

static void add_if(const char *name)
{
    w.registry[w.nreg++] = name;
}

static void call(const char *fmt, ...)
{
    char one[96];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(one, sizeof(one), fmt, ap);
    va_end(ap);
    strcat(w.calls, one);
    strcat(w.calls, ";");
}

static int f_read(void *ctx, const char *path, char *buf, size_t cap)
{
    (void)ctx;
    for (int i = 0; i < w.nfiles; i++) {
        if (strcmp(w.files[i].path, path) != 0) continue;
        size_t n = strlen(w.files[i].text);
        if (n >= cap) n = cap - 1;
        memcpy(buf, w.files[i].text, n);
        return (int)n;
    }
    return -ENOENT;
}

static void f_say(void *ctx, const char *text)
{
    (void)ctx;
    strcat(w.said, text);
    strcat(w.said, "\n");
}

static void f_out(void *ctx, const char *text)
{
    (void)ctx;
    strcat(w.printed, text);
    strcat(w.printed, "\n");
}

static int o_exists(void *ctx, const char *name)
{
    (void)ctx;
    for (int i = 0; i < w.nreg; i++) if (strcmp(w.registry[i], name) == 0) return 1;
    return 0;
}
static int o_flags(void *ctx, const char *n, bool up) { (void)ctx; call("flags %s %s", n, up ? "up" : "down"); return 0; }
static int o_addr(void *ctx, const char *n, uint32_t a)
{
    (void)ctx;
    call("addr %s %u.%u.%u.%u", n, a & 255, (a >> 8) & 255, (a >> 16) & 255, a >> 24);
    for (int i = 0; i < w.nreg; i++) if (strcmp(w.registry[i], n) == 0 && w.srv_on[i]) return -EBUSY;
    if (w.fail_if && strcmp(w.fail_if, n) != 0) return 0;
    return w.fail_on;
}
static int o_mask(void *ctx, const char *n, uint32_t m)
{
    (void)ctx;
    call("mask %s %u.%u.%u.%u", n, m & 255, (m >> 8) & 255, (m >> 16) & 255, m >> 24);
    return 0;
}
static int o_dhcp(void *ctx, const char *n) { (void)ctx; call("method %s dhcp", n); return 0; }
static int o_static(void *ctx, const char *n) { (void)ctx; call("method %s static", n); return 0; }
static int o_metric(void *ctx, const char *n, uint32_t m) { (void)ctx; call("metric %s %u", n, (unsigned)m); return 0; }
static int o_gw(void *ctx, const char *n, uint32_t g)
{
    (void)ctx;
    call("route %s %u.%u.%u.%u", n, g & 255, (g >> 8) & 255, (g >> 16) & 255, g >> 24);
    return 0;
}
static int o_dhcpstop(void *ctx, const char *n)
{
    (void)ctx;
    call("dhcpstop %s", n);
    for (int i = 0; i < w.nreg; i++) if (strcmp(w.registry[i], n) == 0) w.srv_on[i] = false;
    return 0;
}
static int o_sread(void *ctx, char *buf, size_t cap)
{
    (void)ctx;
    size_t n = strlen(w.state);
    if (n >= cap) n = cap - 1;
    memcpy(buf, w.state, n);
    return (int)n;
}
static int o_swrite(void *ctx, const char *buf, size_t len)
{
    (void)ctx;
    memcpy(w.state, buf, len);
    w.state[len] = '\0';
    return 0;
}

static const ifu_io_t IO = { .read = f_read, .say = f_say, .prog = "ifup" };
static const ifu_ops_t OPS = {
    .exists = o_exists, .set_flags = o_flags, .set_addr = o_addr, .set_netmask = o_mask,
    .set_method_dhcp = o_dhcp, .set_method_static = o_static, .set_metric = o_metric,
    .add_gateway = o_gw, .dhcp_stop = o_dhcpstop, .state_read = o_sread, .state_write = o_swrite,
    .say = f_say, .out = f_out,
};

#define GOOD_FILE \
    "# the board\n" \
    "auto lo\n" \
    "iface lo inet loopback\n" \
    "\n" \
    "allow-hotplug wlan0\n" \
    "iface wlan0 inet dhcp\n" \
    "    metric 600\n" \
    "\n" \
    "allow-hotplug ap0\n" \
    "iface ap0 inet static\n" \
    "    address 192.168.5.1/24\n" \
    "\n" \
    "auto eth0\n" \
    "iface eth0 inet static\n" \
    "    address 10.0.0.2\n" \
    "    netmask 255.255.255.0\n" \
    "    gateway 10.0.0.1\n" \
    "    metric 100\n" \
    "source /data/network/extra\n"

static void test_parse_good(void)
{
    reset();
    add_file("/data/network/extra", "auto usb0\niface usb0 inet manual\n");
    ifu_config_t cfg;
    int refused = ifu_parse(GOOD_FILE, &cfg, &IO);
    CHECK_INT(refused, 0);
    CHECK_INT(cfg.count, 5);

    const ifu_iface_t *lo = ifu_find(&cfg, "lo");
    CHECK(lo && lo->method == IFU_LOOPBACK && lo->autoup);
    const ifu_iface_t *wl = ifu_find(&cfg, "wlan0");
    CHECK(wl && wl->method == IFU_DHCP && wl->hotplug && !wl->autoup);
    CHECK(wl && wl->has_metric && wl->metric == 600);
    const ifu_iface_t *ap = ifu_find(&cfg, "ap0");
    CHECK(ap && ap->method == IFU_STATIC && ap->hotplug && ap->has_addr);
    CHECK(ap && ap->addr == IP4(192, 168, 5, 1) && ap->mask == IP4(255, 255, 255, 0));
    const ifu_iface_t *eth = ifu_find(&cfg, "eth0");
    CHECK(eth && eth->autoup && eth->addr == IP4(10, 0, 0, 2) && eth->mask == IP4(255, 255, 255, 0));
    CHECK(eth && eth->has_gw && eth->gw == IP4(10, 0, 0, 1) && eth->metric == 100);
    const ifu_iface_t *usb = ifu_find(&cfg, "usb0");
    CHECK(usb && usb->method == IFU_MANUAL && usb->autoup);
    CHECK_STR(w.said, "");
}

static void test_parse_refusals(void)
{
    static const struct {
        const char *text;
        const char *msg;
        int         count_left;   /* stanzas that still parse */
    } cases[] = {
        { "iface a0 inet static\n address 1.2.3.4/24\n up ip link\n"
          "iface b0 inet dhcp\n", "ifup: unsupported option 'up' (line 3)", 1 },
        { "iface a0 inet6 static\n address ::1\niface b0 inet dhcp\n", "ifup: unsupported option 'inet6' (line 1)", 1 },
        { "iface a0 inet dhcp\n wpa-ssid x\niface b0 inet dhcp\n", "ifup: unsupported option 'wpa-ssid' (line 2)", 1 },
        { "iface a0 inet dhcp\n dns-nameservers 1.1.1.1\niface b0 inet dhcp\n",
          "ifup: unsupported option 'dns-nameservers' (line 2)", 1 },
        { "iface a0 inet static\n address 10.0.0.1/24\n netmask 255.255.0.0\niface b0 inet dhcp\n",
          "ifup: invalid value for 'netmask' (line 3)", 1 },
        { "iface a0 inet dhcp\n pre-up x\niface b0 inet dhcp\n", "ifup: unsupported option 'pre-up' (line 2)", 1 },
        { "iface a0 inet ppp\niface b0 inet dhcp\n", "ifup: unsupported option 'ppp' (line 1)", 1 },
        { "mapping eth0\n script x\niface b0 inet dhcp\n", "ifup: unsupported option 'mapping' (line 1)", 1 },
        { "source /data/network/*\niface b0 inet dhcp\n", "ifup: unsupported option 'source' (line 1)", 1 },
        { "iface a0 inet static\n address 300.1.1.1\niface b0 inet dhcp\n",
          "ifup: invalid value for 'address' (line 2)", 1 },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        reset();
        ifu_config_t cfg;
        int refused = ifu_parse(cases[i].text, &cfg, &IO);
        CHECK_INT(refused, 1);
        CHECK(strstr(w.said, cases[i].msg) != NULL);
        if (!strstr(w.said, cases[i].msg)) fprintf(stderr, "    case %zu said: %s", i, w.said);
        CHECK_INT(cfg.count, cases[i].count_left);
        CHECK(ifu_find(&cfg, "b0") != NULL);
        CHECK(ifu_find(&cfg, "a0") == NULL);
    }
}

static void test_nested_source_refused(void)
{
    reset();
    add_file("/one", "iface a0 inet dhcp\nsource /two\n");
    ifu_config_t cfg;
    int refused = ifu_parse("source /one\niface b0 inet dhcp\n", &cfg, &IO);
    CHECK_INT(refused, 1);
    CHECK(strstr(w.said, "unsupported option 'source' (line 2)") != NULL);
    CHECK(ifu_find(&cfg, "a0") != NULL);
    CHECK(ifu_find(&cfg, "b0") != NULL);
}

static ifu_opts_t opts(bool dry, bool verbose, bool force)
{
    return (ifu_opts_t){ .dry = dry, .verbose = verbose, .force = force, .prog = "ifup" };
}

static void test_apply(void)
{
    reset();
    add_file(IFU_ETC_PATH, GOOD_FILE);
    add_file("/data/network/extra", "");
    add_if("ap0"); add_if("eth0"); add_if("wlan0");
    ifu_config_t cfg;
    CHECK_INT(ifu_load(NULL, &cfg, &IO, NULL), 0);

    ifu_opts_t o = opts(false, false, false);
    CHECK_INT(ifu_up(ifu_find(&cfg, "ap0"), &OPS, &o), 0);
    CHECK(strstr(w.calls, "addr ap0 192.168.5.1;mask ap0 255.255.255.0;method ap0 static;") != NULL);
    CHECK(strstr(w.calls, "route") == NULL);
    CHECK_STR(w.state, "ap0=ap0\n");

    w.calls[0] = '\0';
    CHECK_INT(ifu_up(ifu_find(&cfg, "ap0"), &OPS, &o), 0);
    CHECK_STR(w.calls, "");
    CHECK(strstr(w.said, "ifup: interface ap0 already configured") != NULL);

    o = opts(false, false, true);
    CHECK_INT(ifu_up(ifu_find(&cfg, "ap0"), &OPS, &o), 0);
    CHECK(strstr(w.calls, "dhcpstop ap0;") != NULL);
    CHECK(strstr(w.calls, "addr ap0 192.168.5.1") != NULL);

    w.calls[0] = '\0';
    o = opts(false, false, false);
    CHECK_INT(ifu_up(ifu_find(&cfg, "eth0"), &OPS, &o), 0);
    CHECK(strstr(w.calls, "addr eth0 10.0.0.2;mask eth0 255.255.255.0;method eth0 static;metric eth0 100;route eth0 10.0.0.1;") != NULL);

    w.calls[0] = '\0';
    CHECK_INT(ifu_up(ifu_find(&cfg, "wlan0"), &OPS, &o), 0);
    CHECK(strstr(w.calls, "method wlan0 dhcp;metric wlan0 600;") != NULL);
    CHECK(strstr(w.calls, "addr") == NULL);
    CHECK(strstr(w.state, "wlan0=wlan0\n") != NULL);

    w.calls[0] = '\0';
    CHECK_INT(ifu_down(ifu_find(&cfg, "wlan0"), &OPS, &o), 0);
    CHECK(strstr(w.calls, "flags wlan0 down;") != NULL);
    CHECK(strstr(w.state, "wlan0") == NULL);
    CHECK(strstr(w.state, "eth0=eth0\n") != NULL);
}

static void test_apply_missing_and_eperm(void)
{
    reset();
    add_file(IFU_ETC_PATH, GOOD_FILE);
    add_file("/data/network/extra", "");
    add_if("ap0");
    ifu_config_t cfg;
    ifu_load(NULL, &cfg, &IO, NULL);

    ifu_opts_t o = opts(false, false, false);
    CHECK_INT(ifu_up(ifu_find(&cfg, "eth0"), &OPS, &o), 1);
    CHECK(strstr(w.said, "ifup: interface eth0 not found") != NULL);
    CHECK_STR(w.calls, "");

    w.fail_on = -EPERM;
    CHECK_INT(ifu_up(ifu_find(&cfg, "ap0"), &OPS, &o), 1);
    CHECK(strstr(w.said, "ifup: ap0: set address failed: Operation not permitted") != NULL);
    CHECK(strstr(w.state, "ap0") == NULL);
}

static void test_builtin_server_then_ifup(void)
{
    reset();
    add_file(IFU_ETC_PATH, GOOD_FILE);
    add_file("/data/network/extra", "");
    add_if("ap0");
    w.srv_on[0] = true;
    ifu_opts_t o = opts(false, false, false);
    ifu_config_t cfg;
    ifu_load(NULL, &cfg, &IO, NULL);
    CHECK_INT(ifu_up(ifu_find(&cfg, "ap0"), &OPS, &o), 0);
    CHECK(strstr(w.calls, "dhcpstop ap0;addr ap0 192.168.5.1;") != NULL);
    CHECK_STR(w.state, "ap0=ap0\n");
}

static void test_eperm_per_interface_in_cli(void)
{
    reset();
    add_file(IFU_ETC_PATH, "auto ap0\niface ap0 inet static\n  address 192.168.5.1\n  netmask 255.255.255.0\n"
                           "auto eth0\niface eth0 inet static\n  address 10.0.0.2\n  netmask 255.255.255.0\n"
                           "auto eth1\niface eth1 inet static\n  address 10.0.1.2\n  netmask 255.255.255.0\n");
    add_if("ap0"); add_if("eth0"); add_if("eth1");
    w.fail_on = -EPERM;
    w.fail_if = "eth0";
    char *argv[] = { "ifup", "-a" };
    CHECK_INT(ifu_cli(false, 2, argv, &IO, &OPS), 1);
    CHECK(strstr(w.said, "ifup: eth0: set address failed: Operation not permitted") != NULL);
    CHECK(strstr(w.said, "ap0: set address failed") == NULL);
    CHECK(strstr(w.said, "eth1: set address failed") == NULL);
    CHECK(strstr(w.state, "ap0=ap0\n") != NULL);
    CHECK(strstr(w.state, "eth1=eth1\n") != NULL);
    CHECK(strstr(w.state, "eth0") == NULL);
}

static void test_dry_run(void)
{
    reset();
    add_file(IFU_ETC_PATH, GOOD_FILE);
    add_file("/data/network/extra", "");
    char *argv[] = { "ifup", "-n", "-a" };
    CHECK_INT(ifu_cli(false, 3, argv, &IO, &OPS), 0);
    CHECK_STR(w.calls, "");
    CHECK_STR(w.said, "");
    CHECK_STR(w.state, "");
    CHECK(strstr(w.printed, "set address 192.168.5.1") == NULL);
    CHECK(strstr(w.printed, "set address 10.0.0.2") != NULL);
    CHECK(strstr(w.printed, "set method dhcp") == NULL);

    reset();
    add_file(IFU_ETC_PATH, GOOD_FILE);
    add_file("/data/network/extra", "");
    char *argv2[] = { "ifup", "-n", "ap0", "wlan0" };
    CHECK_INT(ifu_cli(false, 4, argv2, &IO, &OPS), 0);
    CHECK(strstr(w.printed, "set address 192.168.5.1") != NULL);
    CHECK(strstr(w.printed, "set method dhcp") != NULL);
    CHECK_STR(w.calls, "");
}

static void test_cli_all_with_absent_interface(void)
{
    reset();
    add_file(IFU_ETC_PATH, GOOD_FILE);
    add_file("/data/network/extra", "auto usb0\niface usb0 inet manual\n");
    add_if("usb0");
    char *argv[] = { "ifup", "-a" };
    CHECK_INT(ifu_cli(false, 2, argv, &IO, &OPS), 1);
    CHECK(strstr(w.said, "ifup: interface eth0 not found") != NULL);
    CHECK(strstr(w.state, "usb0=usb0\n") != NULL);

    char *bad[] = { "ifup", "-x", "eth0" };
    w.said[0] = '\0';
    CHECK_INT(ifu_cli(false, 3, bad, &IO, &OPS), 1);
    CHECK(strstr(w.said, "ifup: invalid option -- 'x'\nusage: ifup ") != NULL);
    char *noarg[] = { "ifup", "-i" };
    CHECK_INT(ifu_cli(false, 2, noarg, &IO, &OPS), 1);
    CHECK(strstr(w.said, "ifup: option requires an argument -- 'i'\n") != NULL);
    char *none[] = { "ifup" };
    CHECK_INT(ifu_cli(false, 1, none, &IO, &OPS), 1);
    char *unknown[] = { "ifup", "nope0" };
    CHECK_INT(ifu_cli(false, 2, unknown, &IO, &OPS), 1);
}

static void test_precedence(void)
{
    reset();
    add_file(IFU_ETC_PATH, "iface etc0 inet dhcp\n");
    ifu_config_t cfg;
    CHECK_INT(ifu_load(NULL, &cfg, &IO, NULL), 0);
    CHECK(ifu_find(&cfg, "etc0") != NULL);

    add_file(IFU_DATA_PATH, "iface data0 inet dhcp\n");
    CHECK_INT(ifu_load(NULL, &cfg, &IO, NULL), 0);
    CHECK(ifu_find(&cfg, "data0") != NULL);
    CHECK(ifu_find(&cfg, "etc0") == NULL);

    add_file("/mine", "iface mine0 inet dhcp\n");
    CHECK_INT(ifu_load("/mine", &cfg, &IO, NULL), 0);
    CHECK(ifu_find(&cfg, "mine0") != NULL);
    CHECK(ifu_find(&cfg, "data0") == NULL);

    reset();
    CHECK_INT(ifu_load(NULL, &cfg, &IO, NULL), -ENOENT);

    reset();
    add_file(IFU_ETC_PATH, "iface etc0 inet dhcp\n");
    add_file("/mine", "iface mine0 inet dhcp\n");
    add_if("mine0");
    char *argv[] = { "ifup", "-i", "/mine", "mine0" };
    CHECK_INT(ifu_cli(false, 4, argv, &IO, &OPS), 0);
    CHECK(strstr(w.calls, "method mine0 dhcp") != NULL);
}

int main(void)
{
    test_parse_good();
    test_parse_refusals();
    test_nested_source_refused();
    test_apply();
    test_apply_missing_and_eperm();
    test_builtin_server_then_ifup();
    test_eperm_per_interface_in_cli();
    test_dry_run();
    test_cli_all_with_absent_interface();
    test_precedence();
    return t_report("test_ifupdown");
}
