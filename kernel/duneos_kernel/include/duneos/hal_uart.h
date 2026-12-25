#pragma once

/*
 * DuneOS Hardware Interface — UART
 *
 * Pure-C API: no esp_err_t, no proprietary types.
 * The ESP-IDF implementation lives in arch/xtensa_esp32s3/hal/hal_uart.c.
 *
 * Returns: 0 / pointer on success; -1 / NULL on failure (sets errno).
 */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

typedef struct duneos_hal_uart duneos_hal_uart_t;

typedef struct {
    int      port;           /* UART port number (e.g. 0 for UART0)          */
    uint32_t baud_rate;
    int      tx_pin;         /* GPIO number; -1 = leave unchanged            */
    int      rx_pin;         /* GPIO number; -1 = leave unchanged            */
    size_t   rx_buf_size;    /* RX ring buffer bytes; 0 = use driver default */
    bool     use_as_console; /* Route fd 0/1/2 through this UART             */
} duneos_hal_uart_config_t;

duneos_hal_uart_t *duneos_hal_uart_init  (const duneos_hal_uart_config_t *cfg);
void               duneos_hal_uart_deinit(duneos_hal_uart_t *h);

/* Returns bytes transferred on success, -1 on error (errno set). */
int duneos_hal_uart_read (duneos_hal_uart_t *h, void       *buf, size_t len);
int duneos_hal_uart_write(duneos_hal_uart_t *h, const void *buf, size_t len);

/* The line settings a termios maps onto. Everything the hardware needs and
 * nothing of the C library: 8N1 is {8, NONE, 1}. */
typedef enum {
    DUNEOS_HAL_UART_PARITY_NONE,
    DUNEOS_HAL_UART_PARITY_EVEN,
    DUNEOS_HAL_UART_PARITY_ODD,
} duneos_hal_uart_parity_t;

typedef struct {
    uint32_t                 baud_rate;
    uint8_t                  data_bits;   /* 5..8 */
    duneos_hal_uart_parity_t parity;
    uint8_t                  stop_bits;   /* 1 or 2 */
    bool                     rts_cts;     /* hardware flow control */
} duneos_hal_uart_line_t;

/* Reconfigure a running port. -1 with errno EINVAL for a setting the port
 * cannot do (rts_cts on a port with no RTS/CTS pins routed). */
int duneos_hal_uart_configure(duneos_hal_uart_t *h, const duneos_hal_uart_line_t *line);

#ifdef CONFIG_DUNEOS_USB_COMMISSION
/* The commissioning kernel's proof that a UART works with no wire on its pads: its receive signal
 * is routed to its own TX pad, `n` (at most 256) bytes are sent and read back, and the receive pad
 * is routed again. Returns the bytes that came back equal, -1 with errno on a port that has no raw pads. */
int duneos_hal_uart_loop_proof(duneos_hal_uart_t *h, size_t n);
#endif

/* Drop what the receive side holds. */
int duneos_hal_uart_flush_rx(duneos_hal_uart_t *h);

/* Wait until the transmitter is idle, at most timeout_ms. -1 with errno
 * ETIMEDOUT when it is not. */
int duneos_hal_uart_drain(duneos_hal_uart_t *h, uint32_t timeout_ms);
