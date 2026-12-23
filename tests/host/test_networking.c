/*
 * The networking service's core (ifu_net_*): which stanzas are applied when, over a fake
 * registry and a fake clock.
 */

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "duneos/ifupdown.h"
#include "tassert.h"

static struct {
    const char *registry[8];
    int         nreg;
    char        calls[1024];
    char        state[512];
} w;

static void add_if(const char *name)
{
    w.registry[w.nreg++] = name;
}

static void call(const char *what, const char *name)
{
    strcat(w.calls, what);
    strcat(w.calls, " ");
    strcat(w.calls, name);
    strcat(w.calls, ";");
}

static int f_read(void *ctx, const char *path, char *buf, size_t cap)
{
    (void)ctx; (void)path; (void)buf; (void)cap;
    return -ENOENT;
}
static void f_say(void *ctx, const char *text) { (void)ctx; (void)text; }
static int o_exists(void *ctx, const char *name)
{
    (void)ctx;
    for (int i = 0; i < w.nreg; i++) if (strcmp(w.registry[i], name) == 0) return 1;
    return 0;
}
static int o_flags(void *ctx, const char *n, bool up) { (void)ctx; (void)up; call("flags", n); return 0; }
static int o_addr(void *ctx, const char *n, uint32_t a) { (void)ctx; (void)a; call("addr", n); return 0; }
static int o_mask(void *ctx, const char *n, uint32_t m) { (void)ctx; (void)m; return (void)n, 0; }
static int o_dhcp(void *ctx, const char *n) { (void)ctx; call("dhcp", n); return 0; }
static int o_static(void *ctx, const char *n) { (void)ctx; (void)n; return 0; }
static int o_metric(void *ctx, const char *n, uint32_t m) { (void)ctx; (void)m; (void)n; return 0; }
static int o_gw(void *ctx, const char *n, uint32_t g) { (void)ctx; (void)g; (void)n; return 0; }
static int o_dhcpstop(void *ctx, const char *n) { (void)ctx; (void)n; return 0; }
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

static const ifu_io_t IO = { .read = f_read, .say = f_say, .prog = "networking" };
static const ifu_ops_t OPS = {
    .exists = o_exists, .set_flags = o_flags, .set_addr = o_addr, .set_netmask = o_mask,
    .set_method_dhcp = o_dhcp, .set_method_static = o_static, .set_metric = o_metric,
    .add_gateway = o_gw, .dhcp_stop = o_dhcpstop, .state_read = o_sread, .state_write = o_swrite,
    .say = f_say, .out = f_say,
};
static const ifu_opts_t OPTS = { .prog = "networking" };

#define FILE_TEXT \
    "auto lo\niface lo inet loopback\n" \
    "allow-hotplug wlan0\niface wlan0 inet dhcp\n metric 600\n" \
    "allow-hotplug ap0\niface ap0 inet static\n address 192.168.5.1/24\n"

static void reset(void)
{
    memset(&w, 0, sizeof(w));
}

static void test_late_interface(void)
{
    reset();
    add_if("wlan0");
    ifu_config_t cfg;
    CHECK_INT(ifu_parse(FILE_TEXT, &cfg, &IO), 0);
    ifu_net_t n;
    ifu_net_init(&n, &cfg);

    int64_t t = 0;
    CHECK_INT(ifu_net_poll(&n, t, &OPS, &OPTS), 1);
    CHECK(strstr(w.calls, "dhcp wlan0;") != NULL);
    CHECK(strstr(w.calls, "addr") == NULL);

    int left = 1;
    int64_t appeared = 0;
    for (t = 500; t <= 12000 && left > 0; t += 500) {
        if (t == 6000) {
            add_if("ap0");
            appeared = t;
        }
        left = ifu_net_poll(&n, t, &OPS, &OPTS);
        if (left == 0) break;
    }
    CHECK_INT(left, 0);
    CHECK(appeared > 0 && t - appeared <= 2000);
    CHECK(strstr(w.calls, "addr ap0;") != NULL);
}

static void test_present_at_start_and_exit(void)
{
    reset();
    add_if("wlan0"); add_if("ap0");
    ifu_config_t cfg;
    ifu_parse(FILE_TEXT, &cfg, &IO);
    ifu_net_t n;
    ifu_net_init(&n, &cfg);
    CHECK_INT(ifu_net_poll(&n, 0, &OPS, &OPTS), 0);
    CHECK(strstr(w.calls, "dhcp wlan0;") != NULL);
    CHECK(strstr(w.calls, "addr ap0;") != NULL);
}

static void test_auto_non_loopback_at_start(void)
{
    reset();
    add_if("eth0");
    ifu_config_t cfg;
    CHECK_INT(ifu_parse("auto lo\niface lo inet loopback\n"
                        "auto eth0\niface eth0 inet static\n address 10.0.0.2/24\n"
                        "auto usb0\niface usb0 inet dhcp\n", &cfg, &IO), 0);
    ifu_net_t n;
    ifu_net_init(&n, &cfg);
    CHECK_INT(ifu_net_poll(&n, 0, &OPS, &OPTS), 1);
    CHECK(strstr(w.calls, "addr eth0;") != NULL);
    CHECK(strstr(w.calls, "usb0") == NULL);
    CHECK(strstr(w.state, "eth0=eth0\n") != NULL);

    add_if("usb0");
    CHECK_INT(ifu_net_poll(&n, 2000, &OPS, &OPTS), 0);
    CHECK(strstr(w.calls, "dhcp usb0;") != NULL);
}

static void test_no_file(void)
{
    reset();
    ifu_config_t cfg;
    CHECK_INT(ifu_load(NULL, &cfg, &IO, NULL), -ENOENT);
    CHECK_STR(w.calls, "");
}

static void test_reload_only_changed(void)
{
    reset();
    add_if("wlan0"); add_if("ap0");
    ifu_config_t cfg;
    ifu_parse(FILE_TEXT, &cfg, &IO);
    ifu_net_t n;
    ifu_net_init(&n, &cfg);
    CHECK_INT(ifu_net_poll(&n, 0, &OPS, &OPTS), 0);

    w.calls[0] = '\0';
    ifu_config_t next;
    ifu_parse("allow-hotplug wlan0\niface wlan0 inet dhcp\n metric 600\n"
              "allow-hotplug ap0\niface ap0 inet static\n address 192.168.6.1/24\n", &next, &IO);
    ifu_net_reload(&n, &next);
    CHECK_INT(ifu_net_poll(&n, 5000, &OPS, &OPTS), 0);
    CHECK(strstr(w.calls, "addr ap0;") != NULL);
    CHECK(strstr(w.calls, "dhcp wlan0") == NULL);
}

int main(void)
{
    test_late_interface();
    test_present_at_start_and_exit();
    test_auto_non_loopback_at_start();
    test_no_file();
    test_reload_only_changed();
    return t_report("test_networking");
}
