#include "duneos/tone.h"

#include <errno.h>

/* sin(k * pi / 128) * 32767 for k = 0..64: one quarter of a 256-step cycle. */
static const int16_t s_quarter[65] = {
    0, 804, 1608, 2410, 3212, 4011, 4808, 5602,
    6393, 7179, 7962, 8739, 9512, 10278, 11039, 11793,
    12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530,
    18204, 18868, 19519, 20159, 20787, 21403, 22005, 22594,
    23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790,
    27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956,
    30273, 30571, 30852, 31113, 31356, 31580, 31785, 31971,
    32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757,
    32767,
};

static int32_t sine_q15(uint32_t phase)
{
    uint32_t idx = phase >> 24;
    uint32_t quad = idx >> 6;
    uint32_t k = idx & 63u;
    int32_t v = (quad & 1u) ? s_quarter[64 - k] : s_quarter[k];
    return (quad & 2u) ? -v : v;
}

static int step_for(uint32_t freq_hz, uint32_t rate_hz, uint32_t *step)
{
    if (rate_hz == 0 || freq_hz == 0 || (uint64_t)freq_hz * 2u > rate_hz)
        return -EINVAL;
    *step = (uint32_t)(((uint64_t)freq_hz << 32) / rate_hz);
    return 0;
}

int tone_init(tone_t *t, tone_wave_t wave, uint32_t freq_hz, uint32_t rate_hz,
              int16_t amplitude)
{
    if (amplitude < 0 || (wave != TONE_SINE && wave != TONE_SQUARE))
        return -EINVAL;
    uint32_t step;
    int rc = step_for(freq_hz, rate_hz, &step);
    if (rc < 0) return rc;
    t->phase     = 0;
    t->step      = step;
    t->rate_hz   = rate_hz;
    t->amplitude = amplitude;
    t->wave      = wave;
    return 0;
}

int tone_set_freq(tone_t *t, uint32_t freq_hz)
{
    return step_for(freq_hz, t->rate_hz, &t->step);
}

void tone_render(tone_t *t, int16_t *out, size_t frames)
{
    int32_t amp = t->amplitude;
    for (size_t i = 0; i < frames; i++) {
        int32_t s;
        if (t->wave == TONE_SQUARE)
            s = (t->phase & 0x80000000u) ? -amp : amp;
        else
            s = sine_q15(t->phase) * amp / 32767;
        out[i] = (int16_t)s;
        t->phase += t->step;
    }
}
