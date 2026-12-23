#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * cdc_tx.h — the CDC console's transmit policy, free of ESP-IDF, FreeRTOS and
 * TinyUSB so tests/host/test_cdc_tx.c compiles the shipped cdc_tx.c with gcc.
 * drv_usb_cdc.c supplies the hardware through duneos_cdc_tx_ops_t.
 *
 * The TinyUSB FIFO is 512 B and a queue call takes only what fits, so a write
 * larger than the free space, or one issued while a log burst fills the FIFO,
 * used to lose its tail. A write now queues every byte, waiting for the host to
 * drain the FIFO while it makes progress.
 */

/* A shell write gives up after this long without the FIFO accepting one byte. */
#define CDC_SEND_STALL_MS      200u

/* A log line waits this long for the write lock, then for FIFO space, then drops. */
#define CDC_SEND_LOG_LOCK_MS    10u
#define CDC_SEND_LOG_STALL_MS   20u

#define CDC_SEND_LOCK_FOREVER   UINT32_MAX

typedef struct {
    bool     (*lock)(void *ctx, uint32_t timeout_ms);
    void     (*unlock)(void *ctx);
    /* Bytes the FIFO accepted, possibly fewer than asked. */
    size_t   (*queue)(void *ctx, const uint8_t *p, size_t n);
    /* Free bytes in the FIFO. */
    size_t   (*space)(void *ctx);
    /* A zero-timeout flush: it must never block. */
    void     (*flush)(void *ctx);
    bool     (*dtr)(void *ctx);
    uint32_t (*now_ms)(void *ctx);
    /* Gives the CPU away for about a tick: the wait never spins. */
    void     (*yield)(void *ctx);
    int      (*section_enter)(void *ctx);
    void     (*section_progress)(void *ctx, int token);
    void     (*section_leave)(void *ctx, int token);
} duneos_cdc_tx_ops_t;

/* One whole write, atomic with respect to every other writer. Always returns
 * with the write done or abandoned after a stall; the caller reports `size`. */
void duneos_cdc_tx_write(const duneos_cdc_tx_ops_t *ops, void *ctx,
                         const void *src, size_t size);

/* A log line: queued only when the whole line fits, so no fragment is ever left
 * without its newline; lost when the lock or the FIFO does not free up. */
void duneos_cdc_tx_log(const duneos_cdc_tx_ops_t *ops, void *ctx,
                       const void *src, size_t size);
