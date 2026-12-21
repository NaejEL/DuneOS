/*
 * ledbench — headless measurements of /dev/ledstrip0 and of sdk/led.
 *
 *   ledbench frames N     N uncapped frames          -> ledstrip frames=N fps=<x>
 *   ledbench capped N     N frames at the 60 fps cap -> ledstrip capped frames=N fps=<x>
 *   ledbench cap          full white                 -> ledstrip cap scale=<s> est_ma=<m> max_ma=<M>
 *   ledbench busy         a second open              -> ledstrip busy errno=EBUSY
 *   ledbench rmt          the strip held open, every /dev/lirc<N> opened for writing
 *   ledbench math         ns per pixel of the colour maths and of every effect
 *   ledbench write N      N bare write() calls (N is a frame count), no maths
 *                         -> ledstrip write frames=N ns_per_frame=<n> pixels=<p> wire_us=<w> overhead_us=<o>
 *   ledbench ring         the LED ring around the encoder: geometry, the knob, preemption,
 *                         the screen, the cap and every mode (LED-RING-01, tests/board/ledring.yaml)
 *
 * One machine-readable line per result; exit status 0 unless the arguments or the
 * strip are unusable.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <duneos/bin_args.h>

#include "duneos/board.h"
#include "duneos/led.h"
#include "duneos/led_fx.h"
#include "duneos/led_strip.h"
#include "duneos/input_ioctl.h"
#include "duneos/ledring.h"
#include "duneos/ledstrip.h"
#include "duneos/ledstrip_core.h"
#include "duneos/ledstrip_stage.h"
#include "duneos/libdune.h"
#include "duneos/meminfo.h"

extern int dprintf(int fd, const char *fmt, ...);
extern int usleep(unsigned int usec);

#ifndef DUNEOS_LEDSTRIP_DEV
#error "ledbench needs the ledstrip capability (a board with a ws2812 or sk6812 entry in leds:)"
#endif

#define OUT STDOUT_FILENO
#define PIXEL_OPS 102400u
#define ARRAY_N   256u
#define BATCH_PX  4096u
#define BATCH_SLEEP_US 1000u

static led_strip_t s_strip;
static led_rgb16_t s_frame[LED_STRIP_MAX_PIXELS];
static led_rgb16_t s_a[ARRAY_N], s_b[ARRAY_N];
static led_rgb8_t  s_a8[ARRAY_N], s_b8[ARRAY_N];
static uint8_t     s_bytes[3 * ARRAY_N];
static uint32_t    s_state[(16 + 2 * 64) / 4 + 2];
static volatile uint32_t s_sink;

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static uint32_t now_ms(void)
{
    return (uint32_t)(now_ns() / 1000000ull);
}

static void fps_text(char *buf, size_t n, uint32_t frames, uint64_t ns)
{
    uint64_t tenths = ns ? (uint64_t)frames * 10000000000ull / ns : 0;
    snprintf(buf, n, "%u.%u", (unsigned)(tenths / 10), (unsigned)(tenths % 10));
}

static const char *errno_name(int e)
{
    switch (e) {
    case 0:       return "0";
    case EBUSY:   return "EBUSY";
    case ENOMEM:  return "ENOMEM";
    case ENOENT:  return "ENOENT";
    case EACCES:  return "EACCES";
    case EINVAL:  return "EINVAL";
    case EBADF:   return "EBADF";
    default:      return "EIO";
    }
}

static int open_strip(void)
{
    int rc = led_strip_open(DUNEOS_LEDSTRIP_DEV, &s_strip);
    if (rc < 0) dprintf(OUT, "ledstrip open errno=%s\n", errno_name(-rc));
    return rc;
}

static void fill_frame(uint32_t phase)
{
    for (uint16_t i = 0; i < s_strip.info.count; i++) {
        uint16_t v = (uint16_t)(((i + phase) & 7u) * 8000u);
        s_frame[i].r = v;
        s_frame[i].g = (uint16_t)(65535u - v);
        s_frame[i].b = (uint16_t)(v >> 1);
    }
}

static int cmd_frames(unsigned n)
{
    if (open_strip() < 0) return 1;
    led_strip_set_fps(&s_strip, 0);
    ledstrip_stage_t st;
    memset(&st, 0, sizeof(st));
    uint64_t probe_ns = 0;
    uint64_t t0 = now_ns();
    for (unsigned i = 0; i < n; i++) {
        fill_frame(i);
        int sent = led_strip_show(&s_strip, s_frame, now_ms());
        if (sent < 0) break;
        if (sent == 0) {
            duneos_ledstrip_frame_t fr;
            uint64_t p0 = now_ns();
            if (ioctl(s_strip.fd, LEDSTRIP_GET_FRAME, &fr) == 0)
                ledstrip_stage_add(&st, fr.emit_us, fr.queue_us, fr.wait_us);
            probe_ns += now_ns() - p0;
        }
    }
    uint64_t dt = now_ns() - t0;
    st.loop_ns = dt - probe_ns;
    led_strip_close(&s_strip);
    char fps[24];
    fps_text(fps, sizeof(fps), n, st.loop_ns);
    dprintf(OUT, "ledstrip frames=%u fps=%s\n", n, fps);
    char line[160];
    ledstrip_stage_format(line, sizeof(line), &st);
    dprintf(OUT, "%s\n", line);
    return 0;
}

/* Where a frame's time goes (LED-RING-01 AC21): the same frames as `frames`, with no colour
 * maths and no sdk/led, so the figure is the node, the HAL and the RMT alone. */
static int cmd_write(unsigned n)
{
    int fd = open(DUNEOS_LEDSTRIP_DEV, O_WRONLY);
    if (fd < 0) {
        dprintf(OUT, "ledstrip open errno=%s\n", errno_name(errno));
        return 1;
    }
    uint8_t px[3 * LED_STRIP_MAX_PIXELS];
    memset(px, 0, sizeof(px));
    duneos_ledstrip_info_t info;
    memset(&info, 0, sizeof(info));
    ioctl(fd, LEDSTRIP_GET_INFO, &info);
    size_t len = 3u * (info.count ? info.count : 1u);
    uint64_t t0 = now_ns();
    for (unsigned i = 0; i < n; i++) {
        px[0] = (uint8_t)(i & 7u);
        if (write(fd, px, len) < 0) break;
    }
    uint64_t dt = now_ns() - t0;
    close(fd);
    uint32_t per_us = (uint32_t)(dt / n / 1000u);
    uint32_t wire_us = ledstrip_frame_us((ledstrip_chip_t)info.chip, info.count);
    dprintf(OUT, "ledstrip write frames=%u ns_per_frame=%u pixels=%u wire_us=%u overhead_us=%d\n", n,
            (unsigned)(dt / n), (unsigned)info.count, (unsigned)wire_us, (int)per_us - (int)wire_us);
    return 0;
}

static int cmd_capped(unsigned n)
{
    if (open_strip() < 0) return 1;
    unsigned written = 0;
    uint64_t t0 = now_ns();
    while (written < n) {
        fill_frame(written);
        int rc = led_strip_show(&s_strip, s_frame, now_ms());
        if (rc < 0) break;
        if (rc == 0) written++;
        else usleep(1000);
    }
    uint64_t dt = now_ns() - t0;
    led_strip_close(&s_strip);
    char fps[24];
    fps_text(fps, sizeof(fps), written, dt);
    dprintf(OUT, "ledstrip capped frames=%u fps=%s\n", n, fps);
    return 0;
}

static int cmd_cap(void)
{
    if (open_strip() < 0) return 1;
    led_strip_set_fps(&s_strip, 0);
    s_strip.brightness16 = 65535;
    for (uint16_t i = 0; i < s_strip.info.count; i++) s_frame[i].r = s_frame[i].g = s_frame[i].b = 65535;
    led_strip_show(&s_strip, s_frame, now_ms());
    led_strip_refresh(&s_strip);
    dprintf(OUT, "ledstrip cap scale=%u est_ma=%u max_ma=%u\n", (unsigned)s_strip.info.cap_scale,
            (unsigned)s_strip.info.est_ma, (unsigned)s_strip.info.max_ma);
    led_strip_close(&s_strip);
    return 0;
}

static int cmd_busy(void)
{
    int first = open(DUNEOS_LEDSTRIP_DEV, O_WRONLY);
    if (first < 0) {
        dprintf(OUT, "ledstrip open errno=%s\n", errno_name(errno));
        return 1;
    }
    errno = 0;
    int second = open(DUNEOS_LEDSTRIP_DEV, O_WRONLY);
    int e = second < 0 ? errno : 0;
    if (second >= 0) close(second);
    close(first);
    dprintf(OUT, "ledstrip busy errno=%s\n", second < 0 ? errno_name(e) : "0");
    return 0;
}

static int cmd_rmt(void)
{
    if (open_strip() < 0) return 1;
    for (int i = 0; i < 4; i++) {
        char node[24];
        snprintf(node, sizeof(node), "/dev/lirc%d", i);
        errno = 0;
        int fd = open(node, O_WRONLY);
        int e = fd < 0 ? errno : 0;
        if (fd >= 0) close(fd);
        if (e == ENOENT) continue;
        dprintf(OUT, "rmt %s rc=%s\n", node, errno_name(e));
    }
    fill_frame(0);
    int rc = led_strip_show(&s_strip, s_frame, now_ms());
    dprintf(OUT, "rmt strip rc=%s\n", rc < 0 ? errno_name(-rc) : "0");
    led_strip_close(&s_strip);
    return 0;
}

/* ----- math --------------------------------------------------------------- */

/* App tasks and battery_daemon share priority 2, so a loop that never blocks starves IDLE0 and
 * trips the task watchdog; only a sleep of a tick or more lets IDLE run. The sleep is taken out
 * of the measured time. */
static uint64_t s_elapsed;
static uint64_t s_mark;

static void bench_begin(void)
{
    s_elapsed = 0;
    s_mark = now_ns();
}

static uint32_t bench_step(uint32_t i, uint32_t every)
{
    i++;
    if (i % every == 0) {
        s_elapsed += now_ns() - s_mark;
        usleep(BATCH_SLEEP_US);
        s_mark = now_ns();
    }
    return i;
}

static void report(const char *name, uint32_t ops)
{
    s_elapsed += now_ns() - s_mark;
    dprintf(OUT, "bench %s ns_per_px=%u\n", name, (unsigned)(s_elapsed / ops));
}

static void seed_arrays(void)
{
    for (uint32_t i = 0; i < ARRAY_N; i++) {
        s_a[i].r = (uint16_t)(i * 251u); s_a[i].g = (uint16_t)(i * 241u); s_a[i].b = (uint16_t)(i * 239u);
        s_b[i].r = (uint16_t)(65535u - i * 199u); s_b[i].g = (uint16_t)(i * 97u); s_b[i].b = (uint16_t)(i * 13u);
        s_a8[i].r = (uint8_t)i; s_a8[i].g = (uint8_t)(i * 3u); s_a8[i].b = (uint8_t)(i * 7u);
        s_b8[i].r = (uint8_t)(255u - i); s_b8[i].g = (uint8_t)(i * 5u); s_b8[i].b = (uint8_t)(i * 11u);
    }
}

static void bench_math(void)
{
    uint32_t acc = 0;

    seed_arrays();
    bench_begin();
    for (uint32_t i = 0; i < PIXEL_OPS; i = bench_step(i, BATCH_PX)) acc += led_scale8((uint8_t)i, (uint8_t)(i >> 8));
    report("led_scale8", PIXEL_OPS);

    bench_begin();
    for (uint32_t i = 0; i < PIXEL_OPS; i = bench_step(i, BATCH_PX)) acc += led_blend_rgb8(s_a8[i & 255u], s_b8[i & 255u], (uint8_t)i).g;
    report("led_blend_rgb8", PIXEL_OPS);

    bench_begin();
    for (uint32_t i = 0; i < PIXEL_OPS; i = bench_step(i, BATCH_PX)) acc += led_blend_rgb16(s_a[i & 255u], s_b[i & 255u], (uint16_t)(i * 7u)).g;
    report("led_blend_rgb16", PIXEL_OPS);

    bench_begin();
    for (uint32_t i = 0; i < PIXEL_OPS; i = bench_step(i, BATCH_PX)) acc += led_blend_oklab(s_a[i & 255u], s_b[i & 255u], (uint16_t)(i * 7u)).g;
    report("led_blend_oklab", PIXEL_OPS);

    bench_begin();
    for (uint32_t i = 0; i < PIXEL_OPS; i = bench_step(i, BATCH_PX)) acc += led_hsv8_to_rgb8_rainbow((uint8_t)i, 255, 255).g;
    report("led_hsv8_to_rgb8_rainbow", PIXEL_OPS);

    bench_begin();
    for (uint32_t i = 0; i < PIXEL_OPS; i = bench_step(i, BATCH_PX)) acc += led_hsv16_to_rgb16((uint16_t)(i * 13u), 65535, 65535).g;
    report("led_hsv16_to_rgb16", PIXEL_OPS);

    led_palette16_t pal;
    led_palette16_builtin(&pal, LED_PALETTE_PARTY);
    bench_begin();
    for (uint32_t i = 0; i < PIXEL_OPS; i = bench_step(i, BATCH_PX)) acc += led_palette16_get(&pal, (uint8_t)i, 255, LED_PAL_WRAP).g;
    report("led_palette16_get", PIXEL_OPS);

    bench_begin();
    for (uint32_t i = 0; i < PIXEL_OPS; i = bench_step(i, BATCH_PX)) acc += led_palette16_get16(&pal, (uint16_t)(i * 5u), 255, LED_PAL_WRAP).g;
    report("led_palette16_get16", PIXEL_OPS);

    bench_begin();
    for (uint32_t i = 0; i < PIXEL_OPS; i = bench_step(i, BATCH_PX)) acc += led_noise8_2d((i & 255u) << 6, (i >> 8) << 6, 1);
    report("led_noise8_2d", PIXEL_OPS);

    bench_begin();
    for (uint32_t r = 0; r < PIXEL_OPS / ARRAY_N; r = bench_step(r, BATCH_PX / ARRAY_N)) led_output(s_a, s_bytes, ARRAY_N, 40000, r);
    report("led_output", PIXEL_OPS);
    acc += s_bytes[7];

    bench_begin();
    for (uint32_t r = 0; r < PIXEL_OPS / ARRAY_N; r = bench_step(r, BATCH_PX / ARRAY_N)) led_blur1d_rgb16(s_b, ARRAY_N, 64);
    report("led_blur1d", PIXEL_OPS);
    acc += s_b[3].r;

    s_sink = acc;
}

static void bench_fx(void)
{
    static const char *const name[LED_FX_COUNT] = {
        "solid", "breathe", "blink", "rainbow", "rainbow_cycle", "wipe", "theater_chase",
        "scanner", "comet", "twinkle", "sparkle", "fire", "meteor", "gradient",
        "palette_flow", "level", "status",
    };
    led_palette16_t pal;
    led_palette16_builtin(&pal, LED_PALETTE_RAINBOW);
    led_fx_params_t p;
    led_fx_params_default(&p);
    p.palette = &pal;
    p.color[1].b = 65535;
    p.ncolors = 3;
    p.color[2].g = 65535;
    const uint16_t len = 64;
    led_segment_t seg = { 0, len, 0 };
    uint32_t reps = PIXEL_OPS / len;

    for (int fx = 0; fx < LED_FX_COUNT; fx++) {
        p.arg = fx == LED_FX_STATUS ? (uint16_t)LED_STATUS_BUSY : 40000;
        led_fx_reset((led_fx_id_t)fx, s_state, len);
        bench_begin();
        for (uint32_t r = 0; r < reps; r = bench_step(r, BATCH_PX / len))
            led_fx_render((led_fx_id_t)fx, &seg, &p, r * 16u, s_state, s_frame);
        s_elapsed += now_ns() - s_mark;
        dprintf(OUT, "bench fx %s ns_per_px=%u\n", name[fx], (unsigned)(s_elapsed / (reps * len)));
        s_sink += s_frame[3].g;
    }
}

static int cmd_math(void)
{
    bench_math();
    bench_fx();
    return 0;
}

#ifdef DUNEOS_LEDRING_DEV

static int s_obs = -1;
static int s_in = -1;

static void inject(int32_t v)
{
    input_event_t ev = { 0, INPUT_EV_REL, REL_WHEEL, v };
    ioctl(s_in, INPUT_INJECT_EVENT, &ev);
}

static void turns(int n, int32_t dir, unsigned gap_ms)
{
    for (int i = 0; i < n; i++) {
        inject(dir);
        usleep(gap_ms * 1000u);
    }
}

static uint32_t trig_frames(void)
{
    duneos_ledstrip_trigger_t t;
    memset(&t, 0, sizeof(t));
    ioctl(s_obs, LEDSTRIP_GET_TRIGGER, &t);
    return t.frames;
}

/* The brightest pixel of the last frame sent, and how many are lit. */
static unsigned frame_head(unsigned *lit)
{
    duneos_ledstrip_frame_t f;
    memset(&f, 0, sizeof(f));
    ioctl(s_obs, LEDSTRIP_GET_FRAME, &f);
    unsigned best = 0, bestv = 0, n = 0;
    for (unsigned i = 0; i < f.n; i++) {
        unsigned v = (unsigned)f.rgb[3 * i] + f.rgb[3 * i + 1] + f.rgb[3 * i + 2];
        if (v) n++;
        if (v > bestv) {
            bestv = v;
            best = i;
        }
    }
    *lit = n;
    return best;
}

static void set_trigger(uint8_t mode, uint8_t level, uint8_t fx, const led_palette16_t *pal)
{
    duneos_ledstrip_trigger_t t;
    memset(&t, 0, sizeof(t));
    t.mode = mode;
    t.fx = fx;
    t.speed = 128;
    t.intensity = 128;
    t.level = level;
    memcpy(t.pal, pal, sizeof(t.pal));
    ioctl(s_obs, LEDSTRIP_SET_TRIGGER, &t);
}

static const char *const k_mode_name[] = { "none", "comet", "wheel", "gauge", "rainbow", "ambient" };

#define MODE_EVENTS 3u

static uint32_t fnv(const uint8_t *b, size_t n)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) {
        h ^= b[i];
        h *= 16777619u;
    }
    return h;
}

/* The unit's frame at `at` for turns injected at `t` (the app's clock) shifted by `skew`: the
 * kernel stamps an event a little after the app did, so the comparison tries both. */
static void host_frame(uint8_t mode, const duneos_ledstrip_trigger_t *tr, const uint32_t *t,
                       const int32_t *delta, uint32_t skew, uint32_t at, uint8_t *rgb)
{
    ledring_geom_t g = { DUNEOS_LEDRING_SIZE, DUNEOS_LEDRING_OFFSET, DUNEOS_LEDRING_CCW };
    ledring_params_t p;
    ledring_t r;
    uint32_t st[LEDRING_FX_STATE_MAX / 4];
    ledring_params_default(&p);
    memcpy(&p.pal, tr->pal, sizeof(p.pal));
    p.mode = mode;
    p.fx = tr->fx;
    p.speed = tr->speed;
    p.intensity = tr->intensity;
    p.level = tr->level;
    ledring_init(&r, &g);
    for (unsigned i = 0; i < MODE_EVENTS; i++) ledring_turn(&r, &g, delta[i], t[i] + skew);
    led_fx_reset((led_fx_id_t)p.fx, st, g.size);
    ledring_render(&r, &g, &p, at, st, rgb);
}

/* Every mode driven by injected turns (the press cannot be injected: it would launch an app),
 * and the frame the kernel sent compared with the host unit's for the same turns: the pixels
 * differ only by what a millisecond of fade or of velocity changes, and the kernel's own
 * rendering time is the one it measured. */
static int ring_modes(void)
{
    static const int32_t delta[MODE_EVENTS] = { 1, 1, 2 };
    static const unsigned gap_ms[MODE_EVENTS] = { 20, 10, 0 };
    const unsigned tolerance = 12;
    int rc = 0;
    led_palette16_t pal;
    led_palette16_builtin(&pal, LED_PALETTE_RAINBOW);
    for (unsigned m = LEDRING_MODE_COMET; m <= LEDRING_MODE_AMBIENT; m++) {
        set_trigger((uint8_t)m, 128, LED_FX_RAINBOW_CYCLE, &pal);
        duneos_ledstrip_trigger_t tr;
        memset(&tr, 0, sizeof(tr));
        ioctl(s_obs, LEDSTRIP_GET_TRIGGER, &tr);
        uint32_t f0 = tr.frames;
        uint32_t t[MODE_EVENTS];
        for (unsigned i = 0; i < MODE_EVENTS; i++) {
            t[i] = now_ms();
            inject(delta[i]);
            if (gap_ms[i]) usleep(gap_ms[i] * 1000u);
        }
        duneos_ledstrip_frame_t f;
        memset(&f, 0, sizeof(f));
        for (int tries = 0; tries < 40; tries++) {
            usleep(10000);
            ioctl(s_obs, LEDSTRIP_GET_FRAME, &f);
            if ((int32_t)(f.at_ms - t[MODE_EVENTS - 1]) > 30) break;
        }
        ioctl(s_obs, LEDSTRIP_GET_TRIGGER, &tr);
        unsigned lit = 0;
        for (unsigned i = 0; i < f.n; i++)
            if (f.rgb[3 * i] | f.rgb[3 * i + 1] | f.rgb[3 * i + 2]) lit++;

        unsigned best = 0xFFFFu;
        uint32_t host_sum = 0;
        for (uint32_t skew = 0; skew <= 1; skew++) {
            uint8_t want[3 * LEDSTRIP_FRAME_MAX];
            host_frame((uint8_t)m, &tr, t, delta, skew, f.at_ms, want);
            unsigned worst = 0;
            for (unsigned i = 0; i < 3u * f.n; i++) {
                unsigned d = f.rgb[i] > want[i] ? f.rgb[i] - want[i] : want[i] - f.rgb[i];
                if (d > worst) worst = d;
            }
            if (worst < best) {
                best = worst;
                host_sum = fnv(want, 3u * f.n);
            }
        }
        int ok = f.n == DUNEOS_LEDRING_SIZE && lit > 0 && best <= tolerance;
        dprintf(OUT, "ledring mode=%s frames=%u render_us=%u sum=%u host=%u maxdiff=%u lit=%u %s\n",
                k_mode_name[m], (unsigned)(tr.frames - f0), (unsigned)f.render_us,
                (unsigned)fnv(f.rgb, 3u * f.n), (unsigned)host_sum, best, lit, ok ? "ok" : "BAD");
        if (!ok) rc = 1;
        turns(3, -1, 30);
        usleep(700000);
    }
    return rc;
}

/* 200 injected turns, netting zero, with the channel released before and after: the
 * internal heap must come back within 256 B. */
static int ring_leak(const led_palette16_t *pal)
{
    duneos_meminfo_t m0, m1;
    set_trigger(LEDSTRIP_TRIG_COMET, 64, LED_FX_BREATHE, pal);
    usleep(2200000);
    if (duneos_meminfo(&m0) != 0) {
        dprintf(OUT, "ledring leak skipped\n");
        return 0;
    }
    for (int i = 0; i < 200; i++) {
        inject(i & 1 ? -1 : 1);
        usleep(12000);
    }
    usleep(2200000);
    duneos_meminfo(&m1);
    int delta = (int)m0.internal_free - (int)m1.internal_free;
    int ok = delta >= -256 && delta <= 256;
    dprintf(OUT, "ledring leak events=200 delta=%d %s\n", delta, ok ? "ok" : "BAD");
    return ok ? 0 : 1;
}

/* A lit ring goes dark with the screen: an ambient effect keeps the ring lit until the
 * screen policy (2 s here, its tick 250 ms) turns the screen off, then within one frame
 * more nothing is lit and no frame is sent; the waking event lights nothing. */
static int ring_screen(const led_palette16_t *pal)
{
    uint32_t prev = 0, two = 2;
    if (ioctl(s_in, INPUT_GET_SCREEN_OFF_S, &prev) != 0 ||
        ioctl(s_in, INPUT_SET_SCREEN_OFF_S, &two) != 0) {
        dprintf(OUT, "ledring screenoff skipped\n");
        return 0;
    }
    int rc = 0;
    set_trigger(LEDSTRIP_TRIG_AMBIENT, 64, LED_FX_RAINBOW_CYCLE, pal);
    inject(1);
    inject(-1);
    uint32_t t0 = now_ms();
    usleep(200000);
    unsigned lit;
    (void)frame_head(&lit);
    unsigned lit_before = lit;

    uint32_t dark_ms = 0;
    for (int i = 0; i < 200; i++) {
        usleep(20000);
        (void)frame_head(&lit);
        if (lit == 0) {
            dark_ms = now_ms() - t0;
            break;
        }
    }
    const uint32_t lo = 1900u, hi = 2000u + 250u + 20u + 50u;
    int blanked = lit_before > 0 && lit == 0 && dark_ms >= lo && dark_ms <= hi;
    uint32_t f0 = trig_frames();
    usleep(500000);
    uint32_t f1 = trig_frames();
    dprintf(OUT, "ledring screenoff dark=%d dark_ms=%u max=%u frames_delta=%u\n", blanked,
            (unsigned)dark_ms, (unsigned)hi, (unsigned)(f1 - f0));
    if (!blanked || f1 != f0) rc = 1;

    set_trigger(LEDSTRIP_TRIG_COMET, 64, LED_FX_BREATHE, pal);
    input_event_t wake = { 0, INPUT_EV_REL, REL_WHEEL, 1 };
    int wrc = ioctl(s_in, INPUT_INJECT_EVENT, &wake);
    usleep(300000);
    (void)frame_head(&lit);
    uint32_t f2 = trig_frames();
    int nothing = wrc == 0 && lit == 0 && f2 == f1;
    dprintf(OUT, "ledring wake inject=%d lights_nothing=%d\n", wrc, nothing);
    if (!nothing) rc = 1;

    ioctl(s_in, INPUT_SET_SCREEN_OFF_S, &prev);
    return rc;
}

static int cmd_ring(void)
{
    const unsigned size = DUNEOS_LEDRING_SIZE;
    const int ccw = DUNEOS_LEDRING_CCW;
    int rc = 0;

    s_obs = open(DUNEOS_LEDRING_DEV, O_RDONLY);
    s_in = open(DUNEOS_INPUT_DEV, O_RDWR);
    if (s_obs < 0 || s_in < 0) {
        dprintf(OUT, "ledring open errno=%s\n", errno_name(errno));
        return 1;
    }
    duneos_ledstrip_info_t info;
    memset(&info, 0, sizeof(info));
    ioctl(s_obs, LEDSTRIP_GET_INFO, &info);
    dprintf(OUT, "ledring geometry size=%u offset=%d dir=%s\n", size, DUNEOS_LEDRING_OFFSET,
            ccw ? "ccw" : "cw");
    if (info.count != size) {
        dprintf(OUT, "ledring geometry mismatch kernel=%u\n", (unsigned)info.count);
        return 1;
    }

    duneos_ledstrip_trigger_t saved;
    memset(&saved, 0, sizeof(saved));
    ioctl(s_obs, LEDSTRIP_GET_TRIGGER, &saved);

    int obs[3];
    unsigned n_obs = 1;
    for (int i = 0; i < 3; i++) {
        obs[i] = open(DUNEOS_LEDRING_DEV, O_RDONLY);
        if (obs[i] >= 0) n_obs++;
    }
    uint8_t px[3] = { 1, 2, 3 };
    errno = 0;
    ssize_t w = write(s_obs, px, sizeof(px));
    dprintf(OUT, "ledring observers n=%u write=%s\n", n_obs, w < 0 ? errno_name(errno) : "0");
    for (int i = 0; i < 3; i++)
        if (obs[i] >= 0) close(obs[i]);

    led_palette16_t white;
    for (unsigned i = 0; i < 16; i++) white.e[i].r = white.e[i].g = white.e[i].b = 65535;
    /* The event that wakes an idled screen lights nothing, so the first turns of a run that
     * starts on a dark screen would be lost: wake it, then let the wake pass. */
    inject(1);
    inject(-1);
    usleep(400000);
    /* SET_TRIGGER restarts the ring at its reference, so the head is checked in absolute
     * terms against board.yaml's offset and direction, as the macros carry them. */
    set_trigger(LEDSTRIP_TRIG_COMET, 64, LED_FX_BREATHE, &white);

    unsigned lit;
    const int step = ccw ? -1 : 1;
    const unsigned off = DUNEOS_LEDRING_OFFSET;
    turns(3, 1, 40);
    usleep(60000);
    unsigned h3 = frame_head(&lit);
    unsigned want = (unsigned)(((int)off + 3 * step) % (int)size + (int)size) % size;
    dprintf(OUT, "ledring head=%u lit=%u expect=%u %s\n", h3, lit, want, h3 == want ? "ok" : "BAD");
    if (h3 != want) rc = 1;
    turns(2, -1, 40);
    inject(-1);
    uint32_t last_ms = now_ms();
    usleep(60000);
    unsigned hb = frame_head(&lit);
    dprintf(OUT, "ledring back head=%u expect=%u %s\n", hb, off, hb == off ? "ok" : "BAD");
    if (hb != off) rc = 1;

    /* From the last event: dark after fade_ms, the channel released after the linger,
     * both within fade_ms + linger + 100 ms. */
    usleep((LEDRING_FADE_MS + 100u) * 1000u - 60000u);
    (void)frame_head(&lit);
    dprintf(OUT, "ledring dark=%d\n", lit == 0);
    if (lit != 0) rc = 1;
    duneos_ledstrip_trigger_t tr;
    memset(&tr, 0, sizeof(tr));
    ioctl(s_obs, LEDSTRIP_GET_TRIGGER, &tr);
    int held = tr.claimed;
    uint32_t release_ms = 0;
    for (int i = 0; i < 40 && tr.claimed; i++) {
        usleep(50000);
        ioctl(s_obs, LEDSTRIP_GET_TRIGGER, &tr);
    }
    release_ms = now_ms() - last_ms;
    const uint32_t release_max = LEDRING_FADE_MS + 1000u + 100u;
    dprintf(OUT, "ledring release held=%d ms=%u max=%u %s\n", held, (unsigned)release_ms,
            (unsigned)release_max, !tr.claimed && release_ms <= release_max ? "ok" : "BAD");
    if (tr.claimed || release_ms > release_max) rc = 1;

    usleep(1500000);
    uint32_t i0 = trig_frames();
    usleep(2000000);
    dprintf(OUT, "ledring idle frames_delta=%u\n", (unsigned)(trig_frames() - i0));

    /* One second of turns, read the moment it ends: at a frame every 20 ms at most a window
     * holds 1000 / 20 + 1 frames, so a tail after the last turn would count against the bound. */
    uint32_t r0 = trig_frames();
    uint32_t w0 = now_ms();
    for (int i = 0; now_ms() - w0 < 1000u; i++) {
        inject(i & 1 ? -1 : 1);
        usleep(12000);
    }
    unsigned rate = (unsigned)(trig_frames() - r0);
    dprintf(OUT, "ledring rate frames=%u window_ms=%u\n", rate, (unsigned)(now_ms() - w0));

    {
        inject(1);
        int w1 = open(DUNEOS_LEDRING_DEV, O_WRONLY);
        int w2 = open(DUNEOS_LEDRING_DEV, O_WRONLY);
        int e2 = errno;
        uint8_t red[3 * LEDSTRIP_FRAME_MAX];
        memset(red, 0, sizeof(red));
        red[0] = 40;
        uint32_t p0 = trig_frames();
        if (w1 >= 0) (void)write(w1, red, 3u * size);
        inject(-1);
        usleep(120000);
        uint32_t p1 = trig_frames();
        duneos_ledstrip_frame_t f;
        memset(&f, 0, sizeof(f));
        ioctl(s_obs, LEDSTRIP_GET_FRAME, &f);
        int held = w1 >= 0 && p1 == p0 && f.rgb[0] == 40;
        if (w1 >= 0) close(w1);
        if (w2 >= 0) close(w2);
        inject(1);
        usleep(100000);
        int back = trig_frames() > p1;
        inject(-1);
        dprintf(OUT, "ledring preempt %s second=%s\n", held && back && w2 < 0 ? "ok" : "BAD",
                w2 < 0 ? errno_name(e2) : "0");
        if (!(held && back && w2 < 0)) rc = 1;
    }

    usleep(900000);
    set_trigger(LEDSTRIP_TRIG_WHEEL, 255, LED_FX_BREATHE, &white);
    inject(1);
    usleep(80000);
    ioctl(s_obs, LEDSTRIP_GET_INFO, &info);
    dprintf(OUT, "ledring cap est_ma=%u max_ma=%u\n", (unsigned)info.est_ma, (unsigned)info.max_ma);
    if (info.est_ma > info.max_ma) rc = 1;
    inject(-1);
    usleep(1500000);

    if (ring_leak(&white) != 0) rc = 1;
    if (ring_modes() != 0) rc = 1;
    if (ring_screen(&white) != 0) rc = 1;

    saved.frames = 0;
    ioctl(s_obs, LEDSTRIP_SET_TRIGGER, &saved);
    close(s_obs);
    close(s_in);
    return rc;
}

#else

static int cmd_ring(void)
{
    dprintf(OUT, "ledring absent\n");
    return 0;
}

#endif

static int parse_count(const char *s, unsigned *out)
{
    char *end;
    unsigned long v = strtoul(s, &end, 10);
    if (*s == '\0' || *end != '\0' || v == 0 || v > 100000ul) return -1;
    *out = (unsigned)v;
    return 0;
}

void app_main(void)
{
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[4], *cwd;
    int argc = duneos_bin_args(buf, sizeof buf, &cwd, argv, 4);
    const char *cmd = argc >= 2 ? argv[1] : "";
    unsigned n = 0;
    int rc = 2;

    if (argc == 0) {
        dprintf(OUT, "ledbench: no arguments received\n");
    } else if (!strcmp(cmd, "frames") && argc == 3 && parse_count(argv[2], &n) == 0) {
        rc = cmd_frames(n);
    } else if (!strcmp(cmd, "write") && argc == 3 && parse_count(argv[2], &n) == 0) {
        rc = cmd_write(n);
    } else if (!strcmp(cmd, "capped") && argc == 3 && parse_count(argv[2], &n) == 0) {
        rc = cmd_capped(n);
    } else if (!strcmp(cmd, "cap")) {
        rc = cmd_cap();
    } else if (!strcmp(cmd, "busy")) {
        rc = cmd_busy();
    } else if (!strcmp(cmd, "rmt")) {
        rc = cmd_rmt();
    } else if (!strcmp(cmd, "math")) {
        rc = cmd_math();
    } else if (!strcmp(cmd, "ring")) {
        rc = cmd_ring();
    } else {
        dprintf(OUT, "usage: ledbench frames <n>|capped <n>|write <n>|cap|busy|rmt|math|ring\n");
    }
    duneos_exit(rc);
}
