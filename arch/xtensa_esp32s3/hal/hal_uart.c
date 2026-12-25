/*
 * UART HAL backend — ESP-IDF implementation.
 * Bridges duneos/hal_uart.h to driver/uart.h.
 * ESP-IDF types stay completely inside this translation unit.
 */
#include "duneos/hal_uart.h"
#include "duneos/hal_usb.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

#include "driver/uart.h"
#include "hal/uart_periph.h"
#include "driver/uart_vfs.h"
#include "esp_err.h"

#include "freertos/FreeRTOS.h"
#include <stdlib.h>
#include <stdint.h>
#include <errno.h>

static const char *TAG = "duneos/hal_uart";

#define DEFAULT_RX_BUF_SIZE 256

struct duneos_hal_uart {
    uart_port_t port;
    int raw_tx;
    int raw_rx;
};

duneos_hal_uart_t *duneos_hal_uart_init(const duneos_hal_uart_config_t *cfg)
{
    uart_config_t uart_cfg = {
        .baud_rate  = (int)cfg->baud_rate,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    if (duneos_hal_usb_pin_bus(cfg->tx_pin) || duneos_hal_usb_pin_bus(cfg->rx_pin)) {
        klog_e(TAG, "UART%d: GPIO%d/%d is the live USB bus", cfg->port, cfg->tx_pin, cfg->rx_pin);
        return NULL;
    }

    size_t rx_buf = cfg->rx_buf_size ? cfg->rx_buf_size : DEFAULT_RX_BUF_SIZE;

    esp_err_t err = uart_driver_install((uart_port_t)cfg->port,
                                        (int)rx_buf, 0, 0, NULL, 0);
    if (err != ESP_OK) {
        klog_e(TAG, "uart_driver_install port=%d: %s",
               cfg->port, esp_err_to_name(err));
        return NULL;
    }

    err = uart_param_config((uart_port_t)cfg->port, &uart_cfg);
    if (err != ESP_OK) {
        uart_driver_delete((uart_port_t)cfg->port);
        return NULL;
    }

    /* The connector's pads are routed by hand: ESP-IDF's uart_set_pin() would clear the pad
     * bit of the OTG controller that owns them (usb_boot_mode.h, capability 5). */
    const bool tx_raw = duneos_hal_usb_pin_shared(cfg->tx_pin);
    const bool rx_raw = duneos_hal_usb_pin_shared(cfg->rx_pin);
    err = uart_set_pin((uart_port_t)cfg->port,
                       tx_raw ? UART_PIN_NO_CHANGE : cfg->tx_pin,
                       rx_raw ? UART_PIN_NO_CHANGE : cfg->rx_pin,
                       UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (tx_raw)
        duneos_hal_usb_pin_raw_out_signal(cfg->tx_pin,
                                          UART_PERIPH_SIGNAL(cfg->port, SOC_UART_PERIPH_SIGNAL_TX));
    if (rx_raw)
        duneos_hal_usb_pin_raw_in_signal(cfg->rx_pin,
                                         UART_PERIPH_SIGNAL(cfg->port, SOC_UART_PERIPH_SIGNAL_RX));
    if (err != ESP_OK) {
        uart_driver_delete((uart_port_t)cfg->port);
        return NULL;
    }

    /* Route VFS stdin/stdout/stderr through this UART when requested. */
    if (cfg->use_as_console)
        uart_vfs_dev_use_driver((uart_port_t)cfg->port);

    duneos_hal_uart_t *h = malloc(sizeof(*h));
    if (!h) {
        uart_driver_delete((uart_port_t)cfg->port);
        return NULL;
    }
    h->port = (uart_port_t)cfg->port;
    h->raw_tx = tx_raw ? cfg->tx_pin : -1;
    h->raw_rx = rx_raw ? cfg->rx_pin : -1;

    klog_i(TAG, "UART%d ready TX=%d RX=%d baud=%lu",
           cfg->port, cfg->tx_pin, cfg->rx_pin, (unsigned long)cfg->baud_rate);
    return h;
}

#ifdef CONFIG_DUNEOS_USB_COMMISSION
int duneos_hal_uart_loop_proof(duneos_hal_uart_t *h, size_t n)
{
    uint8_t out[256];
    uint8_t in[256];
    if (!h || h->raw_tx < 0 || h->raw_rx < 0 || n == 0 || n > sizeof(out)) {
        errno = EINVAL;
        return -1;
    }
    const uint32_t rx_sig = UART_PERIPH_SIGNAL(h->port, SOC_UART_PERIPH_SIGNAL_RX);
    for (size_t i = 0; i < n; i++)
        out[i] = (uint8_t)(i ^ 0x5A);

    uart_flush_input(h->port);
    duneos_hal_usb_pin_raw_in_signal(h->raw_tx, rx_sig);
    uart_write_bytes(h->port, out, n);
    uart_wait_tx_done(h->port, pdMS_TO_TICKS(500));
    int got = uart_read_bytes(h->port, in, n, pdMS_TO_TICKS(500));
    duneos_hal_usb_pin_raw_in_signal(h->raw_rx, rx_sig);
    uart_flush_input(h->port);
    if (got < 0) { errno = EIO; return -1; }

    int same = 0;
    for (int i = 0; i < got; i++)
        same += in[i] == out[i];
    return same;
}
#endif

void duneos_hal_uart_deinit(duneos_hal_uart_t *h)
{
    if (!h) return;
    uart_driver_delete(h->port);
    /* uart_release_pin() only lets go of the pads uart_set_pin() reserved. */
    if (h->raw_tx >= 0)
        duneos_hal_usb_pin_raw_release(h->raw_tx, 0);
    if (h->raw_rx >= 0) {
        duneos_hal_usb_pin_raw_in_signal_detach(UART_PERIPH_SIGNAL(h->port, SOC_UART_PERIPH_SIGNAL_RX));
        duneos_hal_usb_pin_raw_release(h->raw_rx, 0);
    }
    free(h);
}

int duneos_hal_uart_read(duneos_hal_uart_t *h, void *buf, size_t len)
{
    /* 100 ms timeout: returns 0 bytes (not -1) when RX is idle.
     * Allows read_line's idle-reprint timer and SHELL_FLUSH_ON_START to work.
     * portMAX_DELAY blocks forever — unsafe when garbage bytes can arrive
     * (e.g. floating RX pin on headless boards) and trigger spurious commands. */
    int n = uart_read_bytes(h->port, buf, (uint32_t)len, osal_ms_to_ticks(100));
    if (n < 0) { errno = EIO; return -1; }
    return n;
}

int duneos_hal_uart_write(duneos_hal_uart_t *h, const void *buf, size_t len)
{
    int n = uart_write_bytes(h->port, buf, len);
    if (n < 0) { errno = EIO; return -1; }
    return n;
}

int duneos_hal_uart_configure(duneos_hal_uart_t *h, const duneos_hal_uart_line_t *line)
{
    /* No board routes RTS/CTS to a UART, and enabling the flow control on an
     * unrouted pin would stall the transmitter on a floating CTS. */
    if (line->rts_cts) { errno = EINVAL; return -1; }

    static const uart_word_length_t k_bits[] = {
        [5] = UART_DATA_5_BITS, [6] = UART_DATA_6_BITS,
        [7] = UART_DATA_7_BITS, [8] = UART_DATA_8_BITS,
    };
    if (line->data_bits < 5 || line->data_bits > 8 ||
        line->stop_bits < 1 || line->stop_bits > 2) {
        errno = EINVAL;
        return -1;
    }

    uart_parity_t parity = UART_PARITY_DISABLE;
    if (line->parity == DUNEOS_HAL_UART_PARITY_EVEN) parity = UART_PARITY_EVEN;
    if (line->parity == DUNEOS_HAL_UART_PARITY_ODD)  parity = UART_PARITY_ODD;

    if (uart_set_baudrate(h->port, line->baud_rate) != ESP_OK ||
        uart_set_word_length(h->port, k_bits[line->data_bits]) != ESP_OK ||
        uart_set_parity(h->port, parity) != ESP_OK ||
        uart_set_stop_bits(h->port, line->stop_bits == 2 ? UART_STOP_BITS_2
                                                         : UART_STOP_BITS_1) != ESP_OK) {
        errno = EIO;
        return -1;
    }
    return 0;
}

int duneos_hal_uart_flush_rx(duneos_hal_uart_t *h)
{
    if (uart_flush_input(h->port) != ESP_OK) { errno = EIO; return -1; }
    return 0;
}

int duneos_hal_uart_drain(duneos_hal_uart_t *h, uint32_t timeout_ms)
{
    esp_err_t err = uart_wait_tx_done(h->port, osal_ms_to_ticks(timeout_ms));
    if (err == ESP_ERR_TIMEOUT) { errno = ETIMEDOUT; return -1; }
    if (err != ESP_OK)          { errno = EIO; return -1; }
    return 0;
}
