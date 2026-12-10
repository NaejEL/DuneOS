#pragma once

/*
 * DuneOS Hardware Interface — Quadrature encoder.
 *
 * Pure-C API: no ESP-IDF types.  Two implementations are compiled together:
 *   arch/xtensa_esp32s3/hal/hal_encoder.c    — ESP-IDF PCNT (strong symbol)
 *   src/drivers/input/hal_encoder_fallback.c — GPIO polling every 2 ms (weak)
 *
 * The linker automatically picks the PCNT implementation on targets that
 * provide it; the GPIO fallback is used on all other architectures.
 *
 * Both backends turn counts into detents through src/drivers/input/enc_decode,
 * keeping the sub-detent remainder; counts per detent is board-declared.
 *
 * Callback contract:
 *   PCNT backend:    called from ISR context — no malloc, no VFS, no FreeRTOS
 *                    blocking calls, only the *FromISR forms.  Keep it short:
 *                    one interrupt may deliver several detents, so it may be
 *                    called several times in a row.
 *   Polling backend: called from task context — no such restriction.
 */

#include <stdint.h>

/*
 * Callback: delta = +1 per CW detent, -1 per CCW detent — always ±1; k detents
 * are k calls.
 * ctx: opaque value supplied at open time.
 */
typedef void (*duneos_hal_encoder_cb_t)(int delta, void *ctx);

typedef struct {
    int                     pin_a;
    int                     pin_b;
    duneos_hal_encoder_cb_t cb;
    void                   *ctx;
} duneos_hal_encoder_config_t;

typedef struct duneos_hal_encoder_s duneos_hal_encoder_t;

duneos_hal_encoder_t *duneos_hal_encoder_open(const duneos_hal_encoder_config_t *cfg);
void                  duneos_hal_encoder_close(duneos_hal_encoder_t *enc);
