/*
 * bala_leds — the M5Bala's LED bars without the robot's interface, for a bench or a board script.
 *
 *   bala_leds demo [--hold <ms>]                  the nine body states and three markers, synthetic
 *   bala_leds watch <s> [--off] [--gauge]         the live control loop on the bars, motors off
 *
 * Neither mode can enable the motors: there is no call to do it in this file or in the CLI unit.
 * Every way out zeroes the base and closes the strip.
 */

#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "duneos/bin_args.h"
#include "duneos/libdune.h"
#include "duneos/m5bala.h"

#include "../bala/bala_conf.h"
#include "../bala/bala_hw.h"
#include "../bala/bala_led_board.h"
#include "bala_led_cli.h"
#include "../bala/bala_run.h"

extern void duneos_exit(int code);
extern int  usleep(unsigned int useconds);

static volatile sig_atomic_t s_term;
static bala_hw_t   s_hw;
static bala_run_t  s_run;
static bala_conf_t s_conf;
static bala_led_batt_t s_batt;

static void on_signal(int sig)
{
    s_term = sig;
}

static void say(const char *s)
{
    (void)write(STDOUT_FILENO, s, strlen(s));
}

static void out_line(void *octx, const char *line)
{
    (void)octx;
    say(line);
    say("\r\n");
}

static void klog_zero(const char *reason)
{
    char line[64];
    int n = snprintf(line, sizeof(line), "bala: motors 0 (%s)\n", reason);
    int fd = open("/dev/klog", O_WRONLY);
    if (fd < 0) return;
    (void)write(fd, line, (size_t)n);
    close(fd);
}

static void load_conf(void)
{
    s_conf = bala_conf_default();
    char path[64];
    if (duneos_data_path_lookup("bala", "bala.conf", path, sizeof(path)) != 0) return;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return;
    char buf[640];
    int n = (int)read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return;
    buf[n] = '\0';
    (void)bala_conf_parse(&s_conf, buf);
}

static void read_battery(bala_led_in_t *in)
{
    bala_led_board_battery(&s_batt, in);
}

static uint32_t clk_now(void *ctx)
{
    (void)ctx;
    return bala_led_mono_ms();
}

static void clk_sleep(void *ctx, unsigned ms)
{
    (void)ctx;
    usleep(ms * 1000u);
}

void app_main(void)
{
    char abuf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8], *cwd;
    int argc = duneos_bin_args(abuf, sizeof(abuf), &cwd, argv, 8);
    s_hw.base_fd = -1;

    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);

    bool demo = argc >= 2 && !strcmp(argv[1], "demo");
    bool watch = argc >= 2 && !strcmp(argv[1], "watch");
    if (!demo && !watch) {
        say(BALA_LED_USAGE "\r\n");
        duneos_exit(2);
    }

    load_conf();
    bala_led_cli_t c;
    memset(&c, 0, sizeof(c));
    c.geom = bala_led_board_geom();
    bala_led_board_theme(&c.accent, &c.fg, &c.back);
    c.battery = read_battery;
    bala_led_dev_t *dev = bala_led_board_new(true, s_conf.led_brightness);
    c.dev = dev;
    c.stop = &s_term;

    int rc;
    if (demo) {
        bala_led_clock_t clk = { NULL, clk_now, clk_sleep };
        rc = bala_led_cli_demo(&c, &clk, argc, argv, out_line, NULL);
    } else {
        rc = 1;
        if (bala_hw_open(&s_hw) == 0) rc = bala_led_cli_watch(&c, &s_run, &s_hw, &s_conf, argc, argv, out_line, NULL);
        else say("bala_leds: IMU or base missing (try `bala probe`)\r\n");
        if (s_hw.base_fd >= 0) (void)m5bala_stop(s_hw.base_fd);
        klog_zero("leds");
        bala_hw_close(&s_hw);
    }
    bala_led_board_free(dev);
    duneos_exit(rc);
}
