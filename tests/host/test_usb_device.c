/*
 * The USB device as a PC sees it: the shipped drv_usb_cdc.c, usb_desc.c and TinyUSB OS layer over
 * the real TinyUSB stack, on a fake controller this file plays the host through. CDC alone.
 */
#include "tusb.h"
#include "device/dcd.h"

#include "drv_usb_cdc_priv.h"
#include "duneos/dev_driver.h"
#include "usb_desc.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "../../arch/xtensa_esp32s3/hal/usb_out_start.h"
#include "tassert.h"

void drv_usb_cdc_register(void);

/* --- the kernel around the driver --------------------------------------------- */

static const duneos_dev_driver_t *s_dev;
static duneos_usb_touch_action_t  s_touched;

int  duneos_dev_register(const duneos_dev_driver_t *drv) { s_dev = drv; return 0; }
void drv_usb_touch_perform(duneos_usb_touch_action_t a) { if (a != DUNEOS_USB_TOUCH_NONE) s_touched = a; }
bool duneos_supervisor_check_user_ptr(const void *p, size_t n) { (void)p; (void)n; return true; }
bool duneos_supervisor_check_app_writable_ptr(const void *p, size_t n) { (void)p; (void)n; return true; }
int  duneos_liveness_guard_enter(const char *n, uint32_t ms) { (void)n; (void)ms; return 1; }
void duneos_liveness_guard_progress(int t) { (void)t; }
void duneos_liveness_guard_leave(int t) { (void)t; }
void klog_write(char level, const char *tag, const char *fmt, ...) { (void)level; (void)tag; (void)fmt; }

uint64_t duneos_hal_monotonic_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static void (*s_log)(const char *text, size_t n);
void duneos_sys_log_sink(void (*console)(const char *text, size_t n)) { s_log = console; }

static void log_line(const char *fmt, ...)
{
    char text[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    s_log(text, n < (int)sizeof(text) ? (size_t)n : sizeof(text) - 1);
}

const uint8_t  *tud_descriptor_device_cb(void) { return usb_desc_device; }
const uint8_t  *tud_descriptor_configuration_cb(uint8_t i) { (void)i; return usb_desc_configuration; }
const uint16_t *tud_descriptor_string_cb(uint8_t i, uint16_t l) { (void)l; return usb_desc_string(i, "A1B2C3D4E5F6"); }

/* --- the controller -------------------------------------------------------------- */

typedef struct {
    bool     open, armed, stalled;
    uint8_t *buf;
    uint16_t len;
} ep_t;

static ep_t s_ep[8][2];
static int  s_refused, s_address;
static int  s_ep0_unasked;          /* transfers on endpoint 0 while no control request runs */
static bool s_in_control;

static ep_t *ep(uint8_t addr) { return &s_ep[addr & 0x0F][addr >> 7]; }

bool dcd_init(uint8_t p, const tusb_rhport_init_t *i) { (void)p; (void)i; return true; }
void dcd_int_handler(uint8_t p) { (void)p; }
void dcd_int_enable(uint8_t p) { (void)p; }
void dcd_int_disable(uint8_t p) { (void)p; }
void dcd_remote_wakeup(uint8_t p) { (void)p; }
void dcd_sof_enable(uint8_t p, bool en) { (void)p; (void)en; }
void dcd_connect(uint8_t p) { (void)p; }
void dcd_disconnect(uint8_t p) { (void)p; }
bool dcd_deinit(uint8_t p) { (void)p; return true; }
bool dcd_edpt_iso_alloc(uint8_t p, uint8_t a, uint16_t n) { (void)p; (void)a; (void)n; return false; }
bool dcd_edpt_iso_activate(uint8_t p, const tusb_desc_endpoint_t *d) { (void)p; (void)d; return false; }

bool dcd_edpt_xfer(uint8_t p, uint8_t addr, uint8_t *buf, uint16_t n)
{
    (void)p;
    if ((addr & 0x0F) == 0 && !s_in_control) s_ep0_unasked++;
    if (!ep(addr)->open) { s_refused++; return false; }
    ep(addr)->buf = buf;
    ep(addr)->len = n;
    ep(addr)->armed = true;
    return true;
}

void dcd_set_address(uint8_t p, uint8_t a) { s_address = a; dcd_edpt_xfer(p, 0x80, NULL, 0); }

bool dcd_edpt_open(uint8_t p, const tusb_desc_endpoint_t *d)
{
    (void)p;
    ep(d->bEndpointAddress)->open = true;
    return true;
}

void dcd_edpt_close_all(uint8_t p) { (void)p; memset(&s_ep[1], 0, sizeof(s_ep) - sizeof(s_ep[0])); }
void dcd_edpt_stall(uint8_t p, uint8_t a) { (void)p; ep(a)->stalled = true; }
void dcd_edpt_clear_stall(uint8_t p, uint8_t a) { (void)p; ep(a)->stalled = false; }

/* --- the host -------------------------------------------------------------------------- */

static void run(void) { tud_task_ext(0, false); }

/* What the controller does at a bus reset: the interrupt closes everything at once, the USB task
 * hears of it later. */
static void bus_reset_irq(void)
{
    memset(s_ep, 0, sizeof(s_ep));
    s_ep[0][0].open = s_ep[0][1].open = true;
    dcd_event_bus_reset(0, TUSB_SPEED_FULL, true);
}

/* The packet of an armed IN endpoint, -1 when there is none. */
static int in_packet(uint8_t addr, uint8_t *out)
{
    ep_t *e = ep(addr);
    if (!e->armed) return -1;
    uint16_t n = e->len;
    if (n) memcpy(out, e->buf, n);
    e->armed = false;
    dcd_event_xfer_complete(0, addr, n, XFER_RESULT_SUCCESS, true);
    run();
    return n;
}

static bool out_packet(uint8_t addr, const void *data, uint16_t n)
{
    ep_t *e = ep(addr);
    if (!e->armed || n > e->len) return false;
    if (n) memcpy(e->buf, data, n);
    e->armed = false;
    dcd_event_xfer_complete(0, addr, n, XFER_RESULT_SUCCESS, true);
    run();
    return true;
}

/* One control request. IN: returns the bytes read into data; OUT: 0. -1: stalled. */
static int control(uint8_t type, uint8_t request, uint16_t value, uint16_t index, void *data, uint16_t len)
{
    const uint8_t setup[8] = { type, request, (uint8_t)value, (uint8_t)(value >> 8),
                               (uint8_t)index, (uint8_t)(index >> 8), (uint8_t)len, (uint8_t)(len >> 8) };
    int got = 0;
    ep(0x00)->stalled = ep(0x80)->stalled = false;
    s_in_control = true;
    dcd_event_setup_received(0, setup, true);
    run();
    if (ep(0x80)->stalled) { s_in_control = false; return -1; }
    if (type & 0x80) {
        while (got < len) {
            int n = in_packet(0x80, (uint8_t *)data + got);
            if (n < 0) break;
            got += n;
            if (n < 64) break;
        }
        CHECK(out_packet(0x00, NULL, 0));
    } else {
        if (len) CHECK(out_packet(0x00, data, len));
        uint8_t none[64];
        CHECK_INT(in_packet(0x80, none), 0);
    }
    s_in_control = false;
    return got;
}

static void enumerate(void)
{
    uint8_t buf[256];
    bus_reset_irq();
    run();
    CHECK_INT(control(0x80, 6, 0x0100, 0, buf, 18), 18);
    CHECK(memcmp(buf, usb_desc_device, 18) == 0);
    CHECK_INT(control(0x00, 5, 9, 0, NULL, 0), 0);
    CHECK_INT(s_address, 9);
    CHECK_INT(control(0x80, 6, 0x0200, 0, buf, 255), (int)usb_desc_configuration_len);
    CHECK(memcmp(buf, usb_desc_configuration, usb_desc_configuration_len) == 0);
    CHECK_INT(control(0x80, 6, 0x0303, 0x0409, buf, 255), 26);
    CHECK_INT(buf[2], 'A');
    CHECK_INT(control(0x80, 6, 0x0600, 0, buf, 10), -1);   /* full speed only: no device qualifier */
    CHECK_INT(control(0x00, 9, 1, 0, NULL, 0), 0);
    CHECK(tud_mounted());
    CHECK(ep(0x81)->open && ep(0x02)->open && ep(0x82)->open);
    CHECK(ep(0x02)->armed && ep(0x02)->len == 64);         /* one transfer per packet */
}

static void line(uint32_t rate, bool dtr)
{
    uint8_t coding[7] = { (uint8_t)rate, (uint8_t)(rate >> 8), (uint8_t)(rate >> 16), 0, 0, 0, 8 };
    CHECK_INT(control(0x21, 0x20, 0, 0, coding, 7), 0);
    CHECK_INT(control(0x21, 0x22, dtr ? 3 : 0, 0, NULL, 0), 0);
}

static duneos_devfd_t s_fd;

static size_t drain(char *out)
{
    size_t got = 0;
    for (int n; (n = in_packet(0x82, (uint8_t *)out + got)) >= 0;) got += (size_t)n;
    return got;
}

static void test_the_boot_log_never_reaches_endpoint_0(void)
{
    for (int i = 0; i < 20; i++) log_line("a boot line before any host, longer than one packet %060d\n", i);
    CHECK_INT(s_dev->write(&s_fd, "early", 5), 5);
    CHECK_INT(s_ep0_unasked, 0);

    /* The interrupt has seen the reset, the task has not. */
    enumerate();
    line(115200, true);
    for (int i = 0; i < 4; i++) log_line("left in the FIFO by a host that went away %060d\n", i);
    bus_reset_irq();
    log_line("between the reset and the task %060d\n", 1);
    CHECK_INT(s_ep0_unasked, 0);
    run();
    log_line("after the reset, before the configuration %060d\n", 1);
    CHECK_INT(s_ep0_unasked, 0);
}

static void test_bytes_both_ways(void)
{
    char buf[1024];
    enumerate();
    line(115200, true);
    (void)drain(buf);

    CHECK(out_packet(0x02, "ls\n", 3));
    CHECK_INT(s_dev->read(&s_fd, buf, sizeof buf), 3);
    CHECK(memcmp(buf, "ls\n", 3) == 0);

    /* A full packet is delivered without waiting for the next, and the next is accepted. */
    char full[64];
    memset(full, 'x', sizeof full);
    for (int i = 0; i < 6; i++) CHECK(out_packet(0x02, full, 64));
    CHECK_INT(s_dev->read(&s_fd, buf, sizeof buf), 6 * 64);

    CHECK_INT(s_dev->write(&s_fd, "hello", 5), 5);
    CHECK_INT((int)drain(buf), 5);
    CHECK(memcmp(buf, "hello", 5) == 0);

    /* A whole number of packets ends with an empty one, or the PC keeps waiting. */
    memset(buf, 'y', 128);
    CHECK_INT(s_dev->write(&s_fd, buf, 128), 128);
    int n, last = -1;
    while ((n = in_packet(0x82, (uint8_t *)buf)) >= 0) last = n;
    CHECK_INT(last, 0);
}

static void test_the_speed_touch(void)
{
    enumerate();
    s_touched = DUNEOS_USB_TOUCH_NONE;
    line(115200, true);
    line(115200, false);
    CHECK_INT(s_touched, DUNEOS_USB_TOUCH_NONE);
    line(1200, true);
    CHECK_INT(s_touched, DUNEOS_USB_TOUCH_NONE);
    line(1200, false);
    CHECK_INT(s_touched, DUNEOS_USB_TOUCH_DOWNLOAD);
    line(2400, true);
    line(2400, false);
    CHECK_INT(s_touched, DUNEOS_USB_TOUCH_REBOOT);
}

/* The cache lines of a finished OUT transfer (ESP32-P4): the pointer of endpoint 0 is past its end. */
static void test_the_lines_of_an_out_transfer(void)
{
    static _Alignas(64) uint8_t m[256];
    CHECK(usb_out_start(m + 7, m + 7, 64) == m);              /* a line coding */
    CHECK(usb_out_start(m + 64, m + 64, 64) == m);            /* a whole packet: not the next line */
    CHECK(usb_out_start(m + 129, m + 129, 64) == m + 128);
    CHECK(usb_out_start(m + 64, m + 7, 64) == m + 64);        /* another endpoint's buffer */
    CHECK(usb_out_start(NULL, NULL, 64) == NULL);
}

int main(void)
{
    test_the_lines_of_an_out_transfer();
    drv_usb_cdc_register();
    CHECK_INT(s_dev->open(&s_fd, 0), -ENODEV);
    drv_usb_cdc_preinit();
    CHECK_INT(s_dev->open(&s_fd, 0), 0);
    drv_usb_cdc_attach_log();

    const tusb_rhport_init_t init = { .role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_FULL };
    CHECK(tusb_init(0, &init));

    test_the_boot_log_never_reaches_endpoint_0();
    test_bytes_both_ways();
    test_the_speed_touch();
    CHECK_INT(s_ep0_unasked, 0);
    return t_report("test_usb_device");
}
