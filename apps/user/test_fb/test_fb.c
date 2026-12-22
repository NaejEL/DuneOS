/*
 * test_fb: the headless self-check of /dev/fb0 and the backlight attributes on the Guition
 * JC4880P443C (a MIPI-DSI panel; the expected size is the board's own, from board.yaml).
 *
 * It checks the ioctl contract, draws a pattern a person can judge (red, green and
 * blue bars left to right, a white marker in the logical top-left corner, a one pixel
 * border on all four edges), and times the flushes. The verdict on the times is the
 * average of 20 flushes; min and max are printed beside it.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

#include "duneos/board.h"
#include "duneos/fb_ioctl.h"

extern void duneos_exit(int code);
extern int  dprintf(int fd, const char *fmt, ...);
extern int  usleep(unsigned int usec);

#define EXPECT_W        DUNEOS_DISPLAY_WIDTH
#define EXPECT_H        DUNEOS_DISPLAY_HEIGHT
#define PIECE_PX        200
#define FLUSH_RUNS      20
#define FULL_FLUSH_MS   20u
#define FLUSH_GAP_US    40000u
#define RECT_FLUSH_MS   10u
#define RECT_W          80
#define RECT_H          48
#define MARKER_PX       40
#define BORDER_PX       1

#define RGB565(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
#define RED    RGB565(255, 0, 0)
#define GREEN  RGB565(0, 255, 0)
#define BLUE   RGB565(0, 0, 255)
#define WHITE  RGB565(255, 255, 255)

static int s_failed;

static void check(int ok, const char *what)
{
    dprintf(STDOUT_FILENO, "  %s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        s_failed++;
}

static uint32_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000000u + ts.tv_nsec / 1000u);
}

static uint16_t pixel(int x, int y)
{
    if (x < BORDER_PX || y < BORDER_PX || x >= EXPECT_W - BORDER_PX || y >= EXPECT_H - BORDER_PX)
        return WHITE;
    if (x < MARKER_PX && y < MARKER_PX)
        return WHITE;
    int bar = x * 3 / EXPECT_W;
    return bar == 0 ? RED : bar == 1 ? GREEN : BLUE;
}

static int draw_pattern(int fb)
{
    uint16_t piece[PIECE_PX];
    for (int y = 0; y < EXPECT_H; y++) {
        fb_pos_t pos = { 0, (uint16_t)y };
        if (ioctl(fb, FB_SET_POS, &pos) != 0)
            return -1;
        for (int x0 = 0; x0 < EXPECT_W; x0 += PIECE_PX) {
            int n = EXPECT_W - x0 < PIECE_PX ? EXPECT_W - x0 : PIECE_PX;
            for (int i = 0; i < n; i++)
                piece[i] = pixel(x0 + i, y);
            if (write(fb, piece, (size_t)n * sizeof piece[0]) != (ssize_t)((size_t)n * sizeof piece[0]))
                return -1;
        }
    }
    return 0;
}

static void time_flushes(int fb, int rect, unsigned gap_us, const char *label, uint32_t limit_ms)
{
    uint32_t lo = 0xFFFFFFFFu, hi = 0, sum = 0;
    fb_rect_t r = { 100, 100, RECT_W, RECT_H };
    for (int i = 0; i < FLUSH_RUNS; i++) {
        uint32_t t0 = now_us();
        int rc = rect ? ioctl(fb, FB_FLUSH_RECT, &r) : ioctl(fb, FB_FLUSH, 0);
        uint32_t dt = now_us() - t0;
        if (rc != 0) {
            check(0, label);
            return;
        }
        if (dt < lo) lo = dt;
        if (dt > hi) hi = dt;
        sum += dt;
        if (gap_us)
            usleep(gap_us);
    }
    uint32_t avg = sum / FLUSH_RUNS;
    dprintf(STDOUT_FILENO, "  %s: min %u.%03u avg %u.%03u max %u.%03u ms\n", label,
            (unsigned)(lo / 1000), (unsigned)(lo % 1000), (unsigned)(avg / 1000),
            (unsigned)(avg % 1000), (unsigned)(hi / 1000), (unsigned)(hi % 1000));
    if (limit_ms)
        check(avg <= limit_ms * 1000u, label);
}

static void check_framebuffer(int fb)
{
    fb_info_t info;
    check(ioctl(fb, FB_GET_INFO, &info) == 0, "FB_GET_INFO");
    dprintf(STDOUT_FILENO, "  FB_GET_INFO: %ux%u bpp %u stride %u\n", info.width, info.height,
            info.bpp, info.stride);
    check(info.width == EXPECT_W && info.height == EXPECT_H, "fb0 is the board's size");
    check(info.bpp == 16 && info.stride == EXPECT_W * 2, "bpp 16, stride is two bytes a pixel");

    fb_pos_t edge = { EXPECT_W, 0 };
    errno = 0;
    check(ioctl(fb, FB_SET_POS, &edge) != 0 && errno == EINVAL, "FB_SET_POS (width,0) is EINVAL");
    fb_pos_t below = { 0, EXPECT_H };
    errno = 0;
    check(ioctl(fb, FB_SET_POS, &below) != 0 && errno == EINVAL, "FB_SET_POS (0,height) is EINVAL");

    fb_rect_t wide = { EXPECT_W - 10, 0, 20, 1 };
    errno = 0;
    check(ioctl(fb, FB_FLUSH_RECT, &wide) != 0 && errno == EINVAL,
          "FB_FLUSH_RECT past the right edge is EINVAL");
    fb_rect_t tall = { 0, EXPECT_H - 10, 1, 20 };
    errno = 0;
    check(ioctl(fb, FB_FLUSH_RECT, &tall) != 0 && errno == EINVAL,
          "FB_FLUSH_RECT past the bottom edge is EINVAL");

    errno = 0;
    check(ioctl(fb, 0x7F, 0) != 0 && errno == ENOTTY, "an unknown ioctl is ENOTTY");

    check(draw_pattern(fb) == 0, "the pattern is written");
    check(ioctl(fb, FB_FLUSH, 0) == 0, "FB_FLUSH presents it");
}

static int read_level(int fd, const char *attr, uint32_t *out)
{
    char path[64];
    snprintf(path, sizeof path, "/sys/class/backlight/backlight0/%s", attr);
    int f = open(path, O_RDONLY);
    if (f < 0)
        return -1;
    char buf[16];
    ssize_t n = read(f, buf, sizeof buf - 1);
    close(f);
    (void)fd;
    if (n <= 0)
        return -1;
    buf[n] = '\0';
    uint32_t v = 0;
    for (const char *p = buf; *p >= '0' && *p <= '9'; p++)
        v = v * 10u + (uint32_t)(*p - '0');
    *out = v;
    return 0;
}

static int write_level(int fd, uint32_t v)
{
    char buf[16];
    int  n = snprintf(buf, sizeof buf, "%u\n", (unsigned)v);
    return write(fd, buf, (size_t)n) == n ? 0 : -1;
}

static void check_backlight(void)
{
    int bl = open("/sys/class/backlight/backlight0/brightness", O_RDWR);
    check(bl >= 0, "open the brightness attribute");
    if (bl < 0)
        return;

    uint32_t max = 0;
    check(read_level(bl, "max_brightness", &max) == 0, "read max_brightness");
    dprintf(STDOUT_FILENO, "  max_brightness %u\n", (unsigned)max);
    check(max == 100, "the backlight dims in percent");

    static const uint32_t levels[] = { 0, 50, 100 };
    for (unsigned i = 0; i < sizeof levels / sizeof levels[0]; i++) {
        uint32_t set = levels[i], got = 0xFFFFFFFFu;
        int ok = write_level(bl, set) == 0 && read_level(bl, "actual_brightness", &got) == 0
                 && got == set;
        dprintf(STDOUT_FILENO, "  brightness %u reads back %u\n", (unsigned)set, (unsigned)got);
        check(ok, "brightness reads back");
        usleep(300000);
    }

    errno = 0;
    check(write_level(bl, 101) != 0 && errno == EINVAL, "brightness 101 is EINVAL");
    close(bl);
}

void app_main(void)
{
    dprintf(STDOUT_FILENO, "test_fb\n");
    int fb = open("/dev/fb0", O_RDWR);
    check(fb >= 0, "open /dev/fb0");
    if (fb < 0) {
        duneos_exit(1);
        return;
    }

    check_framebuffer(fb);
    check_backlight();
    time_flushes(fb, 0, FLUSH_GAP_US, "full-screen FB_FLUSH, 40 ms apart (<= 20 ms)", FULL_FLUSH_MS);
    time_flushes(fb, 1, FLUSH_GAP_US, "80x48 FB_FLUSH_RECT, 40 ms apart (<= 10 ms)", RECT_FLUSH_MS);
    time_flushes(fb, 0, 0, "full-screen FB_FLUSH back to back (one swap a refresh)", 0);
    time_flushes(fb, 1, 0, "80x48 FB_FLUSH_RECT back to back (one swap a refresh)", 0);
    close(fb);

    dprintf(STDOUT_FILENO, s_failed ? "test_fb: %d FAILED\n" : "test_fb: PASS (%d failed)\n",
            s_failed);
    duneos_exit(s_failed ? 1 : 0);
}
