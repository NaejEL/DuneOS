#pragma once

/*
 * DuneOS Hardware Interface — infrared receive capture.
 *
 * Pure-C API: no esp_err_t, no SDK types. The ESP-IDF implementation, on the
 * RMT receiver, lives in arch/xtensa_esp32s3/hal/hal_ir.c. One receiver exists
 * at a time. Errors follow ADR 001: 0 on success, -errno on failure.
 */

#include <stdbool.h>
#include <stdint.h>

/*
 * Called from interrupt context. run() receives every captured level run in
 * order — level is the raw pin level, 0 or 1, before any polarity is applied —
 * and may be called across several hardware chunks for one long frame.
 * frame_end() follows the last run of a frame, once the line has idled for the
 * timeout; it returns true when it woke a task that must preempt the ISR.
 */
typedef struct {
    void (*run)(void *ctx, int level, uint32_t duration_us);
    bool (*frame_end)(void *ctx);
} duneos_hal_ir_rx_ops_t;

/* Claims the receiver on `pin` and starts capturing. -EBUSY if it is already
 * started, -EINVAL on a bad pin or timeout, -ENOMEM / -ENODEV when the
 * peripheral cannot be allocated. */
int duneos_hal_ir_rx_start(int pin, uint32_t timeout_us,
                           const duneos_hal_ir_rx_ops_t *ops, void *ctx);

/* Takes effect from the next frame. -EINVAL above the hardware's bound. */
int duneos_hal_ir_rx_set_timeout(uint32_t timeout_us);

/* Stops capturing and releases the peripheral. Safe to call when stopped.
 * -EBUSY when the peripheral refused to be released: the receiver stays
 * claimed, and a later call retries the release. */
int duneos_hal_ir_rx_stop(void);
