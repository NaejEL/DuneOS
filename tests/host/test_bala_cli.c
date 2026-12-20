/*
 * test_bala_cli.c — `bala probe` (apps/user/bala/bala_cli.c) over a stubbed hardware
 * layer: it reports, and every motor write on every path is the zero frame.
 */
#include "bala_cli.h"
#include "tassert.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    int who_rc, imu_rc, base_rc;
    uint8_t who;
    int motor_writes, nonzero_writes;
    int imu_reads, base_reads;
    uint32_t clock_us, step_us;
    unsigned slept_ms;
    char lines[64][160];
    int nlines;
} fake_t;

static int f_who(void *c, uint8_t *w) { fake_t *f = c; *w = f->who; return f->who_rc; }
static int f_imu(void *c, float a[3], float g[3])
{
    fake_t *f = c;
    f->imu_reads++;
    if (f->imu_rc) return f->imu_rc;
    a[0] = 0.0f; a[1] = -2.55f; a[2] = 9.47f;
    g[0] = 0.1f; g[1] = 0.0f; g[2] = 0.2f;
    return 0;
}
static int f_base(void *c, int *e0, int *e1)
{
    fake_t *f = c;
    f->base_reads++;
    if (f->base_rc) return f->base_rc;
    *e0 = -3; *e1 = 3;
    return 0;
}
static int f_motors(void *c, int m0, int m1)
{
    fake_t *f = c;
    f->motor_writes++;
    if (m0 || m1) f->nonzero_writes++;
    return 0;
}
static uint32_t f_now(void *c) { fake_t *f = c; f->clock_us += f->step_us; return f->clock_us; }
static void f_sleep(void *c, unsigned ms) { fake_t *f = c; f->slept_ms += ms; }

static void out(void *c, const char *line)
{
    fake_t *f = c;
    if (f->nlines < 64) snprintf(f->lines[f->nlines++], sizeof(f->lines[0]), "%s", line);
}

static bala_hw_ops_t ops(fake_t *f)
{
    bala_hw_ops_t o = { f, f_who, f_imu, f_base, f_motors, f_now, f_sleep };
    return o;
}

static fake_t healthy(void)
{
    fake_t f;
    memset(&f, 0, sizeof(f));
    f.who = 0x71;
    f.step_us = 250;
    return f;
}

static int has_line(const fake_t *f, const char *prefix)
{
    for (int i = 0; i < f->nlines; i++)
        if (!strncmp(f->lines[i], prefix, strlen(prefix))) return 1;
    return 0;
}

static void test_is_probe(void)
{
    char *a[] = { "bala", "probe" };
    char *b[] = { "bala" };
    char *c[] = { "bala", "enable" };
    CHECK(bala_cli_is_probe(2, a));
    CHECK(!bala_cli_is_probe(1, b));
    CHECK(!bala_cli_is_probe(2, c));
}

static void test_reports_both_ok(void)
{
    fake_t f = healthy();
    bala_hw_ops_t o = ops(&f);
    bala_frame_t fr = bala_frame_default();
    char *argv[] = { "bala", "probe" };
    CHECK_INT(bala_cli_probe(&o, &fr, 2, argv, out, &f), 0);
    CHECK(has_line(&f, "imu: who=0x71 ok"));
    CHECK(has_line(&f, "base: ok"));
    CHECK(f.motor_writes >= 1);
    CHECK_INT(f.nonzero_writes, 0);
}

static void test_reports_missing_parts(void)
{
    fake_t f = healthy();
    f.who_rc = -ENODEV;
    f.who = 0x00;
    f.base_rc = -EIO;
    bala_hw_ops_t o = ops(&f);
    bala_frame_t fr = bala_frame_default();
    char *argv[] = { "bala", "probe" };
    CHECK_INT(bala_cli_probe(&o, &fr, 2, argv, out, &f), 1);
    CHECK(has_line(&f, "imu: who=0x00 missing"));
    CHECK(has_line(&f, "base: missing"));
    CHECK(f.motor_writes >= 1);
    CHECK_INT(f.nonzero_writes, 0);
}

static void test_watch_prints_one_line_per_100ms(void)
{
    fake_t f = healthy();
    bala_hw_ops_t o = ops(&f);
    bala_frame_t fr = bala_frame_default();
    char *argv[] = { "bala", "probe", "--watch", "2" };
    CHECK_INT(bala_cli_probe(&o, &fr, 4, argv, out, &f), 0);
    int watch_lines = 0;
    for (int i = 0; i < f.nlines; i++)
        if (!strncmp(f.lines[i], "a=", 2)) watch_lines++;
    CHECK_INT(watch_lines, 20);
    CHECK_INT(f.slept_ms, 2000);
    CHECK(strstr(f.lines[f.nlines - 1], "e0=-60 e1=60") != NULL);
    CHECK(strstr(f.lines[f.nlines - 1], "tilt=") != NULL && strstr(f.lines[f.nlines - 1], "hdg=") != NULL);
    CHECK_INT(f.nonzero_writes, 0);
    CHECK(f.motor_writes >= 1);
}

static void test_timing_reports_mean_and_max(void)
{
    fake_t f = healthy();
    f.step_us = 500;
    bala_hw_ops_t o = ops(&f);
    bala_frame_t fr = bala_frame_default();
    char *argv[] = { "bala", "probe", "--timing", "10" };
    CHECK_INT(bala_cli_probe(&o, &fr, 4, argv, out, &f), 0);
    CHECK(has_line(&f, "cycle_us mean=500 max=500"));
    CHECK_INT(f.imu_reads, 10);
    CHECK_INT(f.nonzero_writes, 0);
}

static void test_bad_arguments_still_zero_the_motors(void)
{
    static char *bad[][5] = {
        { "bala", "probe", "--watch" },
        { "bala", "probe", "--watch", "0" },
        { "bala", "probe", "--watch", "x" },
        { "bala", "probe", "--timing", "-3" },
        { "bala", "probe", "--enable" },
        { "bala", "probe", "--watch", "100000" },
    };
    static const int argcs[] = { 3, 4, 4, 4, 3, 4 };
    for (int i = 0; i < 6; i++) {
        fake_t f = healthy();
        bala_hw_ops_t o = ops(&f);
        bala_frame_t fr = bala_frame_default();
        CHECK_INT(bala_cli_probe(&o, &fr, argcs[i], bad[i], out, &f), 2);
        CHECK(has_line(&f, "usage:"));
        CHECK(f.motor_writes >= 1);
        CHECK_INT(f.nonzero_writes, 0);
    }
}

static void test_imu_error_during_watch(void)
{
    fake_t f = healthy();
    f.imu_rc = -EIO;
    bala_hw_ops_t o = ops(&f);
    bala_frame_t fr = bala_frame_default();
    char *argv[] = { "bala", "probe", "--watch", "1" };
    CHECK_INT(bala_cli_probe(&o, &fr, 4, argv, out, &f), 0);
    CHECK(strstr(f.lines[f.nlines - 1], "imu=err") != NULL);
    CHECK_INT(f.nonzero_writes, 0);
}

static void test_remote_args(void)
{
    bool remote = false;
    int port = 0;
    char *none[] = { "bala" };
    CHECK_INT(bala_cli_remote_args(1, none, &remote, &port), 1);
    CHECK(!remote && port == 0);

    char *plain[] = { "bala", "--remote" };
    CHECK_INT(bala_cli_remote_args(2, plain, &remote, &port), 0);
    CHECK(remote && port == 0);

    remote = false;
    char *with_port[] = { "bala", "--remote", "--port", "8080" };
    CHECK_INT(bala_cli_remote_args(4, with_port, &remote, &port), 0);
    CHECK(remote);
    CHECK_INT(port, 8080);

    char *edge_lo[] = { "bala", "--remote", "--port", "1" };
    char *edge_hi[] = { "bala", "--remote", "--port", "65535" };
    CHECK_INT(bala_cli_remote_args(4, edge_lo, &remote, &port), 0);
    CHECK_INT(port, 1);
    CHECK_INT(bala_cli_remote_args(4, edge_hi, &remote, &port), 0);
    CHECK_INT(port, 65535);
}

static void test_remote_args_refuse_everything_else(void)
{
    bool remote = false;
    int port = 0;
    char *bad[][5] = {
        { "bala", "--remote", "enable" },
        { "bala", "--remote", "--enable" },
        { "bala", "--motors" },
        { "bala", "--port", "80" },
        { "bala", "--remote", "--port" },
        { "bala", "--remote", "--port", "0" },
        { "bala", "--remote", "--port", "65536" },
        { "bala", "--remote", "--port", "abc" },
        { "bala", "--remote", "--port", "80", "extra" },
        { "bala", "enable" },
    };
    const int argcs[] = { 3, 3, 2, 3, 3, 4, 4, 4, 5, 2 };
    for (size_t i = 0; i < sizeof(argcs) / sizeof(argcs[0]); i++) {
        remote = false;
        port = 0;
        CHECK_INT(bala_cli_remote_args(argcs[i], bad[i], &remote, &port), -EINVAL);
        CHECK(!remote && port == 0);
    }
}

int main(void)
{
    test_is_probe();
    test_reports_both_ok();
    test_reports_missing_parts();
    test_watch_prints_one_line_per_100ms();
    test_timing_reports_mean_and_max();
    test_bad_arguments_still_zero_the_motors();
    test_imu_error_during_watch();
    test_remote_args();
    test_remote_args_refuse_everything_else();
    return t_report("test_bala_cli");
}
