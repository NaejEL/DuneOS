#pragma once

/*
 * Quadrature count -> detent decode, shared by both encoder HAL backends.
 *
 * Pure C17, no ESP-IDF / FreeRTOS: host-tested by tests/host/test_enc_decode.c.
 *
 * The caller feeds the absolute accumulated count (never reset mid-cycle). A
 * reference starts on the count at open (a detent rest) and moves only by exact
 * multiples of the detent size, so it keeps sitting on a rest whatever the
 * sampling: the remainder is carried and a sample that lands past a watch point
 * cannot shift the phase. Reaching ref +/- per_detent is the only way to emit, so
 * bounce of up to per_detent - 1 counts around a rest emits nothing.
 */

#include <stdint.h>

typedef struct {
    int32_t ref;
    int32_t per_detent;
} enc_decode_t;

void enc_decode_init(enc_decode_t *d, int32_t per_detent, int32_t count);

/* Signed number of whole detents crossed since the last call. */
int32_t enc_decode_feed(enc_decode_t *d, int32_t count);
