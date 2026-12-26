/*
 * gpioinfo, gpioget and gpioset, from the shipped apps/system/bin/gpioget/gpiotools_impl.h, over a
 * stub of the GPIO v2 calls. The texts follow libgpiod v2's tools (gpioget prints all values on
 * one line, "4"=inactive "5"=active; --numeric prints 1 or 0 separated by spaces; gpioinfo pads
 * the line name to 16 columns and, for lines asked by offset, starts the row with the chip name
 * and the offset; gpioset without -t0 holds the lines).
 *
 * Upstream: the formats are those read from libgpiod v2.2.4 (tools/gpioget.c, gpioset.c, gpioinfo.c,
 * tools-common.c): gpioget prints `"4"=active "5"=inactive` on one line, --numeric prints `1 0`;
 * a gpioinfo row is `\tline %3u:\t%-16s\t` then input or output, active-low, bias=..., and
 * consumer="..." when the line is used; asked by offset a row starts `chip offset`; gpioset -t0
 * returns at once and without it holds the lines. A failure prints `prog: message` and ends with 1.
 * Differences DuneOS names in each README: the kernel cannot name the program using a line, so a
 * used line prints consumer="unknown" (libgpiod prints the real name, or "kernel"), `-b as-is`
 * is accepted, `true` and `false` are not values, options may also follow the lines.
 */
#include <errno.h>
#include <string.h>

#include "gpiotools_impl.h"
#include "tassert.h"

static char g_out[2048], g_err[2048];
static int  g_requests, g_holds, g_opens, g_closes;
static char g_opened[24];
static uint32_t g_off[GPIOT_MAX_LINES];
static unsigned g_n;
static uint64_t g_flags, g_values, g_mask;
static uint64_t g_bits;
static int g_request_rc;
static int g_chips_present = 1;     /* gpiochip0 .. gpiochip(N-1) open */

static int s_open(void *c, const char *path)
{
    (void)c;
    if (path[strlen(path) - 1] - '0' >= g_chips_present) return -ENOENT;
    snprintf(g_opened, sizeof g_opened, "%s", path);
    g_opens++;
    return 10 + (path[strlen(path) - 1] - '0');
}

static int s_chip_info(void *c, int chip, struct gpiochip_info *i)
{
    (void)c;
    memset(i, 0, sizeof *i);
    snprintf(i->name, sizeof i->name, "gpiochip%d", chip - 10);
    i->lines = 6;
    return 0;
}

static int s_line_info(void *c, int chip, unsigned off, struct gpio_v2_line_info *i)
{
    (void)c; (void)chip;
    i->offset = off;
    i->flags = off == 1 ? GPIO_V2_LINE_FLAG_OUTPUT | GPIO_V2_LINE_FLAG_USED
             : off == 2 ? GPIO_V2_LINE_FLAG_INPUT | GPIO_V2_LINE_FLAG_BIAS_PULL_UP | GPIO_V2_LINE_FLAG_ACTIVE_LOW
                        : GPIO_V2_LINE_FLAG_INPUT;
    return 0;
}

static int s_request(void *c, int chip, const uint32_t *off, unsigned n, uint64_t flags, uint64_t values)
{
    (void)c; (void)chip;
    g_requests++;
    if (g_request_rc) return g_request_rc;
    memcpy(g_off, off, n * sizeof *off);
    g_n = n;
    g_flags = flags;
    g_values = values;
    return 50;
}

static int s_get(void *c, int line, uint64_t mask, uint64_t *bits)
{
    (void)c; (void)line;
    g_mask = mask;
    *bits = g_bits;
    return 0;
}

static void s_hold(void *c) { (void)c; g_holds++; }
static void s_close(void *c, int h) { (void)c; (void)h; g_closes++; }
static void s_out(void *c, const char *t) { (void)c; strcat(g_out, t); }
static void s_err(void *c, const char *t) { (void)c; strcat(g_err, t); }

static const gpiot_io_t IO = { s_open, s_chip_info, s_line_info, s_request, s_get, s_hold, s_close,
                               s_out, s_err, NULL };

static void reset(void)
{
    g_out[0] = g_err[0] = '\0';
    g_requests = g_holds = g_opens = g_closes = 0;
    g_opened[0] = '\0';
    g_n = 0;
    g_flags = g_values = g_mask = 0;
    g_request_rc = 0;
    g_chips_present = 1;
}

#define RUN(fn, ...) ({ char *_a[] = { __VA_ARGS__ }; reset(); fn((int)(sizeof _a / sizeof _a[0]), _a, &IO); })

static void test_gpioget_forms(void)
{
    g_bits = 0x1;
    CHECK_INT(RUN(gpioget_main, "gpioget", "-c", "gpiochip0", "4"), 0);
    CHECK_STR(g_out, "\"4\"=active\n");
    CHECK_STR(g_opened, "/dev/gpiochip0");
    CHECK_INT(g_flags, GPIO_V2_LINE_FLAG_INPUT);
    CHECK_INT(g_values, 0);
    CHECK_INT(g_closes, 2);

    g_bits = 0x2;
    CHECK_INT(RUN(gpioget_main, "gpioget", "-c", "0", "4", "5", "6"), 0);
    CHECK_STR(g_out, "\"4\"=inactive \"5\"=active \"6\"=inactive\n");
    CHECK_INT(g_n, 3);
    CHECK_INT(g_off[0], 4); CHECK_INT(g_off[1], 5); CHECK_INT(g_off[2], 6);
    CHECK_INT(g_mask, 7);
    CHECK_INT(g_requests, 1);

    g_bits = 0x5;
    CHECK_INT(RUN(gpioget_main, "gpioget", "--numeric", "-c", "/dev/gpiochip0", "7", "8", "9"), 0);
    CHECK_STR(g_out, "1 0 1\n");
    CHECK_STR(g_opened, "/dev/gpiochip0");

    CHECK_INT(RUN(gpioget_main, "gpioget", "-cgpiochip0", "4"), 0);
    CHECK_INT(RUN(gpioget_main, "gpioget", "-lac", "gpiochip0", "4"), 0);
    CHECK_INT(g_flags, GPIO_V2_LINE_FLAG_ACTIVE_LOW);

    CHECK_INT(RUN(gpioget_main, "gpioget", "--chip=gpiochip0", "4"), 1);
    CHECK_STR(g_err, "gpioget: option --chip=gpiochip0 is not supported\n");
    CHECK_INT(g_requests, 0);
    g_bits = 0;
}

static void test_gpioget_flags(void)
{
    RUN(gpioget_main, "gpioget", "-a", "-c", "gpiochip0", "4");
    CHECK_INT(g_flags & (GPIO_V2_LINE_FLAG_INPUT | GPIO_V2_LINE_FLAG_OUTPUT), 0);
    CHECK_INT(g_requests, 1);

    RUN(gpioget_main, "gpioget", "-b", "pull-up", "-c", "gpiochip0", "4");
    CHECK_INT(g_flags, GPIO_V2_LINE_FLAG_INPUT | GPIO_V2_LINE_FLAG_BIAS_PULL_UP);
    RUN(gpioget_main, "gpioget", "-b", "pull-down", "-c", "gpiochip0", "4");
    CHECK_INT(g_flags, GPIO_V2_LINE_FLAG_INPUT | GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN);
    RUN(gpioget_main, "gpioget", "-b", "disabled", "-c", "gpiochip0", "4");
    CHECK_INT(g_flags, GPIO_V2_LINE_FLAG_INPUT | GPIO_V2_LINE_FLAG_BIAS_DISABLED);
    RUN(gpioget_main, "gpioget", "-b", "as-is", "-l", "-c", "gpiochip0", "4");
    CHECK_INT(g_flags, GPIO_V2_LINE_FLAG_INPUT | GPIO_V2_LINE_FLAG_ACTIVE_LOW);

    CHECK_INT(RUN(gpioget_main, "gpioget", "-b", "weird", "-c", "gpiochip0", "4"), 1);
    CHECK(strstr(g_err, "weird") != NULL);
    CHECK_INT(g_requests, 0);
}

static void test_gpioget_refusals(void)
{
    CHECK_INT(RUN(gpioget_main, "gpioget", "4"), 1);
    CHECK(strstr(g_err, "-c CHIP") != NULL);
    CHECK_INT(g_requests, 0);
    CHECK_INT(g_opens, 0);

    CHECK_INT(RUN(gpioget_main, "gpioget", "-c", "gpiochip0"), 1);
    CHECK(strstr(g_err, "usage") != NULL);

    CHECK_INT(RUN(gpioget_main, "gpioget", "-x", "-c", "gpiochip0", "4"), 1);
    CHECK_STR(g_err, "gpioget: option -x is not supported\n");
    CHECK_INT(g_requests, 0);

    CHECK_INT(RUN(gpioget_main, "gpioget", "--debounce-period", "1", "-c", "gpiochip0", "4"), 1);
    CHECK(strstr(g_err, "--debounce-period") != NULL);
    CHECK_INT(g_requests, 0);

    CHECK_INT(RUN(gpioget_main, "gpioget", "-t", "0", "-c", "gpiochip0", "4"), 1);
    CHECK(strstr(g_err, "-t") != NULL);

    CHECK_INT(RUN(gpioget_main, "gpioget", "-c", "gpiochip9", "4"), 1);
    CHECK(strstr(g_err, "gpiochip9") != NULL);
    CHECK_INT(g_requests, 0);

    CHECK_INT(RUN(gpioget_main, "gpioget", "-c", "gpiochip0", "four"), 1);
    CHECK(strstr(g_err, "four") != NULL);
    CHECK_INT(g_requests, 0);

    char *many[24] = { "gpioget", "-c", "gpiochip0" };
    for (int i = 0; i < 17; i++) many[3 + i] = "1";
    reset();
    CHECK_INT(gpioget_main(20, many, &IO), 1);
    CHECK_INT(g_requests, 0);

    g_request_rc = -EBUSY;
    char *busy[] = { "gpioget", "-c", "gpiochip0", "4" };
    g_out[0] = g_err[0] = '\0';
    CHECK_INT(gpioget_main(4, busy, &IO), 1);
    CHECK(strstr(g_err, "Device or resource busy") != NULL);
    CHECK_STR(g_out, "");
}

static void test_options_after_the_lines(void)
{
    g_bits = 0x1;
    CHECK_INT(RUN(gpioget_main, "gpioget", "4", "-c", "gpiochip0"), 0);
    CHECK_STR(g_out, "\"4\"=active\n");
    CHECK_STR(g_opened, "/dev/gpiochip0");

    CHECK_INT(RUN(gpioget_main, "gpioget", "4", "-b", "pull-up", "5", "-c", "gpiochip0", "6"), 0);
    CHECK_INT(g_n, 3);
    CHECK_INT(g_off[0], 4); CHECK_INT(g_off[1], 5); CHECK_INT(g_off[2], 6);
    CHECK(g_flags & GPIO_V2_LINE_FLAG_BIAS_PULL_UP);

    CHECK_INT(RUN(gpioget_main, "gpioget", "-c", "gpiochip0", "--", "4", "-x"), 1);
    CHECK(strstr(g_err, "-x") != NULL);

    CHECK_INT(RUN(gpioset_main, "gpioset", "4=1", "-t0", "-c", "gpiochip0"), 0);
    CHECK_INT(g_n, 1);
    CHECK_INT(g_off[0], 4);

    CHECK_INT(RUN(gpioget_main, "gpioget", "4", "-x", "-c", "gpiochip0"), 1);
    CHECK_STR(g_err, "gpioget: option -x is not supported\n");
}

static void test_gpioset(void)
{
    CHECK_INT(RUN(gpioset_main, "gpioset", "-t0", "-c", "gpiochip0", "4=1"), 0);
    CHECK_INT(g_requests, 1);
    CHECK_INT(g_n, 1);
    CHECK_INT(g_off[0], 4);
    CHECK_INT(g_flags, GPIO_V2_LINE_FLAG_OUTPUT);
    CHECK_INT(g_values, 1);
    CHECK_INT(g_holds, 0);
    CHECK_STR(g_out, "");

    CHECK_INT(RUN(gpioset_main, "gpioset", "-t0", "-c", "0", "4=1", "5=0"), 0);
    CHECK_INT(g_requests, 1);
    CHECK_INT(g_n, 2);
    CHECK_INT(g_off[0], 4); CHECK_INT(g_off[1], 5);
    CHECK_INT(g_values, 1);

    CHECK_INT(RUN(gpioset_main, "gpioset", "-t0", "-c", "/dev/gpiochip0", "5=active", "6=on", "7=off", "8=inactive"), 0);
    CHECK_INT(g_values, 3);

    CHECK_INT(RUN(gpioset_main, "gpioset", "-t", "0", "-c", "gpiochip0", "4=0"), 0);
    CHECK_INT(g_holds, 0);
    CHECK_INT(RUN(gpioset_main, "gpioset", "--toggle", "0", "-c", "gpiochip0", "4=0"), 1);
    CHECK_INT(g_requests, 0);

    CHECK_INT(RUN(gpioset_main, "gpioset", "-c", "gpiochip0", "4=1"), 0);
    CHECK_INT(g_requests, 1);
    CHECK_INT(g_holds, 1);

    RUN(gpioset_main, "gpioset", "-t0", "-b", "pull-up", "-l", "-c", "gpiochip0", "4=1");
    CHECK_INT(g_flags, GPIO_V2_LINE_FLAG_OUTPUT | GPIO_V2_LINE_FLAG_BIAS_PULL_UP | GPIO_V2_LINE_FLAG_ACTIVE_LOW);
}

static void test_gpioset_refusals(void)
{
    CHECK_INT(RUN(gpioset_main, "gpioset", "gpiochip0", "4=1"), 1);
    CHECK(strstr(g_err, "-c CHIP") != NULL);
    CHECK_INT(g_requests, 0);

    CHECK_INT(RUN(gpioset_main, "gpioset", "-c", "gpiochip0", "gpiochip0", "4=1"), 1);
    CHECK(strstr(g_err, "invalid line=value 'gpiochip0'") != NULL);
    CHECK_INT(g_requests, 0);
    CHECK_INT(g_holds, 0);

    CHECK_INT(RUN(gpioset_main, "gpioset", "-t0", "-c", "gpiochip0", "4=2"), 1);
    CHECK(strstr(g_err, "invalid line value '2'") != NULL);
    CHECK_INT(RUN(gpioset_main, "gpioset", "-t0", "-c", "gpiochip0", "x=1"), 1);
    CHECK_INT(g_requests, 0);
    CHECK_INT(RUN(gpioset_main, "gpioset", "-t0", "-c", "gpiochip0"), 1);
    CHECK_INT(g_requests, 0);

    CHECK_INT(RUN(gpioset_main, "gpioset", "-t", "500", "-c", "gpiochip0", "4=1"), 1);
    CHECK(strstr(g_err, "-t") != NULL);
    CHECK_INT(g_requests, 0);
    CHECK_INT(g_holds, 0);

    CHECK_INT(RUN(gpioset_main, "gpioset", "-a", "-c", "gpiochip0", "4=1"), 1);
    CHECK_STR(g_err, "gpioset: option -a is not supported\n");
    CHECK_INT(RUN(gpioset_main, "gpioset", "--numeric", "-c", "gpiochip0", "4=1"), 1);
    CHECK_INT(g_requests, 0);
    CHECK_INT(RUN(gpioset_main, "gpioset", "-i", "-c", "gpiochip0", "4=1"), 1);
    CHECK_INT(g_requests, 0);

    g_request_rc = -EBUSY;
    char *busy[] = { "gpioset", "-t0", "-c", "gpiochip0", "4=1" };
    g_err[0] = '\0';
    CHECK_INT(gpioset_main(5, busy, &IO), 1);
    CHECK_INT(g_holds, 0);
}

static void test_names_are_looked_up_in_their_own_table(void)
{
    char *bad[] = { "disabled", "as-is", "pull-up", "pull-down", "high", "", "10", "yes" };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        char pair[32];
        snprintf(pair, sizeof pair, "4=%s", bad[i]);
        CHECK_INT(RUN(gpioset_main, "gpioset", "-t0", "-c", "gpiochip0", pair), 1);
        CHECK(strstr(g_err, "invalid line value") != NULL);
        CHECK_INT(g_requests, 0);
    }
    CHECK_INT(RUN(gpioset_main, "gpioset", "-t0", "-c", "gpiochip0", "4=on", "5=off", "6=active", "7=inactive"), 0);
    CHECK_INT(g_requests, 1);
    CHECK_INT((int)g_values, 5);

    char *badbias[] = { "high", "pull", "", "as-is2", "pull-upx", "disable" };
    for (unsigned i = 0; i < sizeof badbias / sizeof badbias[0]; i++) {
        CHECK_INT(RUN(gpioset_main, "gpioset", "-b", badbias[i], "-t0", "-c", "gpiochip0", "4=1"), 1);
        CHECK(strstr(g_err, "invalid bias") != NULL);
        CHECK_INT(RUN(gpioget_main, "gpioget", "-b", badbias[i], "-c", "gpiochip0", "4"), 1);
        CHECK_INT(g_requests, 0);
    }
    char *good[] = { "as-is", "pull-up", "pull-down", "disabled" };
    for (unsigned i = 0; i < 4; i++)
        CHECK_INT(RUN(gpioget_main, "gpioget", "-b", good[i], "-c", "gpiochip0", "4"), 0);
}

static void test_a_line_named_twice_is_refused(void)
{
    CHECK_INT(RUN(gpioset_main, "gpioset", "-t0", "-c", "gpiochip0", "4=1", "4=0"), 1);
    CHECK(strstr(g_err, "unable to request lines") != NULL);
    CHECK_INT(g_requests, 0);
    CHECK_INT(RUN(gpioget_main, "gpioget", "-c", "gpiochip0", "4", "5", "4"), 1);
    CHECK_INT(g_requests, 0);
}

static void test_gpioinfo(void)
{
    CHECK_INT(RUN(gpioinfo_main, "gpioinfo", "-c", "gpiochip0"), 0);
    CHECK(strncmp(g_out, "gpiochip0 - 6 lines:\n", 21) == 0);
    CHECK(strstr(g_out, "\tline   0:\tunnamed         \tinput\n") != NULL);
    CHECK(strstr(g_out, "\tline   1:\tunnamed         \toutput consumer=\"unknown\"\n") != NULL);
    CHECK(strstr(g_out, "\tline   2:\tunnamed         \tinput active-low bias=pull-up\n") != NULL);
    CHECK(strstr(g_out, "\tline   5:\tunnamed         \tinput\n") != NULL);
    CHECK_INT(g_requests, 0);

    CHECK_INT(RUN(gpioinfo_main, "gpioinfo", "-c", "0", "2", "1"), 0);
    CHECK_STR(g_out,
              "gpiochip0 2\tunnamed         \tinput active-low bias=pull-up\n"
              "gpiochip0 1\tunnamed         \toutput consumer=\"unknown\"\n");

    CHECK_INT(RUN(gpioinfo_main, "gpioinfo", "-c", "/dev/gpiochip0", "9"), 1);
    CHECK(strstr(g_err, "out of range") != NULL);

    CHECK_INT(RUN(gpioinfo_main, "gpioinfo"), 0);
    CHECK(strncmp(g_out, "gpiochip0 - 6 lines:\n", 21) == 0);

    reset();
    g_chips_present = 0;
    char *none[] = { "gpioinfo" };
    CHECK_INT(gpioinfo_main(1, none, &IO), 1);

    CHECK_INT(RUN(gpioinfo_main, "gpioinfo", "-a"), 1);
    CHECK_STR(g_err, "gpioinfo: option -a is not supported\n");
    CHECK_INT(RUN(gpioinfo_main, "gpioinfo", "-c", "gpiochip7"), 1);
}

static void test_chip_path(void)
{
    char p[24];
    CHECK_INT(gpiot_chip_path("gpiochip0", p), 0); CHECK_STR(p, "/dev/gpiochip0");
    CHECK_INT(gpiot_chip_path("1", p), 0);         CHECK_STR(p, "/dev/gpiochip1");
    CHECK_INT(gpiot_chip_path("/dev/gpiochip2", p), 0); CHECK_STR(p, "/dev/gpiochip2");
    CHECK_INT(gpiot_chip_path("", p), -EINVAL);
    CHECK_INT(gpiot_chip_path("gpiochip", p), -EINVAL);
    CHECK_INT(gpiot_chip_path("gpiochip12", p), -EINVAL);
    CHECK_INT(gpiot_chip_path("x", p), -EINVAL);
    CHECK_INT(gpiot_chip_path("/dev/null", p), -EINVAL);
}

int main(void)
{
    test_gpioget_forms();
    test_gpioget_flags();
    test_gpioget_refusals();
    test_options_after_the_lines();
    test_gpioset();
    test_gpioset_refusals();
    test_names_are_looked_up_in_their_own_table();
    test_a_line_named_twice_is_refused();
    test_gpioinfo();
    test_chip_path();
    return t_report("test_gpio_tools");
}
