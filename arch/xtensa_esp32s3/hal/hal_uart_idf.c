/*
 * UART HAL backend on ESP-IDF's uart driver: the comparison backend of HAL-LL-01 (ADR 085),
 * built only when the comparison variable of arch.cmake asks for it, never in a
 * shipped image. The shipped one is hal_uart.c, on hal/uart_ll.h.
 */
#include "duneos/hal_uart.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

#include "driver/uart.h"
#include "esp_err.h"

#include <stdlib.h>
#include <errno.h>

static const char *TAG = "duneos/hal_uart";

#define DEFAULT_RX_BUF_SIZE 256

struct duneos_hal_uart {
    uart_port_t port;
};
static duneos_hal_uart_t *s_console;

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

    err = uart_set_pin((uart_port_t)cfg->port,
                       cfg->tx_pin, cfg->rx_pin,
                       UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (err != ESP_OK) {
        uart_driver_delete((uart_port_t)cfg->port);
        return NULL;
    }

    duneos_hal_uart_t *h = malloc(sizeof(*h));
    if (!h) {
        uart_driver_delete((uart_port_t)cfg->port);
        return NULL;
    }
    h->port = (uart_port_t)cfg->port;
    if (cfg->use_as_console && cfg->port == CONFIG_ESP_CONSOLE_UART_NUM) s_console = h;

    klog_i(TAG, "UART%d ready TX=%d RX=%d baud=%lu",
           cfg->port, cfg->tx_pin, cfg->rx_pin, (unsigned long)cfg->baud_rate);
    return h;
}

void duneos_hal_uart_deinit(duneos_hal_uart_t *h)
{
    if (!h) return;
    if (s_console == h) s_console = NULL;
    uart_driver_delete(h->port);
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

int duneos_hal_uart_take(duneos_hal_uart_t *h, void *buf, size_t len)
{
    int n = uart_read_bytes(h->port, buf, (uint32_t)len, 0);
    return n < 0 ? 0 : n;
}

int duneos_hal_uart_wait(duneos_hal_uart_t *h, uint32_t timeout_ms)
{
    size_t have = 0;
    uint32_t start = osal_uptime_ms();
    while (uart_get_buffered_data_len(h->port, &have) == ESP_OK && have == 0) {
        if (osal_uptime_ms() - start >= timeout_ms) return 0;
        osal_delay_ms(5);
    }
    return have != 0;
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

int duneos_hal_uart_console_write(const void *buf, size_t len)
{
    if (!s_console) { errno = ENODEV; return -1; }
    const char *p = buf;
    for (size_t i = 0; i < len; i++) uart_write_bytes(s_console->port, p[i] == '\n' ? "\r\n" : &p[i], p[i] == '\n' ? 2 : 1);
    return (int)len;
}

int duneos_hal_uart_console_read(void *buf, size_t len, bool nonblock)
{
    if (!s_console) { errno = ENODEV; return -1; }
    int n;
    do {
        n = duneos_hal_uart_read(s_console, buf, len);
    } while (n == 0 && !nonblock);
    if (n == 0) { errno = EWOULDBLOCK; return -1; }
    return n;
}

int duneos_hal_uart_console_wait(uint32_t timeout_ms)
{
    if (!s_console) { errno = ENODEV; return -1; }
    return duneos_hal_uart_wait(s_console, timeout_ms);
}

/* Read by hal_uart_probe.c to name the backend it measured. */
const char duneos_hal_uart_idf_marker = 1;
