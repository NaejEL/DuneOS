/*
 * /sys/bus/iio from the shipped sources: the tree (vfs_sysfs.c), the driver (drv_iio_adc.c) and the
 * pin groups (pinmux.c), over a fake ADC and fake pads.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "tassert.h"
#include "battery/battery_adc.h"
#include "duneos/driver_init.h"
#include "duneos/hal_gpio.h"
#include "pinmux.h"
#include "duneos/sd_ioctl.h"
#include "duneos/vfs.h"
#include "vfs_sysfs.h"

void duneos_vfs_sd_info(struct sdctl_info *out) { memset(out, 0, sizeof(*out)); }

bool   klog_prev_boot(void) { return false; }
bool   klog_launches;
size_t klog_prev_boot_piece(uint32_t *at, char *buf, size_t n) { (void)at; (void)buf; (void)n; return 0; }

#define BE  duneos_sysfs_backend
#define CTX duneos_sysfs_fs()
#define D0  "/bus/iio/devices/iio:device0/"
#define D1  "/bus/iio/devices/iio:device1/"

struct duneos_hal_adc_s { duneos_hal_adc_config_t c; };
static struct duneos_hal_adc_s s_battery = { { .unit_id = 1, .channel = 9, .atten = DUNEOS_ADC_ATTEN_12DB } };
static struct duneos_hal_adc_s s_opened;
static int s_battery_up, s_live, s_opens, s_reads, s_err, s_released, s_refusals;

duneos_hal_adc_t *drv_battery_adc_handle(void) { return s_battery_up ? &s_battery : NULL; }
duneos_hal_adc_t *duneos_hal_adc_init(const duneos_hal_adc_config_t *cfg)
{
    CHECK_INT(cfg->atten, DUNEOS_ADC_ATTEN_12DB);
    s_opened.c = *cfg;
    s_live++;
    s_opens++;
    return &s_opened;
}
void duneos_hal_adc_deinit(duneos_hal_adc_t *a) { CHECK(a == &s_opened); s_live--; }
int duneos_hal_adc_read(duneos_hal_adc_t *a, int *out)
{
    s_reads++;
    if (s_err) return s_err;
    *out = (int)(a->c.unit_id * 1000 + a->c.channel);
    return 0;
}
int duneos_hal_adc_read_mv(duneos_hal_adc_t *a, int *out)
{
    int rc = duneos_hal_adc_read(a, out);
    if (rc == 0) *out *= 2;
    return rc;
}

int duneos_hal_gpio_release(int pin, duneos_gpio_pull_t pull) { (void)pull; s_released |= 1 << pin; return 0; }
int duneos_hal_gpio_revoke(int pin) { (void)pin; return 0; }
void klog_write(char level, const char *tag, const char *fmt, ...) { (void)tag; (void)fmt; s_refusals += level == 'W'; }
static duneos_driver_init_fn s_register;
void _duneos_driver_record(int prio, duneos_driver_init_fn init, const char *name) { (void)prio; (void)name; s_register = init; }

static int  nothing(void) { return 0; }
static void gone(void) { }
static const int8_t k_pins[] = { 2, 1 };
static const pinmux_fn_t k_uart = { .node = "ttyS1", .group = 0, .npins = 2, .pins = k_pins,
                                    .hw_init = nothing, .hw_deinit = gone };

static int cat(const char *path, char *buf, size_t n)
{
    int h = BE.open(CTX, path, O_RDONLY, 0);
    if (h < 0) return h;
    ssize_t got = BE.read(CTX, h, buf, n - 1);
    BE.close(CTX, h);
    if (got < 0) return (int)got;
    buf[got] = '\0';
    return 0;
}

static int list(const char *dir, char *out, size_t size)
{
    int   err = 0, n = 0;
    void *d   = BE.opendir(CTX, dir, &err);
    if (!d) return -err;
    out[0] = '\0';
    for (struct dirent *e; (e = BE.readdir(CTX, d)) != NULL; n++) {
        strncat(out, e->d_name, size - strlen(out) - 1);
        strncat(out, " ", size - strlen(out) - 1);
    }
    BE.closedir(CTX, d);
    return n;
}

static void test_nothing_is_there_before_the_driver(void)
{
    char buf[256];
    CHECK_INT(list("/bus/iio/devices", buf, sizeof(buf)), -ENOENT);
    CHECK_INT(cat(D0 "name", buf, sizeof(buf)), -ENOENT);
    CHECK_INT(list("/", buf, sizeof(buf)), 4);
    CHECK_STR(buf, "class block fs module ");
}

static void test_only_the_board_s_channels_are_listed(void)
{
    char buf[256];
    struct stat st;
    CHECK_INT(list("/", buf, sizeof(buf)), 5);
    CHECK_STR(buf, "class block fs bus module ");
    CHECK_INT(list("/bus/iio/devices", buf, sizeof(buf)), 2);
    CHECK_STR(buf, "iio:device0 iio:device1 ");
    CHECK_INT(list("/bus/iio/devices/iio:device0", buf, sizeof(buf)), 7);
    CHECK_STR(buf, "name in_voltage0_raw in_voltage0_input in_voltage1_raw in_voltage1_input "
                   "in_voltage9_raw in_voltage9_input ");
    CHECK_INT(list("/bus/iio/devices/iio:device1", buf, sizeof(buf)), 3);
    CHECK_STR(buf, "name in_voltage3_raw in_voltage3_input ");
    CHECK_INT(cat(D0 "in_voltage2_raw", buf, sizeof(buf)), -ENOENT);
    CHECK_INT(BE.open(CTX, D0 "in_voltage0_raw", O_WRONLY, 0), -EACCES);
    CHECK_INT(BE.stat(CTX, D0 "in_voltage0_raw", &st), 0);
    CHECK_INT(st.st_mode & 0777, 0444);
    CHECK_INT(s_reads, 0);
}

static void test_values(void)
{
    static const struct { const char *path, *want; } v[] = {
        { D0 "name", "adc1\n" },            { D1 "name", "adc2\n" },
        { D0 "in_voltage0_raw", "1000\n" }, { D0 "in_voltage0_input", "2000\n" },
        { D0 "in_voltage1_raw", "1001\n" }, { D0 "in_voltage1_input", "2002\n" },
        { D0 "in_voltage9_raw", "1009\n" }, { D0 "in_voltage9_input", "2018\n" },
        { D1 "in_voltage3_raw", "2003\n" }, { D1 "in_voltage3_input", "4006\n" },
    };
    char buf[32];
    for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
        CHECK_INT(cat(v[i].path, buf, sizeof(buf)), 0);
        CHECK_STR(buf, v[i].want);
    }
    CHECK_INT(s_reads, 8);      /* one sample per read, none for a name */
}

static void test_a_port_is_given_back_after_each_read(void)
{
    char buf[32];
    s_released = 0;
    CHECK_INT(cat(D0 "in_voltage1_raw", buf, sizeof(buf)), 0);
    CHECK_INT(s_released, 1 << 1 | 1 << 2);
    CHECK_INT(s_live, 0);
    CHECK_INT(pinmux_open(&k_uart), 0);
    pinmux_close(&k_uart);
}

static void test_a_held_port_answers_ebusy_and_the_battery_still_reads(void)
{
    char buf[32];
    CHECK_INT(pinmux_open(&k_uart), 0);
    s_released = s_opens = s_refusals = 0;
    CHECK_INT(cat(D0 "in_voltage0_raw", buf, sizeof(buf)), -EBUSY);
    CHECK_INT(cat(D0 "in_voltage1_input", buf, sizeof(buf)), -EBUSY);
    CHECK_INT(s_refusals, 2);
    CHECK_INT(cat(D0 "in_voltage9_raw", buf, sizeof(buf)), 0);
    CHECK_INT(cat(D1 "in_voltage3_raw", buf, sizeof(buf)), 0);
    CHECK_INT(s_opens, 1);
    CHECK_INT(s_released, 1 << 14);
    pinmux_close(&k_uart);
    CHECK_INT(cat(D0 "in_voltage0_raw", buf, sizeof(buf)), 0);
}

static void test_the_battery_channel_uses_the_battery_s_handle(void)
{
    char buf[32];
    s_opens = 0;
    CHECK_INT(cat(D0 "in_voltage9_input", buf, sizeof(buf)), 0);
    CHECK_INT(s_opens, 0);
    s_battery_up = 0;
    CHECK_INT(cat(D0 "in_voltage9_input", buf, sizeof(buf)), -ENODEV);
    s_battery_up = 1;
}

static void test_an_adc_error_reaches_the_reader_and_the_port_is_free(void)
{
    char buf[32];
    s_err = -ETIMEDOUT;
    CHECK_INT(cat(D0 "in_voltage0_raw", buf, sizeof(buf)), -ETIMEDOUT);
    CHECK_INT(cat(D0 "in_voltage9_input", buf, sizeof(buf)), -ETIMEDOUT);
    s_err = 0;
    CHECK_INT(s_live, 0);
    CHECK_INT(pinmux_open(&k_uart), 0);
    pinmux_close(&k_uart);
}

int main(void)
{
    test_nothing_is_there_before_the_driver();
    s_battery_up = 1;
    s_register();
    test_only_the_board_s_channels_are_listed();
    test_values();
    test_a_port_is_given_back_after_each_read();
    test_a_held_port_answers_ebusy_and_the_battery_still_reads();
    test_the_battery_channel_uses_the_battery_s_handle();
    test_an_adc_error_reaches_the_reader_and_the_port_is_free();
    return t_report("test_iio_adc");
}
