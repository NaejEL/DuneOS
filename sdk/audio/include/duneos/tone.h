#pragma once

/*
 * libtone — integer phase-accumulator tone generator (sine, square) that fills
 * S16 mono buffers for /dev/dsp (ADR 049).
 *
 * Pure: no fd, no allocation, no float, no ESP-IDF — host-compiled and
 * host-tested (tests/host/test_tone.c). The state is caller-owned; rendering
 * continues the phase where the previous call stopped, so a stream cut into
 * chunks is sample-for-sample the stream rendered in one call.
 *
 * Errors follow ADR 001: 0 on success, -errno on failure.
 */

#include <stddef.h>
#include <stdint.h>

typedef enum {
    TONE_SINE = 0,
    TONE_SQUARE,
} tone_wave_t;

typedef struct {
    uint32_t    phase;      /* one full cycle is 2^32 */
    uint32_t    step;       /* phase advance per sample */
    uint32_t    rate_hz;
    int16_t     amplitude;  /* peak, 0..32767 */
    tone_wave_t wave;
} tone_t;

/* -EINVAL when rate_hz is 0, freq_hz is 0 or above rate_hz / 2, amplitude is
 * negative or the wave is unknown. The phase starts at 0. */
int tone_init(tone_t *t, tone_wave_t wave, uint32_t freq_hz, uint32_t rate_hz,
              int16_t amplitude);

/* Change the frequency, keeping the phase, so the waveform does not click.
 * Same bounds as tone_init(). */
int tone_set_freq(tone_t *t, uint32_t freq_hz);

/* Fill frames mono samples. */
void tone_render(tone_t *t, int16_t *out, size_t frames);
