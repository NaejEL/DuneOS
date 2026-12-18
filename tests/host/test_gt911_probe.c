/*
 * gt911_core.c, the shipped bring-up and service pass, over a stub bus, GPIO
 * and clock built here. The only register ever written must be 0x814E.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "gt911_core.h"
#include "tassert.h"

typedef struct {
    int      present;            /* 0 none, else the address that answers */
    char     product[4];
    int      read_calls;
    int      write_calls;
    uint16_t written_reg[8];
    uint8_t  written_val[8];
    char     pin_log[16][24];
    int      pin_n;
    int      started;
    int      start_int_mode;
    int      info_logs, warn_logs;
    char     last_info[160];
    char     status_frame[GT911_READ_MAX];
    int      pushed;
    int      delays;
} stub_t;

static int s_read(void *c, uint8_t addr, uint16_t reg, uint8_t *buf, uint16_t len)
{
    stub_t *s = c;
    s->read_calls++;
    if (addr != s->present) return -EIO;
    memset(buf, 0, len);
    if (reg == GT911_REG_PRODUCT) {
        memcpy(buf, s->product, 4);
        buf[4] = 0x60; buf[5] = 0x10;
        buf[6] = 0xe0; buf[7] = 0x01;     /* 480 */
        buf[8] = 0x20; buf[9] = 0x03;     /* 800 */
    } else if (reg == GT911_REG_STATUS) {
        memcpy(buf, s->status_frame, len);
    }
    return 0;
}

static int s_write(void *c, uint8_t addr, uint16_t reg, const uint8_t *buf, uint16_t len)
{
    stub_t *s = c;
    (void)addr; (void)len;
    if (s->write_calls < 8) {
        s->written_reg[s->write_calls] = reg;
        s->written_val[s->write_calls] = buf[0];
    }
    s->write_calls++;
    return 0;
}

static int s_drive(void *c, int pin, int level)
{
    stub_t *s = c;
    snprintf(s->pin_log[s->pin_n++], 24, "d%d=%d", pin, level);
    return 0;
}

static int s_release(void *c, int pin)
{
    stub_t *s = c;
    snprintf(s->pin_log[s->pin_n++], 24, "r%d", pin);
    return 0;
}

static void s_delay(void *c, uint32_t ms) { (void)ms; ((stub_t *)c)->delays++; }

static int s_start(void *c, const gt911_info_t *info)
{
    stub_t *s = c;
    s->started++;
    s->start_int_mode = info->int_mode;
    return 0;
}

static void s_push(void *c, const input_event_t *ev) { (void)ev; ((stub_t *)c)->pushed++; }

static void s_log(void *c, bool warn, const char *msg)
{
    stub_t *s = c;
    if (warn) s->warn_logs++;
    else { s->info_logs++; snprintf(s->last_info, sizeof(s->last_info), "%s", msg); }
}

static const gt911_ops_t OPS = {
    .i2c_read = s_read, .i2c_write = s_write, .gpio_drive = s_drive,
    .gpio_release = s_release, .delay_ms = s_delay, .start = s_start,
    .push = s_push, .log = s_log,
};

static stub_t fresh(int present, const char *product)
{
    stub_t s;
    memset(&s, 0, sizeof(s));
    s.present = present;
    memcpy(s.product, product, 4);
    return s;
}

static void only_status_register_written(const stub_t *s)
{
    for (int i = 0; i < s->write_calls && i < 8; i++)
        CHECK_INT(s->written_reg[i], GT911_REG_STATUS);
}

static void case_reset_then_declared_address(void)
{
    stub_t s = fresh(0x5D, "911\0");
    gt911_cfg_t cfg = { .addr = 0x5D, .rst_pin = 22, .int_pin = 21, .poll_ms = 10 };
    gt911_info_t info;
    CHECK_INT(gt911_bringup(&OPS, &s, &cfg, &info), 0);
    CHECK_INT(info.addr, 0x5D);
    CHECK_STR(info.product, "911");
    CHECK_INT(info.raw_w, 480);
    CHECK_INT(info.raw_h, 800);
    CHECK(info.int_mode);
    CHECK(info.reset_driven);
    CHECK_INT(s.started, 1);
    CHECK_INT(s.start_int_mode, 1);
    CHECK_INT(s.info_logs, 1);
    CHECK_INT(s.warn_logs, 0);
    CHECK(strstr(s.last_info, "0x5d") != NULL);
    CHECK(strstr(s.last_info, "id=911") != NULL);
    CHECK(strstr(s.last_info, "480x800") != NULL);
    CHECK(strstr(s.last_info, "mode=int") != NULL);
    CHECK(strstr(s.last_info, "reset=driven") != NULL);
    /* address select 0x5D: INT held low while RST rises, then INT released */
    CHECK_STR(s.pin_log[0], "d21=0");
    CHECK_STR(s.pin_log[1], "d22=0");
    CHECK_STR(s.pin_log[2], "d22=1");
    CHECK_STR(s.pin_log[3], "r21");
    only_status_register_written(&s);
}

static void case_address_select_for_0x14(void)
{
    stub_t s = fresh(0x14, "911\0");
    gt911_cfg_t cfg = { .addr = 0x14, .rst_pin = 22, .int_pin = 21 };
    gt911_info_t info;
    CHECK_INT(gt911_bringup(&OPS, &s, &cfg, &info), 0);
    CHECK_STR(s.pin_log[0], "d21=1");
    CHECK_INT(info.addr, 0x14);
}

static void case_other_address_answers(void)
{
    stub_t s = fresh(0x14, "9110");
    gt911_cfg_t cfg = { .addr = 0x5D, .rst_pin = -1, .int_pin = -1, .poll_ms = 10 };
    gt911_info_t info;
    CHECK_INT(gt911_bringup(&OPS, &s, &cfg, &info), 0);
    CHECK_INT(info.addr, 0x14);
    CHECK(!info.int_mode);
    CHECK(!info.reset_driven);
    CHECK_INT(s.pin_n, 0);
    CHECK(strstr(s.last_info, "mode=poll") != NULL);
    CHECK(strstr(s.last_info, "reset=not driven") != NULL);
    CHECK_INT(s.info_logs, 1);
}

static void case_no_answer_arms_nothing(void)
{
    stub_t s = fresh(0, "911\0");
    gt911_cfg_t cfg = { .addr = 0x5D, .rst_pin = 22, .int_pin = 21 };
    gt911_info_t info;
    CHECK_INT(gt911_bringup(&OPS, &s, &cfg, &info), -ENODEV);
    CHECK_INT(s.warn_logs, 1);
    CHECK_INT(s.info_logs, 0);
    CHECK_INT(s.started, 0);
    CHECK_INT(s.write_calls, 0);
}

static void case_wrong_product_is_no_answer(void)
{
    stub_t s = fresh(0x5D, "5688");
    gt911_cfg_t cfg = { .addr = 0x5D, .rst_pin = -1, .int_pin = -1 };
    gt911_info_t info;
    CHECK_INT(gt911_bringup(&OPS, &s, &cfg, &info), -ENODEV);
    CHECK_INT(s.warn_logs, 1);
    CHECK_INT(s.started, 0);
}

static void case_declared_range_overrides(void)
{
    stub_t s = fresh(0x5D, "911\0");
    gt911_cfg_t cfg = { .addr = 0x5D, .rst_pin = -1, .int_pin = -1, .raw_w = 320, .raw_h = 480 };
    gt911_info_t info;
    CHECK_INT(gt911_bringup(&OPS, &s, &cfg, &info), 0);
    CHECK_INT(info.raw_w, 320);
    CHECK_INT(info.raw_h, 480);
}

static void case_service_writes_only_the_status_register(void)
{
    stub_t s = fresh(0x5D, "911\0");
    gt911_track_t st = {0};
    gt911_xform_t xf = { .raw_w = 480, .raw_h = 800 };

    memset(s.status_frame, 0, sizeof(s.status_frame));
    s.status_frame[0] = 0x81;
    s.status_frame[1] = 1;
    s.status_frame[2] = 100;
    s.status_frame[4] = 200;
    CHECK_INT(gt911_service(&OPS, &s, 0x5D, &st, &xf), 0);
    CHECK_INT(s.pushed, 4);
    CHECK_INT(s.write_calls, 1);

    s.status_frame[0] = 0x00;
    CHECK_INT(gt911_service(&OPS, &s, 0x5D, &st, &xf), 0);
    CHECK_INT(s.pushed, 4);
    CHECK_INT(s.write_calls, 1);

    s.status_frame[0] = 0x80;
    CHECK_INT(gt911_service(&OPS, &s, 0x5D, &st, &xf), 0);
    CHECK_INT(s.pushed, 6);
    CHECK_INT(s.write_calls, 2);
    only_status_register_written(&s);
    CHECK_INT(s.written_val[0], 0);

    s.present = 0;
    CHECK_INT(gt911_service(&OPS, &s, 0x5D, &st, &xf), -EIO);
}

static void case_backoff_doubles_and_caps(void)
{
    uint32_t b = 0;
    uint32_t want[] = { 50, 100, 200, 400, 800, 1000, 1000 };
    for (unsigned i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
        b = gt911_backoff_next(b);
        CHECK_INT(b, want[i]);
    }
    CHECK_INT(gt911_backoff_next(10), GT911_BACKOFF_MIN_MS);
}

int main(void)
{
    case_reset_then_declared_address();
    case_address_select_for_0x14();
    case_other_address_answers();
    case_no_answer_arms_nothing();
    case_wrong_product_is_no_answer();
    case_declared_range_overrides();
    case_service_writes_only_the_status_register();
    case_backoff_doubles_and_caps();
    return t_report("test_gt911_probe");
}
