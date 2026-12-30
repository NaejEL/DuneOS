/*
 * /dev/ttyGS0 on the chip's own USB: TinyUSB's CDC class under the same transmit policy (cdc_tx.c), locks
 * (drv_usb_cdc_sync.c) and speed touch (usb_touch.c) as the Espressif boards. TinyUSB is built without an OS
 * layer: only the USB task calls it, and every other task talks to the two rings here.
 */
#include "tusb.h"

#include "board_config.h"
#include "kernel_platform.h"
#include "usb_task.h"

#include <errno.h>
#include <string.h>

#include "duneos/dev_driver.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/liveness_guard.h"
#include "duneos/supervisor.h"
#include "duneos/sys_backend.h"
#include "duneos/usb_touch.h"

#include "drivers/termios_dev.h"
#include "drivers/usb/cdc_tx.h"
#include "drivers/usb/drv_usb_cdc_sync.h"

#define RX_RING         512u    /* powers of two */
#define TX_RING         1024u
#define READ_WAIT_MS    100u
#define SERIAL_CHARS    16u
#define IDLE_POLL_US    1000u
#define BUSY_POLL_US    100u    /* one 64-byte packet a poll */

static const char *TAG = "usb";

/* --- Descriptors ------------------------------------------------------------ */

static const tusb_desc_device_t s_device = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = DUNEOS_USB_VID,
    .idProduct = DUNEOS_USB_PID,
    .bcdDevice = 0x0100,
    .iManufacturer = 1,
    .iProduct = 2,
    .iSerialNumber = 3,
    .bNumConfigurations = 1,
};

enum { ITF_CDC, ITF_CDC_DATA, ITF_COUNT };
enum { EP_CDC_NOTIFY = 0x81, EP_CDC_OUT = 0x02, EP_CDC_IN = 0x82 };

static const uint8_t s_configuration[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_COUNT, 0, TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN, 0, 250),
    TUD_CDC_DESCRIPTOR(ITF_CDC, 4, EP_CDC_NOTIFY, 8, EP_CDC_OUT, EP_CDC_IN, 64),
};

static char s_serial[SERIAL_CHARS + 1u];

const uint8_t *tud_descriptor_device_cb(void)
{
    return (const uint8_t *)&s_device;
}

const uint8_t *tud_descriptor_configuration_cb(uint8_t index)
{
    (void)index;
    return s_configuration;
}

const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    static uint16_t utf16[32];
    const char *const strings[] = { "", "DuneOS", DUNEOS_BOARD_NAME, s_serial, "DuneOS shell" };
    (void)langid;
    unsigned len = 1;
    if (index == 0) {
        utf16[1] = 0x0409;
    } else {
        if (index >= sizeof(strings) / sizeof(strings[0])) return NULL;
        for (len = 0; len < 31u && strings[index][len]; len++) utf16[1 + len] = (uint8_t)strings[index][len];
    }
    utf16[0] = (uint16_t)(TUSB_DESC_STRING << 8 | (2u * len + 2u));
    return utf16;
}

uint32_t tusb_time_millis_api(void)
{
    return (uint32_t)(duneos_hal_monotonic_us() / 1000u);
}

/* --- Receive ----------------------------------------------------------------- */

/* One token of the sync file's semaphore per byte in the receive ring. cdc_rx_enter() guards both rings. */
static uint8_t            s_ring[RX_RING];
static volatile unsigned  s_head, s_tail;
static uint8_t            s_tx_ring[TX_RING];
static volatile unsigned  s_tx_head, s_tx_tail;
static volatile bool      s_up, s_dtr;
static duneos_usb_touch_t s_touch;

/* What does not fit stays in TinyUSB's FIFO, and the host waits. */
static bool receive(void)
{
    uint8_t buf[64];
    unsigned room = RX_RING - (s_head - s_tail);
    if (!room || !tud_cdc_available()) return false;
    uint32_t n = tud_cdc_read(buf, room < sizeof(buf) ? room : sizeof(buf));
    cdc_rx_enter();
    for (uint32_t i = 0; i < n; i++) s_ring[s_head++ % RX_RING] = buf[i];
    cdc_rx_exit();
    while (n--) cdc_rx_give();
    return true;
}

static bool transmit(void)
{
    uint8_t buf[64];
    unsigned n = 0, room = tud_cdc_write_available();
    if (!tud_cdc_connected()) return false;
    cdc_rx_enter();
    while (n < room && n < sizeof(buf) && s_tx_tail != s_tx_head) buf[n++] = s_tx_ring[s_tx_tail++ % TX_RING];
    bool more = s_tx_tail != s_tx_head;
    cdc_rx_exit();
    if (n) tud_cdc_write(buf, n);
    tud_cdc_write_flush();
    return n || more;
}

void tud_cdc_line_state_cb(uint8_t itf, bool dtr, bool rts)
{
    (void)itf;
    s_dtr = dtr;
    switch (duneos_usb_touch_line_state(&s_touch, dtr, rts)) {
    case DUNEOS_USB_TOUCH_DOWNLOAD: platform_reboot_to_drive();
    case DUNEOS_USB_TOUCH_REBOOT:   duneos_sys_restart();
    default: break;
    }
}

void tud_cdc_line_coding_cb(uint8_t itf, const cdc_line_coding_t *coding)
{
    (void)itf;
    duneos_usb_touch_line_coding(&s_touch, coding->bit_rate);
}

unsigned usb_poll(void)
{
    tud_int_handler(0);
    tud_task();
    bool busy = receive();
    return transmit() || busy ? BUSY_POLL_US : IDLE_POLL_US;
}

static ssize_t tty_read(duneos_devfd_t *fd, void *dst, size_t size)
{
    (void)fd;
    if (!s_up) {
        errno = EIO;
        return -1;
    }
    uint8_t *out = dst;
    size_t n = 0;
    while (n < size && cdc_rx_take(n ? 0 : READ_WAIT_MS)) {
        cdc_rx_enter();
        out[n++] = s_ring[s_tail++ % RX_RING];
        cdc_rx_exit();
    }
    return (ssize_t)n;
}

/* --- Transmit ----------------------------------------------------------------- */

static bool tx_lock(void *ctx, uint32_t ms)
{
    (void)ctx;
    return cdc_tx_lock(ms, ms == CDC_SEND_LOCK_FOREVER);
}

static size_t tx_queue(void *ctx, const uint8_t *p, size_t n)
{
    (void)ctx;
    size_t took = 0;
    cdc_rx_enter();
    while (took < n && s_tx_head - s_tx_tail < TX_RING) s_tx_ring[s_tx_head++ % TX_RING] = p[took++];
    cdc_rx_exit();
    return took;
}

static void     tx_unlock(void *ctx) { (void)ctx; cdc_tx_unlock(); }
static size_t   tx_space(void *ctx)  { (void)ctx; return TX_RING - (s_tx_head - s_tx_tail); }
static void     tx_flush(void *ctx)  { (void)ctx; }
static bool     tx_dtr(void *ctx)    { (void)ctx; return s_dtr; }
static uint32_t tx_now_ms(void *ctx) { (void)ctx; return tusb_time_millis_api(); }
static void     tx_yield(void *ctx)  { (void)ctx; cdc_sync_yield(); }

static int tx_enter(void *ctx)
{
    (void)ctx;
    return duneos_liveness_guard_enter("cdc/tx", DUNEOS_LIVENESS_CDC_FLUSH_MS);
}

static void tx_progress(void *ctx, int token) { (void)ctx; duneos_liveness_guard_progress(token); }
static void tx_leave(void *ctx, int token)    { (void)ctx; duneos_liveness_guard_leave(token); }

static const duneos_cdc_tx_ops_t s_tx = {
    .lock = tx_lock, .unlock = tx_unlock, .queue = tx_queue, .space = tx_space, .flush = tx_flush, .dtr = tx_dtr,
    .now_ms = tx_now_ms, .yield = tx_yield, .section_enter = tx_enter, .section_progress = tx_progress,
    .section_leave = tx_leave,
};

static ssize_t tty_write(duneos_devfd_t *fd, const void *src, size_t size)
{
    (void)fd;
    if (s_up) duneos_cdc_tx_write(&s_tx, NULL, src, size);
    return (ssize_t)size;
}

void duneos_sys_console_write(const char *text, size_t n)
{
    if (s_up) duneos_cdc_tx_log(&s_tx, NULL, text, n);
}

/* --- The device --------------------------------------------------------------- */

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

static int tty_open(duneos_devfd_t *fd, int flags)
{
    (void)fd;
    (void)flags;
    return s_up ? 0 : -ENODEV;
}

static int tty_close(duneos_devfd_t *fd)
{
    (void)fd;
    return 0;
}

bool drv_usb_boot_wants_tinyusb(void)
{
    return true;
}

/* No second USB device on this chip, so never called. */
void drv_usb_mode_b_console(void)
{
}

static void name_after_chip(void)
{
    static const char hex[] = "0123456789ABCDEF";
    uint8_t id[SERIAL_CHARS / 2u];
    platform_chip_id(id, sizeof(id));
    for (unsigned i = 0; i < SERIAL_CHARS; i++) s_serial[i] = hex[id[i / 2u] >> (i % 2u ? 0 : 4) & 0xFu];
}

void drv_usb_preinit(void)
{
    if (cdc_sync_init(RX_RING) != 0) {
        klog_e(TAG, "no memory for the USB console");
        return;
    }
    duneos_usb_touch_init(&s_touch);
    name_after_chip();
    tusb_rhport_init_t init = { .role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_AUTO };
    if (!tusb_init(0, &init)) {
        klog_e(TAG, "the USB controller did not start");
        return;
    }
    s_up = usb_task_start() == 0;
}

void drv_usb_cdc_register(void)
{
    static const duneos_dev_driver_t drv = {
        .name = "ttyGS0", .open = tty_open, .close = tty_close, .read = tty_read, .write = tty_write,
        .ioctl = tty_ioctl,
    };
    const duneos_hal_uart_line_t line = { .baud_rate = 115200, .data_bits = 8,
                                          .parity = DUNEOS_HAL_UART_PARITY_NONE, .stop_bits = 1 };
    duneos_termios_from_line(&line, &s_tio);
    duneos_dev_register(&drv);
}

void duneos_reboot_download(void)
{
    platform_reboot_to_drive();
}

/* There is one USB mode here: nothing to choose for the next boot. */
void duneos_usb_set_boot_mode(int mode)
{
    (void)mode;
    klog_w(TAG, "this board has one USB mode");
}
