#pragma once

/*
 * DuneOS Hardware Interface — infrared capture and emit.
 *
 * Pure-C API: no esp_err_t, no SDK types. The ESP-IDF implementation, on the
 * RMT receiver and transmitter, lives in arch/xtensa_esp32s3/hal/hal_ir.c. One
 * receiver per consumer (the remote's, and the sub-GHz capture's on a board
 * that builds it) and one transmitter exist at a time; each uses its own RMT
 * channel. Errors follow ADR 001: 0 on success, -errno on failure.
 */

#include <stdbool.h>
#include <stddef.h>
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
    /* Optional. Called after the runs of every hardware chunk that does not
     * end the frame, so a line that never idles can still wake its reader;
     * returns true when it woke a task that must preempt the ISR. */
    bool (*chunk_end)(void *ctx);
} duneos_hal_ir_rx_ops_t;

/* The receivers. DUNEOS_HAL_IR_RX_SUBGHZ exists only where the kernel builds
 * CONFIG_DUNEOS_DRV_SUBGHZ_RX; naming it elsewhere returns -EINVAL. */
typedef enum {
    DUNEOS_HAL_IR_RX_REMOTE = 0,
    DUNEOS_HAL_IR_RX_SUBGHZ,
} duneos_hal_ir_rx_id_t;

/* Claims the receiver `id` and starts capturing. -EBUSY if it is already
 * started, -EINVAL on a bad pin or timeout, -ENOMEM / -ENODEV when the
 * peripheral cannot be allocated. */
int duneos_hal_ir_rx_start(duneos_hal_ir_rx_id_t id, int pin, uint32_t timeout_us,
                           const duneos_hal_ir_rx_ops_t *ops, void *ctx);

/* Takes effect from the next frame. -EINVAL above the hardware's bound. */
int duneos_hal_ir_rx_set_timeout(duneos_hal_ir_rx_id_t id, uint32_t timeout_us);

/* Stops capturing and releases the peripheral. Safe to call when stopped.
 * -EBUSY when the peripheral refused to be released: the receiver stays
 * claimed, and a later call retries the release. */
int duneos_hal_ir_rx_stop(duneos_hal_ir_rx_id_t id);

/* ----- transmit (RMT TX + carrier modulation, IR-02) --------------------- */

/* Claims the transmitter on `pin` and readies the carrier-modulated channel.
 * -EBUSY if already claimed, -EINVAL on a bad pin, -ENOMEM / -ENODEV when the
 * RMT channel or its encoder cannot be allocated. The channel is independent
 * of the receiver's, so claiming one does not disturb the other. */
int duneos_hal_ir_tx_claim(int pin);

/* Releases the transmitter. Safe to call when not claimed. */
int duneos_hal_ir_tx_release(void);

/* How a transmit waits for its frame. The whole frame is started once and
 * the wait is cut in slices of `slice_ms`; after each slice that did not end
 * it, `go_on(ctx)` runs (the caller marks progress there) and answers false to
 * cancel. A cancelled frame is stopped at the hardware, the channel is left
 * ready for the next transmit and no interrupt reads `words` afterwards: the
 * call returns -EINTR. A NULL wait, or a `slice_ms` of 0, blocks as one wait. */
typedef struct {
    uint32_t slice_ms;
    bool   (*go_on)(void *ctx);
    void    *ctx;
} duneos_hal_tx_wait_t;

/* Emits `n` LIRC mode2 words (top byte the pulse/space tag, low 24 bits the
 * microsecond duration — see lirc_ioctl.h) over the claimed channel, the pulse
 * runs modulated at `carrier_hz` with `duty_pct` (1..99) duty. carrier_hz 0
 * drives the line unmodulated. Blocks until the frame is on the wire. -EINVAL
 * if not claimed, on a NULL/empty buffer or a bad duty, -E2BIG when the frame
 * exceeds the hardware symbol budget, -EINTR when `wait` cancelled it. */
int duneos_hal_ir_tx_send(uint32_t carrier_hz, uint32_t duty_pct,
                          const uint32_t *words, size_t n,
                          const duneos_hal_tx_wait_t *wait);

/* ----- sub-GHz transmit (RMT TX, no carrier, SUBGHZ-04) ------------------- */

/* Claims a second, unmodulated transmitter on `pin` (the CC1101's async data
 * input), separate from the infrared one so both can be held at once. The pin
 * idles low. -EBUSY if already claimed, -EINVAL on a bad pin, -ENOMEM /
 * -ENODEV when the RMT channel or encoder cannot be allocated. */
int duneos_hal_rf_tx_claim(int pin);

/* Releases it. Safe to call when not claimed. */
int duneos_hal_rf_tx_release(void);

/* Emits `n` LIRC mode2 words, one 1 µs tick per microsecond, any length: the
 * words are packed into RMT symbols from the interrupt as the hardware
 * drains, runs of 32768 µs or more are split, never clamped. `words` is read
 * until the call returns and need not be word-aligned. Blocks until the
 * frame is on the wire, then leaves the pin low. -EINVAL if not claimed or on
 * an empty frame, -ETIMEDOUT if the hardware stalls. */
int duneos_hal_rf_tx_send(const void *words, size_t n, const duneos_hal_tx_wait_t *wait);
