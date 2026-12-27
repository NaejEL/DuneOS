#pragma once

#define SAMPLE_PERIOD_MS      2000u
#define SAMPLE_PERIOD_MAX_MS 64000u

/* A gauge that fails holds the I2C bus until the transfer times out, and a control loop may be waiting for
 * it: each failure doubles the pause, each good read halves it. */
static inline unsigned sample_period_next(unsigned ms, int ok)
{
    if (ok) return ms / 2 > SAMPLE_PERIOD_MS ? ms / 2 : SAMPLE_PERIOD_MS;
    return ms * 2 < SAMPLE_PERIOD_MAX_MS ? ms * 2 : SAMPLE_PERIOD_MAX_MS;
}
