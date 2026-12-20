/*
 * ledbench — headless measurements of /dev/ledstrip0 and of sdk/led.
 *
 *   ledbench frames N     N uncapped frames          -> ledstrip frames=N fps=<x>
 *   ledbench capped N     N frames at the 60 fps cap -> ledstrip capped frames=N fps=<x>
 *   ledbench cap          full white                 -> ledstrip cap scale=<s> est_ma=<m> max_ma=<M>
 *   ledbench busy         a second open              -> ledstrip busy errno=EBUSY
 *   ledbench rmt          the strip held open, every /dev/lirc<N> opened for writing
 *   ledbench math         ns per pixel of the colour maths and of every effect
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
#include "duneos/libdune.h"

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
    uint64_t t0 = now_ns();
    for (unsigned i = 0; i < n; i++) {
        fill_frame(i);
        if (led_strip_show(&s_strip, s_frame, now_ms()) < 0) break;
    }
    uint64_t dt = now_ns() - t0;
    led_strip_close(&s_strip);
    char fps[24];
    fps_text(fps, sizeof(fps), n, dt);
    dprintf(OUT, "ledstrip frames=%u fps=%s\n", n, fps);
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
    } else {
        dprintf(OUT, "usage: ledbench frames <n>|capped <n>|cap|busy|rmt|math\n");
    }
    duneos_exit(rc);
}
