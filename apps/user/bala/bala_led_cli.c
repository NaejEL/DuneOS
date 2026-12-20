#include "bala_led_cli.h"

#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "duneos/m5bala.h"

extern int usleep(unsigned int useconds);

#define HOLD_DEFAULT_MS 3000
#define HOLD_MAX_MS     60000
#define WATCH_MAX_S     600
#define WAIT_CAP_MS     40u

bool bala_led_cli_is_leds(int argc, char **argv)
{
    return argc >= 2 && !strcmp(argv[1], "leds");
}

static int parse_uint(const char *s, int max)
{
    if (!*s) return -1;
    long v = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return -1;
        v = v * 10 + (*s - '0');
        if (v > max) return -1;
    }
    return (int)v;
}

static bool stopped(const bala_led_cli_t *c)
{
    return c->stop && *c->stop;
}

static void say(bala_out_fn out, void *octx, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

static void say(bala_out_fn out, void *octx, const char *fmt, ...)
{
    char line[160];
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    __builtin_va_end(ap);
    out(octx, line);
}

void bala_led_in_from_snap(bala_led_in_t *in, const bala_run_snap_t *s)
{
    in->mode = s->s.mode;
    in->fault = s->s.fault;
    in->failed = s->failed;
    in->gains_failed = s->gains_failed;
    in->wheel_busy = s->wheel_busy;
    in->motors_on = s->s.motors_on;
    in->lean_deg = s->s.tilt_deg;
    in->trim_deg = s->s.trim_deg;
    in->ref_speed = s->ref_speed;
    in->ref_turn = s->ref_turn;
    in->arm_frac = s->arm_frac;
}

void bala_led_demo_input(unsigned step, bala_led_in_t *in)
{
    in->mode = BALA_IDLE;
    in->fault = BALA_FAULT_NONE;
    in->failed = in->gains_failed = in->wheel_busy = in->motors_on = false;
    in->lean_deg = in->trim_deg = in->ref_speed = in->ref_turn = in->arm_frac = 0.0f;
    in->battery_valid = false;
    in->battery_percent = 100;
    in->battery_discharging = true;
    in->remote = BALA_LED_REMOTE_NONE;
    in->force_gauge = false;
    switch (step) {
    case BALA_LED_FAULT:   in->mode = BALA_FAULT; in->fault = BALA_FAULT_DT; break;
    case BALA_LED_FALLEN:  in->mode = BALA_FALLEN; break;
    case BALA_LED_WHEEL:   in->wheel_busy = true; break;
    case BALA_LED_CALIB:   in->mode = BALA_CALIB; break;
    case BALA_LED_ARMING:  in->mode = BALA_ARMING; in->arm_frac = 0.5f; break;
    case BALA_LED_DRIVE:   in->mode = BALA_RUN; in->ref_speed = 0.6f; break;
    case BALA_LED_BALANCE: in->mode = BALA_RUN; in->lean_deg = 5.0f; break;
    case BALA_LED_READY:   in->motors_on = true; break;
    case BALA_LED_OFF:     break;
    default:
        in->mode = BALA_RUN;
        if (step == BALA_LED_STATE_COUNT) { in->battery_valid = true; in->battery_percent = 20; }
        else if (step == BALA_LED_STATE_COUNT + 1) in->remote = BALA_LED_REMOTE_LOST;
        else in->remote = BALA_LED_REMOTE_DRIVER;
        break;
    }
}

static unsigned pixels_of(const bala_led_geom_t *g)
{
    unsigned n = 0;
    for (unsigned b = 0; b < g->n && b < BALA_LED_BARS; b++) {
        unsigned end = (unsigned)g->bar[b].start + g->bar[b].len;
        if (end > n) n = end;
    }
    return n > BALA_LED_PIXELS_MAX ? BALA_LED_PIXELS_MAX : n;
}

/* The bytes /dev/ledstrip0 would take at full brightness, as hex, for a fresh effect state. */
static void frame_hex(const bala_led_geom_t *g, const bala_led_plan_t *plan, uint32_t now_ms, char *buf, size_t n)
{
    uint32_t st[BALA_LED_BARS][BALA_LED_FX_STATE_WORDS] = { { 0 } };
    void *state[BALA_LED_BARS] = { st[0], st[1] };
    led_rgb16_t frame[BALA_LED_PIXELS_MAX];
    uint8_t bytes[3 * BALA_LED_PIXELS_MAX];
    memset(frame, 0, sizeof(frame));
    bala_led_render(plan, now_ms, state, frame);
    unsigned px = pixels_of(g);
    led_output_nodither(frame, bytes, px, 65535);
    size_t o = 0;
    for (unsigned i = 0; i < 3 * px && o + 3 < n; i++) o += (size_t)snprintf(buf + o, n - o, "%02x", bytes[i]);
    if (n) buf[o < n ? o : n - 1] = '\0';
}

int bala_led_cli_demo(const bala_led_cli_t *c, const bala_led_clock_t *clk, int argc, char **argv,
                      bala_out_fn out, void *octx)
{
    int hold_ms = HOLD_DEFAULT_MS;
    for (int i = 3; i < argc; i++) {
        if (!strcmp(argv[i], "--hold") && i + 1 < argc) {
            hold_ms = parse_uint(argv[++i], HOLD_MAX_MS);
            if (hold_ms > 0) continue;
        }
        say(out, octx, "%s", BALA_LED_USAGE);
        return 2;
    }

    led_palette16_t pal;
    bala_led_gauge_palette(&pal);
    if (c->dev) bala_led_dev_open(c->dev, clk->now_ms(clk->ctx));
    for (unsigned step = 0; step < BALA_LED_DEMO_STEPS && !stopped(c); step++) {
        bala_led_in_t in;
        bala_led_demo_input(step, &in);
        in.accent = c->accent;
        in.fg = c->fg;
        in.gauge_pal = &pal;
        in.now_ms = 0;
        bala_led_plan_t plan;
        bala_led_plan(&c->geom, &in, &plan);
        char hex[3 * BALA_LED_PIXELS_MAX * 2 + 1];
        frame_hex(&c->geom, &plan, 0, hex, sizeof(hex));
        say(out, octx, "led state=%s fx=%s marker=%s frame=%s", bala_led_state_name(plan.state),
            bala_led_fx_name(plan.body_fx), bala_led_marker_name(plan.marker), hex);
        if (!c->dev) continue;
        uint32_t t0 = clk->now_ms(clk->ctx);
        for (;;) {
            uint32_t t = clk->now_ms(clk->ctx);
            if (t - t0 >= (uint32_t)hold_ms || stopped(c)) break;
            in.now_ms = t;
            (void)bala_led_dev_tick(c->dev, &in, t);
            clk->sleep_ms(clk->ctx, BALA_LED_FRAME_MS);
        }
    }
    return 0;
}

static uint32_t wall_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}

int bala_led_cli_watch(const bala_led_cli_t *c, bala_run_t *run, bala_hw_t *hw, const bala_conf_t *conf,
                       int argc, char **argv, bala_out_fn out, void *octx)
{
    int seconds = 0;
    bool off = false, gauge = false;
    for (int i = 3; i < argc; i++) {
        if (!strcmp(argv[i], "--off")) off = true;
        else if (!strcmp(argv[i], "--gauge")) gauge = true;
        else if (seconds == 0) seconds = parse_uint(argv[i], WATCH_MAX_S);
        else seconds = -1;
        if (seconds < 0) break;
    }
    if (seconds <= 0) {
        say(out, octx, "%s", BALA_LED_USAGE);
        return 2;
    }

    bala_led_dev_t *dev = off ? NULL : c->dev;
    led_palette16_t pal;
    bala_led_gauge_palette(&pal);
    (void)m5bala_stop(hw->base_fd);
    int rc = bala_run_start(run, hw, conf);
    if (rc != 0) {
        say(out, octx, "bala: cannot start the control thread");
        (void)m5bala_stop(hw->base_fd);
        return 1;
    }

    uint32_t t0 = wall_ms(), frames = 0;
    bala_led_state_t shown = BALA_LED_STATE_COUNT;
    bala_run_snap_t snap;
    for (;;) {
        uint32_t now = wall_ms();
        if (now - t0 >= (uint32_t)seconds * 1000u || stopped(c)) break;
        bala_run_snapshot(run, &snap);
        if (snap.failed) break;
        bala_led_in_t in;
        memset(&in, 0, sizeof(in));
        bala_led_in_from_snap(&in, &snap);
        in.battery_percent = 100;
        in.battery_discharging = true;
        if (c->battery) c->battery(&in);
        in.force_gauge = gauge;
        in.accent = c->accent;
        in.fg = c->fg;
        in.gauge_pal = &pal;
        in.now_ms = now;
        bala_led_plan_t plan;
        bala_led_plan(&c->geom, &in, &plan);
        if (plan.state != shown) {
            shown = plan.state;
            say(out, octx, "led state=%s fx=%s", bala_led_state_name(plan.state), bala_led_fx_name(plan.body_fx));
        }
        if (dev && bala_led_dev_tick(dev, &in, now) == 0) frames++;
        usleep((dev ? bala_led_dev_wait_ms(dev, now, WAIT_CAP_MS) : WAIT_CAP_MS) * 1000u);
    }

    bala_run_snapshot(run, &snap);
    bala_run_stop(run);
    (void)m5bala_stop(hw->base_fd);
    say(out, octx, "leds watch frames=%u dt_max_us=%u overruns=%u i2c_err=%u", (unsigned)frames,
        (unsigned)snap.s.dt_max_us, (unsigned)snap.s.overruns, (unsigned)snap.s.i2c_err);
    return snap.failed ? 1 : 0;
}
