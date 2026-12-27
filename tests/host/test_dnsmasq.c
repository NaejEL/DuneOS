/*
 * dnsmasq's parser and apply step (apps/system/dnsmasq/dnsmasq_conf.c) over a fake
 * interface, fake files and a fake ioctl layer.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "../../apps/system/dnsmasq/dnsmasq_conf.h"
#include "tassert.h"

#define IP4(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
#define STATIC_METHOD 2
#define DHCP_METHOD 1

static struct {
    char       file[512];
    char       path[64];
    int        file_rc;
    int        present;
    int        ifup;        /* ifupdown applied the interface (it is in ifstate) */
    dm_iface_t info;
    int        starts, stops, start_rc;
    uint32_t   first, last;
    int        router;
    char       says[1024];
    char       state[256];
    int        publishes;
} f;

static void reset(void)
{
    memset(&f, 0, sizeof(f));
    f.present = 1;
    f.file_rc = 0;
}

static int e_iface(void *ctx, const char *name, dm_iface_t *out)
{
    (void)ctx; (void)name;
    if (!f.present) return -ENODEV;
    *out = f.info;
    return 0;
}

static int e_configured(void *ctx, const char *name)
{
    (void)ctx; (void)name;
    return f.ifup;
}

static int e_start(void *ctx, const char *name, uint32_t first, uint32_t last, bool router)
{
    (void)ctx; (void)name;
    f.starts++;
    f.first = first;
    f.last = last;
    f.router = router;
    return f.start_rc;
}

static int e_stop(void *ctx, const char *name)
{
    (void)ctx; (void)name;
    f.stops++;
    return 0;
}

static int e_read(void *ctx, const char *path, char *buf, size_t cap)
{
    (void)ctx;
    snprintf(f.path, sizeof(f.path), "%s", path);
    if (f.file_rc < 0) return f.file_rc;
    size_t n = strlen(f.file);
    if (n > cap) n = cap;
    memcpy(buf, f.file, n);
    return (int)n;
}

static void e_pub(void *ctx, const char *text, size_t len)
{
    (void)ctx;
    f.publishes++;
    snprintf(f.state, sizeof(f.state), "%.*s", (int)len, text);
}

static void e_say(void *ctx, const char *line)
{
    (void)ctx;
    strncat(f.says, line, sizeof(f.says) - strlen(f.says) - 2);
    strcat(f.says, "\n");
}

static const dm_env_t env = { .iface = e_iface, .configured = e_configured, .dhcp_start = e_start, .dhcp_stop = e_stop,
                              .read_file = e_read, .publish = e_pub, .say = e_say };

#define GOOD "interface=ap0\nlisten-address=192.168.5.1\ndhcp-range=192.168.5.2,192.168.5.9,255.255.255.0\nport=0\n"

static void static_ap(void)
{
    f.ifup = 1;
    f.info.method = STATIC_METHOD;
    f.info.addr = IP4(192, 168, 5, 1);
    f.info.mask = IP4(255, 255, 255, 0);
}

static void test_parse_good(void)
{
    reset();
    dm_conf_t c;
    CHECK_INT(dm_parse("# a comment\n\n" GOOD, &c, &env), 0);
    CHECK_STR(c.iface, "ap0");
    CHECK(c.has_listen && c.listen == IP4(192, 168, 5, 1));
    CHECK(c.has_range && c.first == IP4(192, 168, 5, 2) && c.last == IP4(192, 168, 5, 9));
    CHECK(c.has_netmask && c.netmask == IP4(255, 255, 255, 0));
    CHECK(c.router);

    CHECK_INT(dm_parse("interface=ap0\r\ndhcp-range=192.168.5.2,192.168.5.9\r\n", &c, &env), 0);
    CHECK(!c.has_netmask);
}

static int refused(const char *text, const char *needle)
{
    reset();
    dm_conf_t c;
    int n = dm_parse(text, &c, &env);
    return n > 0 && strstr(f.says, needle) != NULL;
}

static void test_parse_refusals(void)
{
    CHECK(refused("interface=ap0\ndhcp-range=192.168.5.2,192.168.5.9,12h\n", "invalid value for 'dhcp-range' (line 2)"));
    CHECK(refused("interface=ap0\ndhcp-range=192.168.5.2,192.168.5.9,255.255.255.0,12h\n", "'dhcp-range'"));
    CHECK(refused("interface=ap0\ndhcp-option=6,8.8.8.8\n", "invalid value for 'dhcp-option' (line 2)"));
    CHECK(refused("interface=ap0\nport=53\n", "invalid value for 'port' (line 2)"));
    CHECK(refused("interface=ap0\nno-resolv\n", "unsupported option 'no-resolv' (line 2)"));
    CHECK(refused("interface=ap0\nbind-interfaces\n", "unsupported option 'bind-interfaces'"));
    CHECK(refused("interface=ap0\nconf-dir=/etc/dnsmasq.d\n", "unsupported option 'conf-dir' (line 2)"));
    CHECK(refused("interface=ap0\ninterface=wlan0\n", "invalid value for 'interface' (line 2)"));
    CHECK(refused("interface=lo\n", "invalid value for 'interface' (line 1)"));
    CHECK(refused("port=0\n", "missing option 'interface'"));
    CHECK(refused("interface=ap0\nlisten-address=300.1.1.1\n", "'listen-address'"));
}

static void test_router_option(void)
{
    reset();
    dm_conf_t c;
    CHECK_INT(dm_parse("interface=ap0\ndhcp-option=3\n", &c, &env), 0);
    CHECK(!c.router);
    CHECK_INT(dm_parse("interface=ap0\ndhcp-option=option:router\n", &c, &env), 0);
    CHECK(!c.router);
    CHECK_INT(dm_parse("interface=ap0\ndhcp-option=3,192.168.5.1\n", &c, &env), 0);
    CHECK(c.router && c.router_addr == IP4(192, 168, 5, 1));
    CHECK_INT(dm_parse("interface=ap0\n", &c, &env), 0);
    CHECK(c.router);
}

static void test_apply_static(void)
{
    reset();
    static_ap();
    snprintf(f.file, sizeof(f.file), "%s", GOOD);
    dm_t d;
    dm_init(&d, NULL);
    CHECK_INT(dm_load(&d, &env), 0);
    CHECK_STR(f.path, DM_PATH_DATA);
    dm_poll(&d, &env);
    CHECK_INT(f.starts, 1);
    CHECK(f.first == IP4(192, 168, 5, 2) && f.last == IP4(192, 168, 5, 9) && f.router);
    CHECK_INT(d.state, DM_APPLIED);
    CHECK(strstr(f.state, "state=applied\n") && strstr(f.state, "address=192.168.5.1\n") &&
          strstr(f.state, "range=192.168.5.2-192.168.5.9\n") && strstr(f.state, "router=yes\n") &&
          strstr(f.state, "error=none\n"));
    dm_poll(&d, &env);
    CHECK_INT(f.starts, 1);
    CHECK_INT(f.stops, 0);
}

static void test_waiting_then_start(void)
{
    reset();
    snprintf(f.file, sizeof(f.file), "%s", GOOD);
    f.present = 0;
    dm_t d;
    dm_init(&d, NULL);
    CHECK_INT(dm_load(&d, &env), 0);
    dm_poll(&d, &env);
    CHECK(strstr(f.state, "state=waiting\n"));
    CHECK_INT(f.starts, 0);

    f.present = 1;
    dm_poll(&d, &env);
    CHECK(strstr(f.state, "state=waiting\n"));
    CHECK_INT(f.starts, 0);

    static_ap();
    dm_poll(&d, &env);
    CHECK_INT(f.starts, 1);
    CHECK(strstr(f.state, "state=applied\n"));
}

static void test_wrong_addressing(void)
{
    reset();
    snprintf(f.file, sizeof(f.file), "%s", GOOD);
    f.info.method = STATIC_METHOD;   /* what the kernel's built-in AP addressing sets */
    f.info.addr = IP4(192, 168, 4, 1);
    f.info.mask = IP4(255, 255, 255, 0);
    dm_t d;
    dm_init(&d, NULL);
    dm_load(&d, &env);
    dm_poll(&d, &env);
    CHECK_INT(f.starts, 0);
    CHECK(strstr(f.state, "state=error\n") && strstr(f.state, "error=EADDRNOTAVAIL\n"));
    CHECK(strstr(f.says, "inet static"));

    reset();
    snprintf(f.file, sizeof(f.file), "%s", GOOD);
    f.ifup = 1;
    f.info.method = DHCP_METHOD;
    dm_init(&d, NULL);
    dm_load(&d, &env);
    dm_poll(&d, &env);
    CHECK_INT(f.starts, 0);
    CHECK(strstr(f.state, "error=EADDRNOTAVAIL\n"));
}

static void test_oversized_file(void)
{
    reset();
    f.file_rc = -E2BIG;
    dm_t d;
    dm_init(&d, "/data/big.conf");
    CHECK(dm_load(&d, &env) < 0);
    CHECK(strstr(f.says, "dnsmasq: /data/big.conf is larger than 1024 bytes") != NULL);
    dm_publish(&d, &env, false);
    CHECK(strstr(f.state, "error=E2BIG\n") != NULL);
}

static void test_key_errors(void)
{
    reset();
    static_ap();
    snprintf(f.file, sizeof(f.file), "interface=ap0\nlisten-address=192.168.5.7\ndhcp-range=192.168.5.2,192.168.5.9\n");
    dm_t d;
    dm_init(&d, NULL);
    dm_load(&d, &env);
    dm_poll(&d, &env);
    CHECK_INT(f.starts, 0);
    CHECK(strstr(f.says, "listen-address"));
    CHECK(strstr(f.state, "state=error\n"));

    reset();
    static_ap();
    snprintf(f.file, sizeof(f.file), "interface=ap0\ndhcp-range=192.168.6.2,192.168.6.9\n");
    dm_init(&d, NULL);
    dm_load(&d, &env);
    dm_poll(&d, &env);
    CHECK_INT(f.starts, 0);
    CHECK(strstr(f.says, "dhcp-range"));
}

static void test_reload(void)
{
    reset();
    static_ap();
    snprintf(f.file, sizeof(f.file), "%s", GOOD);
    dm_t d;
    dm_init(&d, NULL);
    dm_load(&d, &env);
    dm_poll(&d, &env);
    CHECK_INT(f.starts, 1);

    dm_reload(&d, &env);
    CHECK_INT(f.starts, 1);
    CHECK_INT(f.stops, 0);

    snprintf(f.file, sizeof(f.file), "interface=ap0\ndhcp-range=192.168.5.3,192.168.5.8\n");
    dm_reload(&d, &env);
    CHECK_INT(f.stops, 1);
    CHECK_INT(f.starts, 2);
    CHECK(f.first == IP4(192, 168, 5, 3));

    snprintf(f.file, sizeof(f.file), "interface=ap0\nno-resolv\n");
    dm_reload(&d, &env);
    CHECK_INT(f.stops, 1);
    CHECK_INT(f.starts, 2);
    CHECK(strstr(f.state, "state=error\n") && strstr(f.state, "error=EINVAL\n"));
}

static void test_address_moves(void)
{
    reset();
    static_ap();
    snprintf(f.file, sizeof(f.file), "interface=ap0\ndhcp-range=192.168.5.2,192.168.5.9\n");
    dm_t d;
    dm_init(&d, NULL);
    dm_load(&d, &env);
    dm_poll(&d, &env);
    CHECK_INT(f.starts, 1);

    f.info.addr = IP4(192, 168, 6, 1);
    dm_poll(&d, &env);
    CHECK_INT(f.stops, 1);
    CHECK_INT(f.starts, 1);
    CHECK(strstr(f.says, "dhcp-range"));
}

static void test_a_request_at_every_turn_does_not_hide_the_interface(void)
{
    reset();
    static_ap();
    strcpy(f.file, GOOD);
    dm_t d;
    dm_init(&d, NULL);
    CHECK_INT(dm_load(&d, &env), 0);

    dm_turn(&d, &env, "STATUS");
    CHECK_INT(f.starts, 1);
    int before = f.publishes;
    dm_turn(&d, &env, "STATUS");
    CHECK_INT(f.publishes, before + 1);          /* answered, though nothing changed */
    CHECK_INT(f.starts, 1);

    f.present = 0;
    dm_turn(&d, &env, "STATUS");
    CHECK_INT(f.stops, 1);
    f.present = 1;
    dm_turn(&d, &env, "anything else");
    CHECK_INT(f.starts, 2);

    dm_turn(&d, &env, NULL);
    CHECK_INT(f.starts, 2);
    strcpy(f.file, "interface=ap0\ndhcp-range=192.168.5.20,192.168.5.29\n");
    dm_turn(&d, &env, "RELOAD");
    CHECK_INT(f.starts, 3);
    CHECK(f.first == IP4(192, 168, 5, 20));
}

static void test_precedence_and_check(void)
{
    reset();
    snprintf(f.file, sizeof(f.file), "%s", GOOD);
    dm_t d;
    dm_init(&d, "/tmp/other.conf");
    CHECK_INT(dm_check(&d, &env), 0);
    CHECK_STR(f.path, "/tmp/other.conf");
    CHECK(strstr(f.says, "dnsmasq: syntax check OK."));
    CHECK_INT(f.starts + f.stops, 0);

    reset();
    snprintf(f.file, sizeof(f.file), "interface=ap0\nport=53\n");
    dm_init(&d, NULL);
    CHECK_INT(dm_check(&d, &env), 1);
    CHECK(strstr(f.says, "'port'") && !strstr(f.says, "syntax check OK."));
    CHECK_INT(f.starts + f.stops, 0);

    reset();
    f.file_rc = -ENOENT;
    dm_init(&d, NULL);
    CHECK_INT(dm_check(&d, &env), 1);
    CHECK_INT(dm_load(&d, &env), -ENOENT);
}

int main(void)
{
    test_parse_good();
    test_parse_refusals();
    test_router_option();
    test_apply_static();
    test_waiting_then_start();
    test_wrong_addressing();
    test_oversized_file();
    test_key_errors();
    test_reload();
    test_address_moves();
    test_a_request_at_every_turn_does_not_hide_the_interface();
    test_precedence_and_check();
    return t_report("test_dnsmasq");
}
