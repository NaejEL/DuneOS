/*
 * test_bala_cli.c — `bala probe` (apps/user/bala/bala_cli.c) over a stubbed hardware
 * layer: it reports, and every motor write on every path is the zero frame.
 */
#include "bala_cli.h"
#include "bala_led_cli.h"
#include "duneos/imu.h"
#include "duneos/m5bala.h"
#include "tassert.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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
    bool remote = false, off = false;
    int port = 0;
    char *none[] = { "bala" };
    CHECK_INT(bala_cli_remote_args(1, none, &remote, &port, &off), 1);
    CHECK(!remote && port == 0 && !off);

    char *plain[] = { "bala", "--remote" };
    CHECK_INT(bala_cli_remote_args(2, plain, &remote, &port, &off), 0);
    CHECK(remote && port == 0 && !off);

    remote = false;
    char *with_port[] = { "bala", "--remote", "--port", "8080" };
    CHECK_INT(bala_cli_remote_args(4, with_port, &remote, &port, &off), 0);
    CHECK(remote && !off);
    CHECK_INT(port, 8080);

    char *edge_lo[] = { "bala", "--remote", "--port", "1" };
    char *edge_hi[] = { "bala", "--remote", "--port", "65535" };
    CHECK_INT(bala_cli_remote_args(4, edge_lo, &remote, &port, &off), 0);
    CHECK_INT(port, 1);
    CHECK_INT(bala_cli_remote_args(4, edge_hi, &remote, &port, &off), 0);
    CHECK_INT(port, 65535);
}

static void test_motors_off_flag(void)
{
    bool remote = false, off = false;
    int port = 0;
    char *alone[] = { "bala", "--motors-off" };
    CHECK_INT(bala_cli_remote_args(2, alone, &remote, &port, &off), 0);
    CHECK(off && !remote);

    off = false;
    char *with_remote[] = { "bala", "--motors-off", "--remote" };
    CHECK_INT(bala_cli_remote_args(3, with_remote, &remote, &port, &off), 0);
    CHECK(off && remote);

    off = remote = false;
    char *with_port[] = { "bala", "--motors-off", "--remote", "--port", "8080" };
    CHECK_INT(bala_cli_remote_args(5, with_port, &remote, &port, &off), 0);
    CHECK(off && remote);
    CHECK_INT(port, 8080);

    /* motors-off alone or in front only: the flag is not accepted behind the remote's arguments */
    char *behind[] = { "bala", "--remote", "--motors-off" };
    off = remote = false;
    CHECK_INT(bala_cli_remote_args(3, behind, &remote, &port, &off), -EINVAL);
    CHECK(!off && !remote);
    char *twice[] = { "bala", "--motors-off", "--motors-off" };
    CHECK_INT(bala_cli_remote_args(3, twice, &remote, &port, &off), -EINVAL);
    char *port_only[] = { "bala", "--motors-off", "--port", "80" };
    CHECK_INT(bala_cli_remote_args(4, port_only, &remote, &port, &off), -EINVAL);
}

static void test_remote_args_refuse_everything_else(void)
{
    bool remote = false, off = false;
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
        remote = off = false;
        port = 0;
        CHECK_INT(bala_cli_remote_args(argcs[i], bad[i], &remote, &port, &off), -EINVAL);
        CHECK(!remote && port == 0 && !off);
    }
}

/* ---- LED-02: bala_leds demo / watch ------------------------------------------------ */

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static int  g_zero_writes, g_nonzero_writes, g_stops;
static char g_first_event, g_last_event;

static void note(char ev)
{
    if (!g_first_event) g_first_event = ev;
    g_last_event = ev;
}

int imu_calibrate_gyro_stoppable(imu_t *d, unsigned n, unsigned period_us, float max_p2p_rads,
                                 int (*stop)(void *ctx), void *ctx)
{
    (void)d; (void)n; (void)period_us; (void)max_p2p_rads; (void)stop; (void)ctx;
    return 0;
}

int imu_open(imu_t *d, const imu_config_t *cfg)
{
    (void)d; (void)cfg;
    return 0;
}

void imu_close(imu_t *d)
{
    (void)d;
}

int m5bala_probe(int fd)
{
    (void)fd;
    return 0;
}

int imu_read(imu_t *d, imu_sample_t *out)
{
    (void)d;
    memset(out, 0, sizeof(*out));
    out->accel[2] = 9.80665f;
    return 0;
}

int m5bala_set_motors(int fd, int m0, int m1)
{
    (void)fd;
    pthread_mutex_lock(&g_mu);
    if (m0 || m1) { g_nonzero_writes++; note('m'); } else { g_zero_writes++; note('z'); }
    pthread_mutex_unlock(&g_mu);
    return 0;
}

int m5bala_read_counts(int fd, int *e0, int *e1)
{
    (void)fd;
    *e0 = *e1 = 0;
    return 0;
}

int m5bala_stop(int fd)
{
    (void)fd;
    pthread_mutex_lock(&g_mu);
    g_stops++;
    note('s');
    pthread_mutex_unlock(&g_mu);
    return 0;
}

typedef struct {
    uint32_t now;
    unsigned slept;
} clock_fake_t;

static uint32_t c_now(void *c) { return ((clock_fake_t *)c)->now; }
static void c_sleep(void *c, unsigned ms) { clock_fake_t *k = c; k->now += ms; k->slept += ms; }

static int g_pipe[2];
static duneos_ledstrip_info_t g_info = { 10, 1, 0, 255, 255, 100, 10 };

static int pipe_open(const char *path, int *fd, duneos_ledstrip_info_t *info)
{
    (void)path;
    *fd = g_pipe[1];
    *info = g_info;
    return 0;
}

static long drain_pipe(void)
{
    char buf[4096];
    long total = 0, n;
    while ((n = read(g_pipe[0], buf, sizeof(buf))) > 0) total += n;
    return total;
}

static void reset_leds(void)
{
    g_zero_writes = g_nonzero_writes = g_stops = 0;
    g_first_event = g_last_event = 0;
    if (g_pipe[0] > 0) close(g_pipe[0]);
    CHECK_INT(pipe(g_pipe), 0);
    fcntl(g_pipe[0], F_SETFL, O_NONBLOCK);
}

static bala_led_cli_t cli_ctx(bala_led_dev_t *dev)
{
    bala_led_cli_t c;
    memset(&c, 0, sizeof(c));
    c.geom = (bala_led_geom_t){ 2, { { 0, 5, 0 }, { 5, 5, 1 } } };
    c.accent = bala_led_color(0x7aa2f7);
    c.back = bala_led_backward(0x7aa2f7);
    c.fg = bala_led_color(0xe5e7eb);
    c.dev = dev;
    return c;
}

static bala_led_dev_t *strip_dev(void)
{
    bala_led_dev_t *d = malloc(sizeof(*d));
    bala_led_geom_t g = { 2, { { 0, 5, 0 }, { 5, 5, 1 } } };
    bala_led_dev_init(d, &g, true, 40, pipe_open, "/dev/ledstrip0");
    return d;
}

static void frame_expect(const bala_led_geom_t *g, const bala_led_in_t *in, char *hex)
{
    bala_led_plan_t plan;
    bala_led_plan(g, in, &plan);
    uint32_t st[2][4] = { { 0 }, { 0 } };
    void *state[2] = { st[0], st[1] };
    led_rgb16_t frame[10];
    uint8_t bytes[30];
    memset(frame, 0, sizeof(frame));
    bala_led_render(&plan, 0, state, frame);
    led_output_nodither(frame, bytes, 10, 65535);
    for (int i = 0; i < 30; i++) sprintf(hex + 2 * i, "%02x", bytes[i]);
}

static void test_demo_walks_the_nine_states_and_three_markers(void)
{
    reset_leds();
    fake_t f = healthy();
    bala_led_cli_t c = cli_ctx(NULL);
    clock_fake_t clk = { 0, 0 };
    bala_led_clock_t ck = { &clk, c_now, c_sleep };
    char *argv[] = { "bala_leds", "demo", "--hold", "200" };
    CHECK_INT(bala_led_cli_demo(&c, &ck, 4, argv, out, &f), 0);
    CHECK_INT(f.nlines, 12);

    static const char *const state[12] = { "fault", "fallen", "wheel", "calib", "arming", "drive", "balance",
                                           "ready", "off", "balance", "balance", "balance" };
    static const char *const fx[12] = { "status", "status", "status", "breathe", "level", "level", "level",
                                        "breathe", "solid", "level", "level", "level" };
    static const char *const marker[12] = { "none", "none", "none", "none", "none", "none", "none", "none",
                                            "none", "battery", "lost", "driver" };
    led_palette16_t pal;
    bala_led_gauge_palette(&pal);
    for (int i = 0; i < 12; i++) {
        bala_led_in_t in;
        memset(&in, 0, sizeof(in));
        in.mode = BALA_IDLE;
        in.accent = c.accent;
        in.accent_back = c.back;
        in.fg = c.fg;
        in.gauge_pal = &pal;
        switch (i) {
        case 0: in.mode = BALA_FAULT; in.fault = BALA_FAULT_DT; break;
        case 1: in.mode = BALA_FALLEN; break;
        case 2: in.wheel_busy = true; break;
        case 3: in.mode = BALA_CALIB; break;
        case 4: in.mode = BALA_ARMING; in.arm_frac = 0.5f; break;
        case 5: in.mode = BALA_RUN; in.ref_speed = 0.6f; break;
        case 6: in.mode = BALA_RUN; in.lean_deg = 5.0f; break;
        case 7: in.motors_on = true; break;
        case 8: break;
        case 9: in.mode = BALA_RUN; in.battery_valid = true; in.battery_percent = 20; in.battery_discharging = true; break;
        case 10: in.mode = BALA_RUN; in.remote = BALA_LED_REMOTE_LOST; break;
        default: in.mode = BALA_RUN; in.remote = BALA_LED_REMOTE_DRIVER; break;
        }
        char hex[61], want[160];
        frame_expect(&c.geom, &in, hex);
        snprintf(want, sizeof(want), "led state=%s fx=%s marker=%s frame=%s", state[i], fx[i], marker[i], hex);
        CHECK_STR(f.lines[i], want);
        CHECK_INT((int)strlen(strstr(f.lines[i], "frame=") + 6), 60);
    }
    CHECK_INT(g_stops + g_zero_writes + g_nonzero_writes, 0);
    CHECK_INT(clk.slept, 0);
}

static void test_demo_lights_the_strip_for_each_hold(void)
{
    reset_leds();
    fake_t f = healthy();
    bala_led_dev_t *d = strip_dev();
    bala_led_cli_t c = cli_ctx(d);
    clock_fake_t clk = { 1000, 0 };
    bala_led_clock_t ck = { &clk, c_now, c_sleep };
    char *argv[] = { "bala_leds", "demo", "--hold", "200" };
    CHECK_INT(bala_led_cli_demo(&c, &ck, 4, argv, out, &f), 0);
    CHECK_INT(f.nlines, 12);
    long bytes = drain_pipe();
    CHECK(bytes >= 30 * 12 * 4 && bytes % 30 == 0);
    CHECK(clk.slept >= 12 * 200);
    bala_led_dev_close(d);
    free(d);
}

static void test_demo_default_hold_is_three_seconds(void)
{
    reset_leds();
    fake_t f = healthy();
    bala_led_dev_t *d = strip_dev();
    bala_led_cli_t c = cli_ctx(d);
    clock_fake_t clk = { 50, 0 };
    bala_led_clock_t ck = { &clk, c_now, c_sleep };
    char *argv[] = { "bala_leds", "demo" };
    CHECK_INT(bala_led_cli_demo(&c, &ck, 2, argv, out, &f), 0);
    CHECK(clk.slept >= 12 * 3000 && clk.slept < 12 * 3100);
    (void)drain_pipe();
    bala_led_dev_close(d);
    free(d);
}

static int parse_watch_line(const char *line, unsigned *frames, unsigned *dt, unsigned *over, unsigned *i2c);

static void test_a_stop_signal_ends_demo_and_watch_in_order(void)
{
    static volatile sig_atomic_t stop;
    stop = 1;
    reset_leds();
    fake_t f = healthy();
    bala_led_dev_t *d = strip_dev();
    bala_led_cli_t c = cli_ctx(d);
    c.stop = &stop;
    clock_fake_t clk = { 0, 0 };
    bala_led_clock_t ck = { &clk, c_now, c_sleep };
    char *dargv[] = { "bala_leds", "demo" };
    CHECK_INT(bala_led_cli_demo(&c, &ck, 2, dargv, out, &f), 0);
    CHECK_INT(f.nlines, 0);

    static bala_run_t run;
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    hw.base_fd = 7;
    bala_conf_t conf = bala_conf_default();
    char *wargv[] = { "bala_leds", "watch", "600" };
    CHECK_INT(bala_led_cli_watch(&c, &run, &hw, &conf, 3, wargv, out, &f), 0);
    CHECK(f.nlines >= 1);
    unsigned frames, dt, over, i2c;
    CHECK(parse_watch_line(f.lines[f.nlines - 1], &frames, &dt, &over, &i2c));
    CHECK_INT(frames, 0);
    (void)drain_pipe();
    bala_led_dev_close(d);
    free(d);
}

static void test_bad_led_arguments_exit_2_with_the_usage_line(void)
{
    char *demo_bad[][6] = {
        { "bala_leds", "demo", "--hold" },
        { "bala_leds", "demo", "--hold", "0" },
        { "bala_leds", "demo", "--hold", "x" },
        { "bala_leds", "demo", "--hold", "99999999" },
        { "bala_leds", "demo", "extra" },
    };
    int demo_argc[] = { 3, 4, 4, 4, 3 };
    for (int i = 0; i < 5; i++) {
        fake_t f = healthy();
        bala_led_cli_t c = cli_ctx(NULL);
        clock_fake_t clk = { 0, 0 };
        bala_led_clock_t ck = { &clk, c_now, c_sleep };
        CHECK_INT(bala_led_cli_demo(&c, &ck, demo_argc[i], demo_bad[i], out, &f), 2);
        CHECK_INT(f.nlines, 1);
        CHECK(strncmp(f.lines[0], "usage: bala_leds", 16) == 0);
    }
    char *watch_bad[][6] = {
        { "bala_leds", "watch", "0", "5" },
        { "bala_leds", "watch" },
        { "bala_leds", "watch", "0" },
        { "bala_leds", "watch", "601" },
        { "bala_leds", "watch", "2", "3" },
        { "bala_leds", "watch", "2", "--on" },
        { "bala_leds", "watch", "--off" },
    };
    int watch_argc[] = { 4, 2, 3, 3, 4, 4, 3 };
    for (int i = 0; i < 7; i++) {
        reset_leds();
        fake_t f = healthy();
        bala_led_cli_t c = cli_ctx(NULL);
        static bala_run_t run;
        bala_hw_t hw;
        memset(&hw, 0, sizeof(hw));
        bala_conf_t conf = bala_conf_default();
        CHECK_INT(bala_led_cli_watch(&c, &run, &hw, &conf, watch_argc[i], watch_bad[i], out, &f), 2);
        CHECK_INT(f.nlines, 1);
        CHECK(strncmp(f.lines[0], "usage: bala_leds", 16) == 0);
        CHECK_INT(g_nonzero_writes, 0);
    }
}

static int parse_watch_line(const char *line, unsigned *frames, unsigned *dt, unsigned *over, unsigned *i2c)
{
    return sscanf(line, "leds watch frames=%u dt_max_us=%u overruns=%u i2c_err=%u", frames, dt, over, i2c) == 4;
}

static void test_watch_runs_the_real_thread_with_the_motors_disabled(void)
{
    reset_leds();
    fake_t f = healthy();
    bala_led_dev_t *d = strip_dev();
    bala_led_cli_t c = cli_ctx(d);
    static bala_run_t run;
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    hw.base_fd = 7;
    bala_conf_t conf = bala_conf_default();
    char *argv[] = { "bala_leds", "watch", "2" };
    CHECK_INT(bala_led_cli_watch(&c, &run, &hw, &conf, 3, argv, out, &f), 0);

    CHECK(f.nlines >= 2);
    CHECK(strncmp(f.lines[0], "led state=", 10) == 0);
    unsigned frames = 0, dt, over, i2c = 1;
    CHECK(parse_watch_line(f.lines[f.nlines - 1], &frames, &dt, &over, &i2c));
    CHECK(frames >= 40 && frames <= 52);
    CHECK_INT(i2c, 0);
    CHECK_INT(drain_pipe(), (long)frames * 30);
    for (int i = 0; i < f.nlines - 2; i++) CHECK(strcmp(f.lines[i], f.lines[i + 1]) != 0);

    CHECK_INT(g_nonzero_writes, 0);
    CHECK_INT(g_first_event, 's');
    CHECK_INT(g_last_event, 's');
    CHECK(g_stops >= 2);
    bala_led_dev_close(d);
    free(d);
}

static void test_watch_off_and_gauge(void)
{
    reset_leds();
    fake_t f = healthy();
    bala_led_dev_t *d = strip_dev();
    bala_led_cli_t c = cli_ctx(d);
    static bala_run_t run;
    bala_hw_t hw;
    memset(&hw, 0, sizeof(hw));
    hw.base_fd = 7;
    bala_conf_t conf = bala_conf_default();
    char *off[] = { "bala_leds", "watch", "1", "--off" };
    CHECK_INT(bala_led_cli_watch(&c, &run, &hw, &conf, 4, off, out, &f), 0);
    unsigned frames = 99, dt, over, i2c;
    CHECK(parse_watch_line(f.lines[f.nlines - 1], &frames, &dt, &over, &i2c));
    CHECK_INT(frames, 0);
    CHECK_INT(drain_pipe(), 0);
    CHECK(!bala_led_dev_held(d));

    f.nlines = 0;
    char *gauge[] = { "bala_leds", "watch", "1", "--gauge" };
    CHECK_INT(bala_led_cli_watch(&c, &run, &hw, &conf, 4, gauge, out, &f), 0);
    CHECK(strstr(f.lines[0], "led state=balance fx=level") != NULL);
    CHECK(parse_watch_line(f.lines[f.nlines - 1], &frames, &dt, &over, &i2c));
    CHECK(frames > 0);
    CHECK_INT(g_nonzero_writes, 0);
    (void)drain_pipe();
    bala_led_dev_close(d);
    free(d);
}

int main(void)
{
    test_demo_walks_the_nine_states_and_three_markers();
    test_demo_lights_the_strip_for_each_hold();
    test_demo_default_hold_is_three_seconds();
    test_a_stop_signal_ends_demo_and_watch_in_order();
    test_bad_led_arguments_exit_2_with_the_usage_line();
    test_watch_runs_the_real_thread_with_the_motors_disabled();
    test_watch_off_and_gauge();
    test_is_probe();
    test_reports_both_ok();
    test_reports_missing_parts();
    test_watch_prints_one_line_per_100ms();
    test_timing_reports_mean_and_max();
    test_bad_arguments_still_zero_the_motors();
    test_imu_error_during_watch();
    test_remote_args();
    test_motors_off_flag();
    test_remote_args_refuse_everything_else();
    return t_report("test_bala_cli");
}
