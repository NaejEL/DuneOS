/* dmesg's options and lines, from the shipped dmesg_cli.c; the expected texts are util-linux's. */
#include <string.h>

#include "dmesg_cli.h"
#include "tassert.h"

static dmesg_opts_t o;
static char         msg[96];

static int parse(const char *words)
{
    static char buf[128];
    char *argv[8];
    int   argc = 0;
    snprintf(buf, sizeof(buf), "%s", words);
    for (char *w = strtok(buf, " "); w; w = strtok(NULL, " ")) argv[argc++] = w;
    msg[0] = '\0';
    return dmesg_parse(argc, argv, &o, msg, sizeof(msg));
}

static const char *line(const char *words, const char *rec)
{
    static char out[DMESG_LINE_MAX];
    CHECK_INT(parse(words), 0);
    size_t n = dmesg_format(&o, rec, strlen(rec), out, sizeof(out));
    if (n == 0) return "(none)";
    CHECK_INT(strlen(out), n);
    return out;
}

static void refused(const char *words, const char *why)
{
    CHECK_INT(parse(words), -1);
    CHECK_STR(msg, why);
}

int main(void)
{
    static const char ej[] = "4,12,12340000,-;SD ejected\n TAG=duneos/vfs\n";

    CHECK_STR(line("dmesg", ej), "[   12.340000] duneos/vfs: SD ejected");
    CHECK_STR(line("dmesg -r", ej), "<4>[   12.340000] duneos/vfs: SD ejected");
    CHECK_STR(line("dmesg -t", ej), "duneos/vfs: SD ejected");
    CHECK_STR(line("dmesg -x", ej), "kern  :warn  : [   12.340000] duneos/vfs: SD ejected");
    CHECK_STR(line("dmesg -tx", ej), "kern  :warn  : duneos/vfs: SD ejected");
    CHECK_STR(line("dmesg", "6,0,5400000000,-;abort() was called\n"), "[ 5400.000000] abort() was called");
    CHECK_STR(line("dmesg", "6,0,1000,-;a\\x5cb\\x09c\n"), "[    0.001000] a\\b\tc");
    CHECK_STR(line("dmesg", "garbage"), "(none)");

    CHECK_STR(line("dmesg -l err", ej), "(none)");
    CHECK_STR(line("dmesg -t -l err,warn", ej), "duneos/vfs: SD ejected");
    CHECK_STR(line("dmesg -tlwarn", ej), "duneos/vfs: SD ejected");
    CHECK_STR(line("dmesg -t -l err+", ej), "(none)");
    CHECK_STR(line("dmesg -t -l warn+", ej), "duneos/vfs: SD ejected");
    CHECK_STR(line("dmesg -t -l +err", ej), "duneos/vfs: SD ejected");
    CHECK_STR(line("dmesg -t -l +notice", ej), "(none)");
    CHECK_INT(parse("dmesg -w"), 0);
    CHECK_INT(o.follow, 1);

    static const char bs[] = "\\x5c";
    char worst[784];
    int  n = snprintf(worst, sizeof(worst), "3,4294967295,18446744073709000,-;");
    for (int i = 0; i < 160; i++) n += snprintf(worst + n, sizeof(worst) - (size_t)n, "%s", bs);
    snprintf(worst + n, sizeof(worst) - (size_t)n, "\n TAG=%s\n", "sixteen_chars_id");
    CHECK_INT(strlen(line("dmesg -tx", worst)), 15 + 18 + 160);
    char tiny[24];
    for (size_t n = 1; n < sizeof(tiny); n++) {
        memset(tiny, 'z', sizeof(tiny));
        CHECK_INT(dmesg_format(&o, ej, strlen(ej), tiny, n), n - 1);
        CHECK(tiny[n - 1] == '\0' && tiny[n] == 'z');
    }

    refused("dmesg -c", "-c is not supported");
    refused("dmesg -C", "-C is not supported");
    refused("dmesg -n 1", "-n is not supported");
    refused("dmesg -T", "-T is not supported");
    refused("dmesg -tH", "-H is not supported");
    refused("dmesg --follow", "--follow is not supported");
    refused("dmesg -l foo", "unknown level 'foo'");
    refused("dmesg -l", "unknown level ''");
    refused("dmesg -r -t", "-r cannot be combined with -t");
    refused("dmesg -rx", "-r cannot be combined with -x");
    refused("dmesg file", DMESG_USAGE);
    return t_report("test_dmesg_cli");
}
