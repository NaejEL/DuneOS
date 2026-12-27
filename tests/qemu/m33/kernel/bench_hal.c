/*
 * The chip half of the kernel bench: the clock, a console on the machine's first UART under the name of the USB
 * console, two file systems in RAM, and no pins. QEMU proves the logic, not a time.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "duneos/dev_driver.h"
#include "duneos/hal_flash.h"
#include "duneos/hal_gpio.h"
#include "duneos/hal_heap_map.h"
#include "duneos/hal_random.h"
#include "duneos/hal_sleep.h"
#include "duneos/hal_time.h"
#include "duneos/hal_uart.h"
#include "duneos/osal.h"
#include "duneos/supervisor.h"
#include "duneos/sys_backend.h"
#include "drivers/termios_dev.h"

#define R(a) (*(volatile uint32_t *)(uintptr_t)(a))

/* --- Time, chance ------------------------------------------------------------ */

uint64_t duneos_hal_monotonic_us(void)
{
    return dsched_port_now_us();
}

void duneos_hal_delay_us(uint32_t us)
{
    uint64_t end = dsched_port_now_us() + us + 1u;
    while (dsched_port_now_us() < end) {
    }
}

void duneos_hal_random_fill(void *buf, size_t len)
{
    static uint32_t s = 0x2545F491u;
    for (uint8_t *p = buf; len--; p++) {
        s = s * 1664525u + 1013904223u;
        *p = (uint8_t)(s >> 24);
    }
}

/* --- The file systems --------------------------------------------------------- */

extern uint8_t __disk_start[], __disk_end[];

struct duneos_hal_flash {
    const char *label;
    unsigned    half;
};

static const struct duneos_hal_flash s_zones[] = { { "sysbin", 0 }, { "userdata", 1 } };

static uint8_t *zone(const duneos_hal_flash_t *f)
{
    return __disk_start + f->half * ((size_t)(__disk_end - __disk_start) / 2u);
}

int duneos_hal_flash_open(const char *label, duneos_hal_flash_t **out)
{
    for (unsigned i = 0; i < 2; i++) {
        if (strcmp(label, s_zones[i].label) != 0) continue;
        *out = (duneos_hal_flash_t *)&s_zones[i];
        return 0;
    }
    return -ENOENT;
}

size_t duneos_hal_flash_size(const duneos_hal_flash_t *f)
{
    (void)f;
    return (size_t)(__disk_end - __disk_start) / 2u;
}

int duneos_hal_flash_read(const duneos_hal_flash_t *f, uint32_t off, void *buf, size_t n)
{
    memcpy(buf, zone(f) + off, n);
    return 0;
}

/* As flash does: a write can only clear bits. */
int duneos_hal_flash_write(const duneos_hal_flash_t *f, uint32_t off, const void *buf, size_t n)
{
    for (size_t i = 0; i < n; i++) zone(f)[off + i] &= ((const uint8_t *)buf)[i];
    return 0;
}

int duneos_hal_flash_erase(const duneos_hal_flash_t *f, uint32_t off, size_t n)
{
    memset(zone(f) + off, 0xFF, n);
    return 0;
}

/* --- The console ----------------------------------------------------------------- */

#define UART        0x40200000u
#define UART_STATE  (UART + 0x4u)
#define UART_CTRL   (UART + 0x8u)
#define UART_BAUD   (UART + 0x10u)
#define TX_FULL     1u
#define RX_FULL     2u
#define READ_WAIT   100u

static osal_mutex_t s_tx;

static ssize_t tty_read(duneos_devfd_t *fd, void *dst, size_t size)
{
    (void)fd;
    uint8_t *out = dst;
    size_t n = 0;
    for (unsigned waited = 0; !n && waited < READ_WAIT; waited++) {
        while (n < size && (R(UART_STATE) & RX_FULL)) out[n++] = (uint8_t)R(UART);
        if (!n) osal_delay_ms(1);
    }
    return (ssize_t)n;
}

static void put(const char *p, size_t n)
{
    while (n--) {
        while (R(UART_STATE) & TX_FULL) {
        }
        R(UART) = (uint8_t)*p++;
    }
}

static ssize_t tty_write(duneos_devfd_t *fd, const void *src, size_t size)
{
    (void)fd;
    osal_mutex_lock(s_tx);
    put(src, size);
    osal_mutex_unlock(s_tx);
    return (ssize_t)size;
}

static struct termios s_tio;

static int tty_ioctl(duneos_devfd_t *fd, int cmd, void *arg)
{
    static const duneos_termios_ops_t ops = {
        .arg_readable = duneos_supervisor_check_user_ptr,
        .arg_writable = duneos_supervisor_check_app_writable_ptr,
    };
    (void)fd;
    return duneos_termios_ioctl(&s_tio, &ops, NULL, cmd, arg);
}

static int tty_open(duneos_devfd_t *fd, int flags) { (void)fd; (void)flags; return 0; }
static int tty_close(duneos_devfd_t *fd)           { (void)fd; return 0; }

bool drv_usb_boot_wants_tinyusb(void);
void drv_usb_preinit(void);
void drv_usb_mode_b_console(void);
void drv_usb_cdc_register(void);
void duneos_usb_set_boot_mode(int mode);

bool drv_usb_boot_wants_tinyusb(void) { return true; }
void drv_usb_mode_b_console(void) {}

void drv_usb_preinit(void)
{
    R(UART_BAUD) = 16u;
    R(UART_CTRL) = 3u;
    s_tx = osal_mutex_create();
}

void drv_usb_cdc_register(void)
{
    static const duneos_dev_driver_t drv = { .name = "ttyGS0", .open = tty_open, .close = tty_close,
                                             .read = tty_read, .write = tty_write, .ioctl = tty_ioctl };
    const duneos_hal_uart_line_t line = { .baud_rate = 115200, .data_bits = 8, .stop_bits = 1 };
    duneos_termios_from_line(&line, &s_tio);
    duneos_dev_register(&drv);
}

void duneos_usb_set_boot_mode(int mode) { (void)mode; }

void duneos_sys_console_write(const char *text, size_t n)
{
    if (R(UART_CTRL)) put(text, n);
}

/* --- What the machine has not ------------------------------------------------------ */

int duneos_hal_gpio_count(void) { return 0; }

static int no_pin(void)
{
    errno = EINVAL;
    return -1;
}

int duneos_hal_gpio_set_dir(int g, duneos_gpio_dir_t d)       { (void)g; (void)d; return no_pin(); }
int duneos_hal_gpio_set_pull(int g, duneos_gpio_pull_t p)     { (void)g; (void)p; return no_pin(); }
int duneos_hal_gpio_release(int g, duneos_gpio_pull_t p)      { (void)g; (void)p; return no_pin(); }
int duneos_hal_gpio_revoke(int g)                             { (void)g; return no_pin(); }
int duneos_hal_gpio_get_level(int g)                          { (void)g; return no_pin(); }
int duneos_hal_gpio_set_level(int g, int v)                   { (void)g; (void)v; return no_pin(); }
int duneos_hal_gpio_set_intr(int g, duneos_gpio_intr_type_t t, duneos_gpio_isr_t f, void *a)
{
    (void)g; (void)t; (void)f; (void)a;
    return no_pin();
}

struct duneos_hal_uart { int none; };
duneos_hal_uart_t *duneos_hal_uart_init(const duneos_hal_uart_config_t *c) { (void)c; errno = ENODEV; return NULL; }
void duneos_hal_uart_deinit(duneos_hal_uart_t *h)                     { (void)h; }
int  duneos_hal_uart_read(duneos_hal_uart_t *h, void *b, size_t n)        { (void)h; (void)b; (void)n; return -1; }
int  duneos_hal_uart_write(duneos_hal_uart_t *h, const void *b, size_t n) { (void)h; (void)b; (void)n; return -1; }
int  duneos_hal_uart_take(duneos_hal_uart_t *h, void *b, size_t n)        { (void)h; (void)b; (void)n; return 0; }
int  duneos_hal_uart_wait(duneos_hal_uart_t *h, uint32_t ms)              { (void)h; (void)ms; return 0; }
int  duneos_hal_uart_flush_rx(duneos_hal_uart_t *h)                       { (void)h; return 0; }
int  duneos_hal_uart_drain(duneos_hal_uart_t *h, uint32_t ms)             { (void)h; (void)ms; return 0; }
int  duneos_hal_uart_configure(duneos_hal_uart_t *h, const duneos_hal_uart_line_t *l) { (void)h; (void)l; return -1; }

void     hal_heap_map_init(void)                       {}
int      hal_heap_map_pool(void **b, size_t *s)        { (void)b; (void)s; return -ENOTSUP; }
uint32_t hal_heap_map_added_caps(uintptr_t s)          { (void)s; return 0; }
int      hal_heap_map_report(char *b, size_t c)        { (void)b; (void)c; return 0; }

int  duneos_hal_sleep_arm_pin(int g, bool low)         { (void)g; (void)low; return -ENOTSUP; }
int  duneos_hal_sleep_arm_timer(uint32_t s)            { (void)s; return -ENOTSUP; }
void duneos_hal_sleep_disarm(void)                     {}
duneos_sleep_wake_t duneos_hal_sleep_wake(int *pin)    { *pin = -1; return DUNEOS_SLEEP_WAKE_NONE; }
