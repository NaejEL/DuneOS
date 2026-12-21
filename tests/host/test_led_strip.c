/* LED-01 AC24: led_strip.c over a pipe and a file, with the ioctl faked. */
#include "tassert.h"

#include "duneos/led_strip.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

extern duneos_ledstrip_info_t led_test_info;

static led_rgb16_t frame[LED_STRIP_MAX_PIXELS];

static void test_rate_cap(void)
{
    int p[2];
    CHECK_INT(pipe(p), 0);
    fcntl(p[0], F_SETFL, O_NONBLOCK);
    led_strip_t strip;
    CHECK_INT(led_strip_attach(&strip, p[1], &led_test_info), 0);
    led_strip_set_fps(&strip, 50);
    for (int i = 0; i < 8; i++) frame[i].r = frame[i].g = frame[i].b = 20000;

    int written = 0, skipped = 0;
    for (uint32_t t = 0; t < 1000; t++) {
        int r = led_strip_show(&strip, frame, t);
        if (r == 0) written++;
        else if (r == 1) skipped++;
        else CHECK(0);
    }
    unsigned char buf[4096];
    long bytes = 0, n;
    while ((n = read(p[0], buf, sizeof(buf))) > 0) bytes += n;
    printf("50 fps cap: %d writes in 1 s (%ld bytes)\n", written, bytes);
    CHECK(written >= 49 && written <= 51);
    CHECK_INT((int)bytes, written * 3 * 8);
    CHECK_INT(written + skipped, 1000);

    /* a long gap must not bank a burst */
    int burst = 0;
    for (int i = 0; i < 20; i++)
        if (led_strip_show(&strip, frame, 100000 + (uint32_t)i) == 0) burst++;
    CHECK(burst <= 2);
    close(p[0]);
    close(p[1]);
}

static void test_no_cap(void)
{
    int p[2];
    CHECK_INT(pipe(p), 0);
    led_strip_t strip;
    CHECK_INT(led_strip_attach(&strip, p[1], &led_test_info), 0);
    led_strip_set_fps(&strip, 0);
    for (uint32_t t = 0; t < 10; t++) CHECK_INT(led_strip_show(&strip, frame, 5), 0);
    close(p[0]);
    close(p[1]);
}

static void test_open_refresh_close(void)
{
    const char *path = "led_strip_open.tmp";
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    CHECK(fd >= 0);
    close(fd);

    led_strip_t strip;
    CHECK_INT(led_strip_open(path, &strip), 0);
    CHECK_INT(strip.info.count, 8);
    led_test_info.est_ma = 77;
    CHECK_INT(led_strip_refresh(&strip), 0);
    CHECK_INT(strip.info.est_ma, 77);
    led_test_info.est_ma = 8;
    CHECK_INT(led_strip_close(&strip), 0);

    CHECK(led_strip_open("led_strip_missing_dir/none", &strip) < 0);

    led_test_info.count = LED_STRIP_MAX_PIXELS + 1;
    fd = open(path, O_WRONLY);
    close(fd);
    CHECK_INT(led_strip_open(path, &strip), -E2BIG);
    led_test_info.count = 8;
    remove(path);
}

int main(void)
{
    test_rate_cap();
    test_no_cap();
    test_open_refresh_close();
    return t_report("test_led_strip");
}
