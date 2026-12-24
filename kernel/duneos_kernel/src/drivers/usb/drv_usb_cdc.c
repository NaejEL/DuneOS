/*
 * drv_usb_cdc.c — USB CDC-ACM VFS device (/dev/ttyGS0)
 *
 * TX path: mutex-serialized queue of every byte (cdc_tx.c) + zero-timeout flush.
 *
 * RX path: TinyUSB RX callback stores bytes in a plain C circular buffer;
 * a counting semaphore carries exactly one token per byte so that
 * cdc_read always advances the tail by exactly the number of bytes it
 * actually consumed.
 *
 * We deliberately avoid xRingbufferReceiveUpTo (BYTEBUF type) because
 * vRingbufferReturnItem advances the read pointer by the full contiguous
 * block, not by the caller's maxSize, silently dropping bytes when a USB
 * packet carries more than 1 character.  We also avoid xStreamBufferReceive
 * because it uses task notifications, which can conflict with other
 * FreeRTOS mechanisms active on the shell task.
 */

#include "duneos/klog.h"
#include "duneos/liveness_guard.h"
#include "duneos/dev_driver.h"

#include "tinyusb.h"
#include "tinyusb_cdc_acm.h"
#include "duneos/hal_time.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>

#include "board_config.h"
#include "drv_usb_cdc_priv.h"
#include "cdc_tx.h"
#include "../termios_dev.h"
#include "duneos/supervisor.h"

static const char *TAG = "duneos/usb_cdc";

#define CDC_RX_BUF_SIZE     512
#define CDC_READ_TIMEOUT_MS 100
#define CDC_BOOT_BAUD       115200u

/* -------------------------------------------------------------------------
 * TX — single mutex shared by cdc_write and s_cdc_log_vprintf.
 * ---------------------------------------------------------------------- */

static SemaphoreHandle_t s_write_mutex = NULL;

/* -------------------------------------------------------------------------
 * RX — plain circular byte buffer + counting semaphore.
 *
 * s_rx_sem: one token per byte in the buffer.  s_rx_head/tail protected by
 * s_rx_mux (portMUX, safe to take inside and outside ISR context).
 *
 * Invariant: semaphore count == (s_rx_head - s_rx_tail) % CDC_RX_BUF_SIZE
 * ---------------------------------------------------------------------- */

static uint8_t           s_rx_buf[CDC_RX_BUF_SIZE];
static volatile uint16_t s_rx_head   = 0;   /* write index (RX callback) */
static volatile uint16_t s_rx_tail   = 0;   /* read  index (cdc_read)   */
static SemaphoreHandle_t s_rx_sem    = NULL;
static portMUX_TYPE      s_rx_mux    = portMUX_INITIALIZER_UNLOCKED;
static bool              s_connected = false;
static duneos_usb_touch_t s_touch;

/* -------------------------------------------------------------------------
 * TinyUSB CDC callbacks
 * ---------------------------------------------------------------------- */

void drv_usb_cdc_rx_cb(int itf, cdcacm_event_t *event)
{
    (void)itf; (void)event;

    uint8_t buf[CONFIG_TINYUSB_CDC_RX_BUFSIZE];
    size_t  rx_size = 0;

    esp_err_t ret = tinyusb_cdcacm_read(TINYUSB_CDC_ACM_0, buf,
                                         sizeof(buf), &rx_size);
    if (ret != ESP_OK || rx_size == 0) return;

    /* Write bytes into the circular buffer, counting only stored bytes.
     * Give exactly one semaphore token per byte actually stored so the
     * semaphore count stays equal to (s_rx_head - s_rx_tail) % BUF_SIZE. */
    size_t stored = 0;
    portENTER_CRITICAL(&s_rx_mux);
    for (size_t i = 0; i < rx_size; i++) {
        uint16_t next = (s_rx_head + 1u) % CDC_RX_BUF_SIZE;
        if (next == s_rx_tail) break;   /* full — drop remaining bytes */
        s_rx_buf[s_rx_head] = buf[i];
        s_rx_head = next;
        stored++;
    }
    portEXIT_CRITICAL(&s_rx_mux);

    /* Give tokens AFTER the critical section to avoid priority inversion. */
    for (size_t i = 0; i < stored; i++) xSemaphoreGive(s_rx_sem);
}

void drv_usb_cdc_line_state_cb(int itf, cdcacm_event_t *event)
{
    (void)itf;
    bool dtr = event->line_state_changed_data.dtr;
    bool rts = event->line_state_changed_data.rts;
    s_connected = dtr;
    klog_d(TAG, "CDC line state: DTR=%d RTS=%d", dtr, rts);
    drv_usb_touch_perform(duneos_usb_touch_line_state(&s_touch, dtr, rts));
}

void drv_usb_cdc_line_coding_cb(int itf, cdcacm_event_t *event)
{
    (void)itf;
    duneos_usb_touch_line_coding(&s_touch,
                                 event->line_coding_changed_data.p_line_coding->bit_rate);
}

/* -------------------------------------------------------------------------
 * duneos_dev_driver_t callbacks — routes through devfs (/dev/ttyGS0)
 * ---------------------------------------------------------------------- */

static int cdc_open(duneos_devfd_t *fd, int flags)
{
    (void)fd; (void)flags;
#ifdef DUNEOS_USB_OTG_PHY
    /* Mode B never brings the CDC buffers up: the port exists but has nothing behind it. */
    if (!s_write_mutex) return -ENODEV;
#endif
    return 0;
}

static int cdc_close(duneos_devfd_t *fd)
{
    (void)fd;
    return 0;
}

static ssize_t cdc_read(duneos_devfd_t *fd, void *dst, size_t size)
{
    (void)fd;
    if (!s_rx_sem) { errno = EIO; return -1; }
    if (size == 0) return 0;

    uint8_t *out   = (uint8_t *)dst;
    size_t   total = 0;

    /* Block until the first byte arrives (or 100 ms timeout). */
    if (xSemaphoreTake(s_rx_sem, pdMS_TO_TICKS(CDC_READ_TIMEOUT_MS)) != pdTRUE)
        return 0;  /* timeout — shell_core treats 0 as idle */

    portENTER_CRITICAL(&s_rx_mux);
    out[total++] = s_rx_buf[s_rx_tail];
    s_rx_tail = (s_rx_tail + 1u) % CDC_RX_BUF_SIZE;
    portEXIT_CRITICAL(&s_rx_mux);

    /* Greedily drain any additional bytes the caller requested. */
    while (total < size) {
        if (xSemaphoreTake(s_rx_sem, 0) != pdTRUE) break;  /* non-blocking */
        portENTER_CRITICAL(&s_rx_mux);
        out[total++] = s_rx_buf[s_rx_tail];
        s_rx_tail = (s_rx_tail + 1u) % CDC_RX_BUF_SIZE;
        portEXIT_CRITICAL(&s_rx_mux);
    }

    return (ssize_t)total;
}

/* The host owns a CDC line: its rate and framing arrive as line coding and
 * change nothing here. A termios is accepted and reported back so a portable
 * program that configures its port still runs; it has no effect on the wire. */
static struct termios s_tio;

static int cdc_ioctl(duneos_devfd_t *fd, int cmd, void *arg)
{
    static const duneos_termios_ops_t ops = {
        .arg_readable = duneos_supervisor_check_user_ptr,
        .arg_writable = duneos_supervisor_check_app_writable_ptr,
    };
    (void)fd;
    return duneos_termios_ioctl(&s_tio, &ops, NULL, cmd, arg);
}

static bool tx_lock(void *ctx, uint32_t timeout_ms)
{
    (void)ctx;
    TickType_t ticks = timeout_ms == CDC_SEND_LOCK_FOREVER
                           ? portMAX_DELAY : pdMS_TO_TICKS(timeout_ms);
    return xSemaphoreTake(s_write_mutex, ticks) == pdTRUE;
}

static void tx_unlock(void *ctx)
{
    (void)ctx;
    xSemaphoreGive(s_write_mutex);
}

static size_t tx_queue(void *ctx, const uint8_t *p, size_t n)
{
    (void)ctx;
    return tinyusb_cdcacm_write_queue(TINYUSB_CDC_ACM_0, p, n);
}

static size_t tx_space(void *ctx)
{
    (void)ctx;
    return tud_cdc_n_write_available(TINYUSB_CDC_ACM_0);
}

static void tx_flush(void *ctx)
{
    (void)ctx;
    tinyusb_cdcacm_write_flush(TINYUSB_CDC_ACM_0, 0);
}

static bool tx_dtr(void *ctx)
{
    (void)ctx;
    return s_connected;
}

static uint32_t tx_now_ms(void *ctx)
{
    (void)ctx;
    return (uint32_t)(duneos_hal_monotonic_us() / 1000);
}

static void tx_yield(void *ctx)
{
    (void)ctx;
    vTaskDelay(1);
}

static int tx_section_enter(void *ctx)
{
    (void)ctx;
    return duneos_liveness_guard_enter("cdc/tx", DUNEOS_LIVENESS_CDC_FLUSH_MS);
}

static void tx_section_progress(void *ctx, int token)
{
    (void)ctx;
    duneos_liveness_guard_progress(token);
}

static void tx_section_leave(void *ctx, int token)
{
    (void)ctx;
    duneos_liveness_guard_leave(token);
}

static const duneos_cdc_tx_ops_t s_tx_ops = {
    .lock             = tx_lock,
    .unlock           = tx_unlock,
    .queue            = tx_queue,
    .space            = tx_space,
    .flush            = tx_flush,
    .dtr              = tx_dtr,
    .now_ms           = tx_now_ms,
    .yield            = tx_yield,
    .section_enter    = tx_section_enter,
    .section_progress = tx_section_progress,
    .section_leave    = tx_section_leave,
};

static ssize_t cdc_write(duneos_devfd_t *fd, const void *src, size_t size)
{
    (void)fd;
    if (!s_write_mutex) return (ssize_t)size;
    duneos_cdc_tx_write(&s_tx_ops, NULL, src, size);
    return (ssize_t)size;
}

/* -------------------------------------------------------------------------
 * klog → CDC redirect
 * ---------------------------------------------------------------------- */

static int s_cdc_log_vprintf(const char *fmt, va_list ap)
{
    char buf[256];
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    int len = (n > 0 && n < (int)sizeof(buf)) ? n : (int)sizeof(buf) - 1;
    if (!s_write_mutex) return n;
    duneos_cdc_tx_log(&s_tx_ops, NULL, buf, (size_t)len);
    return n;
}

void drv_usb_cdc_attach_log(void)
{
    esp_log_set_vprintf(s_cdc_log_vprintf);
}

/* -------------------------------------------------------------------------
 * Initialisation
 * ---------------------------------------------------------------------- */

void drv_usb_cdc_preinit(void)
{
    s_write_mutex = xSemaphoreCreateMutex();
    s_rx_sem      = xSemaphoreCreateCounting(CDC_RX_BUF_SIZE, 0);

    if (!s_write_mutex || !s_rx_sem) {
        klog_e(TAG, "mutex / semaphore alloc failed");
        return;
    }
    klog_d(TAG, "CDC RX circular buffer ready (%u B)", CDC_RX_BUF_SIZE);
}

#ifdef DUNEOS_USB_OTG_PHY
void drv_usb_cdc_disable(void)
{
    SemaphoreHandle_t m = s_write_mutex;
    s_write_mutex = NULL;
    if (m) vSemaphoreDelete(m);
}
#endif

void drv_usb_cdc_register(void)
{
    static const duneos_dev_driver_t drv = {
        .name  = "ttyGS0",
        .init  = NULL,
        .open  = cdc_open,
        .close = cdc_close,
        .read  = cdc_read,
        .write = cdc_write,
        .ioctl = cdc_ioctl,
    };
    const duneos_hal_uart_line_t boot_line = {
        .baud_rate = CDC_BOOT_BAUD,
        .data_bits = 8,
        .parity    = DUNEOS_HAL_UART_PARITY_NONE,
        .stop_bits = 1,
    };
    duneos_termios_from_line(&boot_line, &s_tio);
    duneos_dev_register(&drv);
}
