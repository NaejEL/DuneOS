/*
 * syslogd's flags, /etc/syslog.conf and kernel-record parser, from the SHIPPED
 * apps/system/syslogd/syslogd_cli.c, and the rotation from sdk/log/logfmt.c over real files.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "duneos/logfmt.h"
#include "syslogd_cli.h"
#include "tassert.h"

static int parse(const char *text, syslogd_conf_t *c, char *msg, size_t cap)
{
    char copy[512];
    snprintf(copy, sizeof copy, "%s", text);
    return syslogd_conf_parse(copy, c, msg, cap);
}

static void test_the_rules_of_the_spec_parse(void)
{
    syslogd_conf_t c;
    char msg[160];
    CHECK_INT(parse("*.* /var/log/messages\nkern.err /var/log/kern\n", &c, msg, sizeof msg), 0);
    CHECK_INT(c.n, 2);
    CHECK_INT(c.rule[0].facility, SYSLOGD_FAC_ANY);
    CHECK_INT(c.rule[0].max_level, 7);
    CHECK_STR(c.rule[0].file, "/sd/var/log/messages");
    CHECK_INT(c.rule[1].facility, SYSLOGD_FAC_KERN);
    CHECK_INT(c.rule[1].max_level, 3);
    CHECK_STR(c.rule[1].file, "/sd/var/log/kern");

    CHECK_INT(parse("# comment\n\n  daemon.warning\t/var/log/d  \r\nuser.info /var/log/u", &c, msg, sizeof msg), 0);
    CHECK_INT(c.n, 2);
    CHECK_INT(c.rule[0].facility, SYSLOGD_FAC_DAEMON);
    CHECK_INT(c.rule[0].max_level, 4);
    CHECK_STR(c.rule[0].file, "/sd/var/log/d");
    CHECK_INT(c.rule[1].max_level, 6);

    CHECK_INT(parse("", &c, msg, sizeof msg), 0);
    CHECK_INT(c.n, 0);
}

static void test_a_blank_crlf_line_is_not_a_rule(void)
{
    syslogd_conf_t c;
    char msg[160];
    CHECK_INT(parse("*.* /var/log/messages\r\n\r\n \t\r\n# c\r\nkern.err /var/log/kern\r\n\r\n",
                    &c, msg, sizeof msg), 0);
    CHECK_INT(c.n, 2);
    CHECK_INT(parse("\r", &c, msg, sizeof msg), 0);
    CHECK_INT(c.n, 0);
}

static void test_the_default_rule_is_everything_to_the_dash_o_file(void)
{
    syslogd_conf_t c;
    syslogd_conf_default(&c, "/var/log/messages");
    CHECK_INT(c.n, 1);
    CHECK_INT(c.rule[0].facility, SYSLOGD_FAC_ANY);
    CHECK_INT(c.rule[0].max_level, 7);
    CHECK_STR(c.rule[0].file, "/sd/var/log/messages");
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

static void test_refusals_name_the_line_and_never_the_text(void)
{
    syslogd_conf_t c;
    char msg[160];
    CHECK_INT(parse("*.* /var/log/messages\nmail.* x\n", &c, msg, sizeof msg), -EINVAL);
    CHECK(strstr(msg, "line 2") != NULL);
    CHECK(strstr(msg, "mail") == NULL);

    CHECK_INT(parse("*.* @host\n", &c, msg, sizeof msg), -EINVAL);
    CHECK(strstr(msg, "line 1") != NULL);
    CHECK(strstr(msg, "@host") == NULL);

    CHECK_INT(parse("*.* /tmp/elsewhere\n", &c, msg, sizeof msg), -EINVAL);
    CHECK(strstr(msg, "line 1") != NULL);
    CHECK_INT(parse("*.* /var/log/a/b\n", &c, msg, sizeof msg), -EINVAL);
    CHECK_INT(parse("*.* /var/log/../x\n", &c, msg, sizeof msg), -EINVAL);
    CHECK_INT(parse("*.* /var/log/\n", &c, msg, sizeof msg), -EINVAL);
    CHECK_INT(parse("kern.* /var/log/a /var/log/b\n", &c, msg, sizeof msg), -EINVAL);
    CHECK_INT(parse("kern.err;user.* /var/log/a\n", &c, msg, sizeof msg), -EINVAL);
    CHECK_INT(parse("kern.nonsense /var/log/a\n", &c, msg, sizeof msg), -EINVAL);
    CHECK_INT(parse("kern /var/log/a\n", &c, msg, sizeof msg), -EINVAL);
    CHECK_INT(parse("kern.err\n", &c, msg, sizeof msg), -EINVAL);

    char many[512] = "";
    for (int i = 0; i < SYSLOGD_MAX_RULES + 1; i++) strcat(many, "*.* /var/log/m\n");
    CHECK_INT(parse(many, &c, msg, sizeof msg), -EINVAL);
}

static void test_an_old_yaml_key_is_refused_with_the_hint(void)
{
    syslogd_conf_t c;
    char msg[160];
    CHECK_INT(parse("file_cap_kb: 64\n", &c, msg, sizeof msg), -EINVAL);
    CHECK(strstr(msg, "line 1") != NULL);
    CHECK(strstr(msg, "-s") != NULL);
    CHECK(strstr(msg, "-b") != NULL);
    CHECK(strstr(msg, "64") == NULL);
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
    CHECK_INT(a.bad, 's');

    char *zero[] = { "syslogd", "-s", "0" };
    CHECK_INT(syslogd_parse_args(3, zero, &a), -EINVAL);
    char *junk[] = { "syslogd", "-b", "two" };
    CHECK_INT(syslogd_parse_args(3, junk, &a), -EINVAL);
    CHECK_INT(a.bad, 'b');
    char *elsewhere[] = { "syslogd", "-O", "/tmp/x" };
    CHECK_INT(syslogd_parse_args(3, elsewhere, &a), -EINVAL);
    CHECK_INT(a.bad, 'O');
    char *operand[] = { "syslogd", "file" };
    CHECK_INT(syslogd_parse_args(2, operand, &a), -EINVAL);
    char *yaml[] = { "syslogd", "-s", "64k" };
    CHECK_INT(syslogd_parse_args(3, yaml, &a), -EINVAL);
}

static char s_dir[64];

static void put(const char *name, size_t bytes)
{
    char path[128];
    snprintf(path, sizeof path, "%s/%s", s_dir, name);
    FILE *f = fopen(path, "w");
    for (size_t i = 0; f && i < bytes; i++) fputc('x', f);
    if (f) fclose(f);
}

static long size_of(const char *name)
{
    char path[128];
    struct stat st;
    snprintf(path, sizeof path, "%s/%s", s_dir, name);
    return stat(path, &st) == 0 ? (long)st.st_size : -1;
}

static void test_a_file_at_64_kib_rotates_keeping_two(void)
{
    CHECK(!syslogd_needs_rotation(64 * 1024 - 1, 64));
    CHECK(syslogd_needs_rotation(64 * 1024, 64));

    snprintf(s_dir, sizeof s_dir, "/tmp/syslogd_XXXXXX");
    CHECK(mkdtemp(s_dir) != NULL);
    char path[128];
    snprintf(path, sizeof path, "%s/messages", s_dir);

    put("messages", 5);
    put("messages.0", 4);
    put("messages.1", 3);
    CHECK_INT(log_rotate(path, 2), 0);
    CHECK_INT((int)size_of("messages"), -1);
    CHECK_INT((int)size_of("messages.0"), 5);
    CHECK_INT((int)size_of("messages.1"), 4);
    CHECK_INT((int)size_of("messages.2"), -1);

    put("messages", 6);
    CHECK_INT(log_rotate(path, 1), 0);
    CHECK_INT((int)size_of("messages.0"), 6);
    CHECK_INT((int)size_of("messages.1"), 4);

    put("messages", 7);
    CHECK_INT(log_rotate(path, 0), 0);
    CHECK_INT((int)size_of("messages"), -1);

    const char *names[] = { "messages.0", "messages.1" };
    for (int i = 0; i < 2; i++) {
        snprintf(path, sizeof path, "%s/%s", s_dir, names[i]);
        unlink(path);
    }
    rmdir(s_dir);
}

static void test_a_kernel_record_becomes_fields(void)
{
    char r[] = "4,12,2500000,-;wifi: link lost\n TAG=drv_wifi\n";
    syslogd_rec_t rec;
    CHECK_INT(syslogd_parse_kmsg(r, strlen(r), &rec), 0);
    CHECK_INT(rec.facility, 0);
    CHECK_INT(rec.level, 4);
    CHECK_STR(rec.text, "wifi: link lost");
    CHECK_STR(rec.tag, "drv_wifi");

    char plain[] = "6,1,0,-;boot\n";
    CHECK_INT(syslogd_parse_kmsg(plain, strlen(plain), &rec), 0);
    CHECK_STR(rec.tag, "kernel");
    CHECK_STR(rec.text, "boot");

    char days[] = "30,9,86400123456,-;late\n";
    CHECK_INT(syslogd_parse_kmsg(days, strlen(days), &rec), 0);
    CHECK_INT(rec.facility, 3);
    CHECK_INT(rec.level, 6);

    char garbage[] = "garbage";
    CHECK_INT(syslogd_parse_kmsg(garbage, 7, &rec), -EINVAL);
}

int main(void)
{
    test_the_rules_of_the_spec_parse();
    test_a_blank_crlf_line_is_not_a_rule();
    test_the_default_rule_is_everything_to_the_dash_o_file();
    test_a_rule_takes_by_facility_and_severity();
    test_refusals_name_the_line_and_never_the_text();
    test_an_old_yaml_key_is_refused_with_the_hint();
    test_the_flags();
    test_a_file_at_64_kib_rotates_keeping_two();
    test_a_kernel_record_becomes_fields();
    return t_report("test_syslogd_conf");
}
