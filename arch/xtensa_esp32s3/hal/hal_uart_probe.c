/*
 * Comparison probe of HAL-LL-01 (chosen at configure time by the environment, arch.cmake): never in
 * a shipped image. After the UART driver has opened every port the board declares, it reads the
 * line registers back with the LL getters, and on the port that carries ESP-IDF's console it also
 * sends a known line straight into the FIFO and times it against the wire time of the baud rate.
 * The same file measures either backend, so the two transcripts differ only in the first line.
 */
#include "sdkconfig.h"
#include "board_config.h"

#if defined(DUNEOS_UART0_TX_PIN) || defined(DUNEOS_UART1_TX_PIN)

#include "duneos/driver_init.h"
#include "duneos/klog.h"

#include "ll_idf.h"

#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "hal/uart_ll.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define PROBE_TOL_PERCENT 5u
#define PROBE_IDLE_US     200000

static const char *TAG = "duneos/uart_probe";

extern const char duneos_hal_uart_idf_marker __attribute__((weak));

static void read_back(int port, uint32_t want_baud)
{
    uart_dev_t *hw = UART_LL_GET_HW(port);
    soc_module_clk_t src;
    uart_word_length_t bits;
    uart_parity_t parity;
    uart_stop_bits_t stop;

    uart_ll_get_sclk(hw, &src);
    uart_ll_get_data_bit_num(hw, &bits);
    uart_ll_get_parity(hw, &parity);
    uart_ll_get_stop_bits(hw, &stop);
    uint32_t baud = uart_ll_get_baudrate(hw, ll_clk_src_hz((int)src, false));
    uint32_t err = baud > want_baud ? baud - want_baud : want_baud - baud;

    klog_i(TAG, "uart%d: sclk=%d baud=%u want=%u data=%d parity=%d stop=%d tout=%u %s", port, (int)src,
           (unsigned)baud, (unsigned)want_baud, (int)bits, (int)parity, (int)stop,
           (unsigned)uart_ll_get_rx_tout_thr(hw),
           err * 100u <= want_baud * PROBE_TOL_PERCENT ? "ok" : "FAIL");
}

#if defined(DUNEOS_UART0_TX_PIN) && CONFIG_ESP_CONSOLE_UART_NUM == 0
static bool wait_idle(uart_dev_t *hw)
{
    int64_t end = esp_timer_get_time() + PROBE_IDLE_US;
    while (!uart_ll_is_tx_idle(hw)) {
        if (esp_timer_get_time() > end)
            return false;
    }
    return true;
}

/* The line goes into the FIFO by hand, in pieces the FIFO takes, and the time from the first byte
 * to the end of the last stop bit is read from the system timer: the divider is right when it is
 * the length of the line at the baud rate. */
static void time_line(int port, uint32_t baud)
{
    static const char line[] = "uart-probe: 0123456789 abcdefghijklmnopqrstuvwxyz\r\n";
    uart_dev_t *hw = UART_LL_GET_HW(port);
    size_t len = sizeof(line) - 1;

    if (!wait_idle(hw)) {
        klog_w(TAG, "uart%d: the transmitter never went idle", port);
        return;
    }
    int64_t t0 = esp_timer_get_time();
    size_t sent = 0;
    while (sent < len) {
        uint32_t room = uart_ll_get_txfifo_len(hw);
        uint32_t n = (len - sent) < room ? (uint32_t)(len - sent) : room;
        if (n) {
            uart_ll_write_txfifo(hw, (const uint8_t *)line + sent, n);
            sent += n;
        }
    }
    bool idle = wait_idle(hw);
    int64_t us = esp_timer_get_time() - t0;
    int64_t want = (int64_t)len * 10 * 1000000 / (int64_t)baud;
    int64_t err = us > want ? us - want : want - us;
    klog_i(TAG, "uart%d: %u bytes in %u us, wire time %u us %s", port, (unsigned)len, (unsigned)us,
           (unsigned)want, idle && err * 100 <= want * PROBE_TOL_PERCENT ? "ok" : "FAIL");
}
#endif

static void probe_run(void)
{
    klog_i(TAG, "backend=%s, esp-idf 6.1.1", &duneos_hal_uart_idf_marker ? "idf" : "ll");
#ifdef DUNEOS_UART0_TX_PIN
    read_back(0, DUNEOS_UART0_BAUD);
#if CONFIG_ESP_CONSOLE_UART_NUM == 0
    time_line(0, DUNEOS_UART0_BAUD);
#endif
#endif
#ifdef DUNEOS_UART1_TX_PIN
#ifndef DUNEOS_UART1_SHARED_ID
    read_back(1, DUNEOS_UART1_BAUD);
#endif
#endif
}

DUNEOS_DRIVER_REGISTER(9, probe_run);

#endif
