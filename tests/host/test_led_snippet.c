/* LED-01 AC24: the "status LED in a few lines" example of docs/dev/sdk/led.md,
 * compiled and run exactly as written (tests/host/led_snippet.inc). */
#include "tassert.h"

#define DUNEOS_LEDSTRIP_DEV "led_snippet_out.tmp"
#include "led_snippet.inc"

#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

static void test_line_budget(void)
{
    FILE *f = fopen("led_snippet.inc", "r");
    CHECK(f != NULL);
    if (!f) return;
    int lines = 0, c;
    while ((c = fgetc(f)) != EOF)
        if (c == '\n') lines++;
    fclose(f);
    CHECK(lines <= 17);   /* 15 lines of example after its two #include lines */
    printf("status LED snippet: %d lines\n", lines);
}

static void test_runs(void)
{
    remove(DUNEOS_LEDSTRIP_DEV);
    int fd = open(DUNEOS_LEDSTRIP_DEV, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    CHECK(fd >= 0);
    close(fd);
    CHECK_INT(status_demo(), 0);

    FILE *f = fopen(DUNEOS_LEDSTRIP_DEV, "rb");
    CHECK(f != NULL);
    if (!f) return;
    unsigned char buf[24];
    int frames = 0, bad = 0, lit = 0;
    while (fread(buf, 1, sizeof(buf), f) == sizeof(buf)) {
        frames++;
        for (int i = 0; i < 8; i++) {
            if (buf[3 * i] != 0 || buf[3 * i + 1] != 0) bad++;   /* breathing blue: R and G stay 0 */
            if (buf[3 * i + 2] != 0) lit++;
        }
    }
    fclose(f);
    remove(DUNEOS_LEDSTRIP_DEV);
    printf("status LED snippet wrote %d frames in 4 s\n", frames);
    CHECK(frames >= 235 && frames <= 245);
    CHECK_INT(bad, 0);
    CHECK(lit > 0);
}

int main(void)
{
    test_line_budget();
    test_runs();
    return t_report("test_led_snippet");
}
