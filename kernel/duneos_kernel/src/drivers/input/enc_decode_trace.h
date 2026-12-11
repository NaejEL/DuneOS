#pragma once

/*
 * ENC-02 measurement hooks, built only with CONFIG_DUNEOS_ENCODER_TRACE.
 *
 * One window isolates three layers: the raw count is what the hardware
 * counted, emitted is what the decode turned it into, dropped is what the input
 * ring lost on the way to the reader. On a correct path emitted = raw / D and
 * dropped stays 0.
 */

#include <stdint.h>

typedef struct {
    int32_t raw;
    int32_t emitted;
    int32_t per_detent;
    uint8_t level_a;
    uint8_t level_b;
    uint8_t pullup_a;
    uint8_t pullup_b;
} enc_trace_t;

/* Provided by the encoder HAL backend; -ENODEV before open, -ENOTSUP when the
 * backend has no trace. */
int enc_trace_read(enc_trace_t *out);

uint32_t drv_input_dropped_events(void);
