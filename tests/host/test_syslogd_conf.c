/*
 * syslogd's flags, /etc/syslog.conf, rotation and kernel-record parser, from the SHIPPED
 * apps/system/syslogd/syslogd_cli.c.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "syslogd_cli.h"
#include "tassert.h"

static int parse(const char *text, syslogd_conf_t *c, char *msg, size_t cap)
{
    return syslogd_conf_parse(text, c, msg, cap);
}

static void test_the_rules_of_the_spec_parse(void)
{
    syslogd_conf_t c;
    char msg[160];
    CHECK_INT(parse("*.* /var/log/messages\nkern.err /var/log/kern\n", &c, msg, sizeof msg), 0);
    CHECK_INT(c.n, 2);
    CHECK_INT(c.rule[0].facility, SYSLOGD_FAC_ANY);
    CHECK_INT(c.rule[0].max_level, 7);
    CHECK_STR(c.rule[0].file, "/var/log/messages");
    CHECK_INT(c.rule[1].facility, SYSLOGD_FAC_KERN);
    CHECK_INT(c.rule[1].max_level, 3);
    CHECK_STR(c.rule[1].file, "/var/log/kern");

    CHECK_INT(parse("# comment\n\n  daemon.warning\t/var/log/d\nuser.info /var/log/u\n", &c, msg, sizeof msg), 0);
    CHECK_INT(c.n, 2);
    CHECK_INT(c.rule[0].max_level, 4);
    CHECK_INT(c.rule[1].max_level, 6);
}

static void test_a_rule_takes_by_facility_and_severity(void)
{
    syslogd_conf_t c;
    char msg[160];
    parse("kern.err /var/log/kern\n", &c, msg, sizeof msg);
    CHECK(syslogd_rule_matches(&c.rule[0], SYSLOGD_FAC_KERN, 3));
    CHECK(syslogd_rule_matches(&c.rule[0], SYSLOGD_FAC_KERN, 0));
    CHECK(!syslogd_rule_matches(&c.rule[0], SYSLOGD_FAC_KERN, 4));
    CHECK(!syslogd_rule_matches(&c.rule[0], SYSLOGD_FAC_USER, 3));
}

static void test_refusals_name_the_line_and_never_the_value(void)
{
    syslogd_conf_t c;
    char msg[160];
    CHECK_INT(parse("*.* /var/log/messages\nmail.* x\n", &c, msg, sizeof msg), -EINVAL);
    CHECK(strstr(msg, "line 2") != NULL);
    CHECK(strstr(msg, "mail.*") != NULL);

    CHECK_INT(parse("*.* @host\n", &c, msg, sizeof msg), -EINVAL);
    CHECK(strstr(msg, "line 1") != NULL);

    CHECK_INT(parse("*.* /tmp/elsewhere\n", &c, msg, sizeof msg), -EINVAL);
    CHECK(strstr(msg, "line 1") != NULL);
    CHECK_INT(parse("*.* /var/log/a/b\n", &c, msg, sizeof msg), -EINVAL);
    CHECK_INT(parse("*.* /var/log/../x\n", &c, msg, sizeof msg), -EINVAL);
    CHECK_INT(parse("kern.* /var/log/a /var/log/b\n", &c, msg, sizeof msg), -EINVAL);
    CHECK_INT(parse("kern.err;user.* /var/log/a\n", &c, msg, sizeof msg), -EINVAL);
    CHECK_INT(parse("kern.nonsense /var/log/a\n", &c, msg, sizeof msg), -EINVAL);
}

static void test_an_old_yaml_key_is_refused_with_the_hint(void)
{
    syslogd_conf_t c;
    char msg[160];
    CHECK_INT(parse("file_cap_kb: 64\n", &c, msg, sizeof msg), -EINVAL);
    CHECK(strstr(msg, "line 1") != NULL);
    CHECK(strstr(msg, "-s SIZE") != NULL);
    CHECK_INT(parse("*.* /var/log/messages\ninterval_s: 5\n", &c, msg, sizeof msg), -EINVAL);
    CHECK(strstr(msg, "line 2") != NULL);
}

static void test_the_flags(void)
{
    syslogd_args_t a;
    char *none[] = { "syslogd" };
    CHECK_INT(syslogd_parse_args(1, none, &a), 0);
    CHECK_STR(a.file, "/var/log/messages");
    CHECK_INT(a.size_kb, SYSLOGD_DEFAULT_SIZE_KB);
    CHECK_INT(a.keep, SYSLOGD_DEFAULT_KEEP);

    char *ok[] = { "syslogd", "-n", "-s", "64", "-b", "2", "-O", "/var/log/x" };
    CHECK_INT(syslogd_parse_args(8, ok, &a), 0);
    CHECK_INT(a.size_kb, 64);
    CHECK_INT(a.keep, 2);
    CHECK_STR(a.file, "/var/log/x");

    char *bad[] = { "syslogd", "-x" };
    CHECK_INT(syslogd_parse_args(2, bad, &a), -EINVAL);
    CHECK_INT(a.bad, 'x');

    char *miss[] = { "syslogd", "-s" };
    CHECK_INT(syslogd_parse_args(2, miss, &a), -EINVAL);
    CHECK_INT(a.bad, '-');

    char *zero[] = { "syslogd", "-s", "0" };
    CHECK_INT(syslogd_parse_args(3, zero, &a), -EINVAL);
    char *junk[] = { "syslogd", "-b", "two" };
    CHECK_INT(syslogd_parse_args(3, junk, &a), -EINVAL);
    CHECK_INT(a.bad, 'b');
}

typedef struct {
    char calls[16][96];
    int  n;
} log_t;

static int rec_unlink(const char *p, void *ctx)
{
    log_t *l = ctx;
    snprintf(l->calls[l->n++], 96, "rm %s", p);
    return 0;
}

static int rec_rename(const char *a, const char *b, void *ctx)
{
    log_t *l = ctx;
    snprintf(l->calls[l->n++], 96, "mv %s %s", a, b);
    return 0;
}

static void test_a_file_at_64_kib_rotates_keeping_two(void)
{
    CHECK(!syslogd_needs_rotation(64 * 1024 - 1, 64));
    CHECK(syslogd_needs_rotation(64 * 1024, 64));

    log_t l = { .n = 0 };
    syslogd_fsops_t ops = { rec_unlink, rec_rename, &l };
    CHECK_INT(syslogd_rotate("/sd/var/log/messages", 2, &ops), 0);
    CHECK_INT(l.n, 3);
    CHECK_STR(l.calls[0], "rm /sd/var/log/messages.1");
    CHECK_STR(l.calls[1], "mv /sd/var/log/messages.0 /sd/var/log/messages.1");
    CHECK_STR(l.calls[2], "mv /sd/var/log/messages /sd/var/log/messages.0");

    l.n = 0;
    CHECK_INT(syslogd_rotate("/x", 1, &ops), 0);
    CHECK_INT(l.n, 2);
    CHECK_STR(l.calls[0], "rm /x.0");
    CHECK_STR(l.calls[1], "mv /x /x.0");

    l.n = 0;
    syslogd_rotate("/x", 0, &ops);
    CHECK_INT(l.n, 1);
    CHECK_STR(l.calls[0], "rm /x");
}

static void test_rotated_names_are_told_from_live_ones(void)
{
    CHECK(syslogd_is_rotated("messages.0"));
    CHECK(syslogd_is_rotated("wifi.log.12"));
    CHECK(!syslogd_is_rotated("messages"));
    CHECK(!syslogd_is_rotated("wifi.log"));
    CHECK(!syslogd_is_rotated("v1.0x"));
    CHECK(!syslogd_is_rotated("."));
}

static void test_the_root_maps_a_configured_name(void)
{
    char out[64];
    CHECK_INT(syslogd_resolve("/sd/var/log", "/var/log/kern", out, sizeof out), 0);
    CHECK_STR(out, "/sd/var/log/kern");
    CHECK_INT(syslogd_resolve("/sd/var/log", "/etc/passwd", out, sizeof out), -EINVAL);
    CHECK_INT(syslogd_resolve("/sd/var/log", "/var/log/", out, sizeof out), -EINVAL);
}

static void test_a_kernel_record_becomes_fields(void)
{
    const char *r = "4,12,2500000,-;wifi: link lost\n TAG=drv_wifi\n";
    syslogd_rec_t rec;
    CHECK_INT(syslogd_parse_kmsg(r, strlen(r), &rec), 0);
    CHECK_INT(rec.facility, 0);
    CHECK_INT(rec.level, 4);
    CHECK_INT((int)rec.ts_us, 2500000);
    CHECK_STR(rec.text, "wifi: link lost");
    CHECK_STR(rec.tag, "drv_wifi");

    const char *plain = "6,1,0,-;boot\n";
    CHECK_INT(syslogd_parse_kmsg(plain, strlen(plain), &rec), 0);
    CHECK_STR(rec.tag, "kernel");
    CHECK_STR(rec.text, "boot");

    CHECK_INT(syslogd_parse_kmsg("garbage", 7, &rec), -EINVAL);
}

int main(void)
{
    test_the_rules_of_the_spec_parse();
    test_a_rule_takes_by_facility_and_severity();
    test_refusals_name_the_line_and_never_the_value();
    test_an_old_yaml_key_is_refused_with_the_hint();
    test_the_flags();
    test_a_file_at_64_kib_rotates_keeping_two();
    test_rotated_names_are_told_from_live_ones();
    test_the_root_maps_a_configured_name();
    test_a_kernel_record_becomes_fields();
    return t_report("test_syslogd_conf");
}
