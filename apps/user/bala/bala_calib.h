#pragma once

/*
 * What the person sees while the gyro bias is measured, and what a failed measurement does.
 * Header-only so the host suite compiles what the app ships. The bound is shared with bala_run.c.
 */

#include <stdbool.h>
#include <stdio.h>

/* The gyro peak-to-peak above which a calibration is refused. */
#define BALA_CALIB_MAX_P2P_RADS 0.03f
#define BALA_CALIB_HINT "calibrating: keep still"
#define BALA_CALIB_MSG_BYTES 80

/* The cause of a refused calibration, naming the bound the gyro's peak-to-peak went over. */
static inline int bala_calib_msg(char *out, size_t cap, float max_p2p_rads)
{
    return snprintf(out, cap, "bala: gyro not still (p2p > %u mrad/s), set it down and retry",
                    (unsigned)(max_p2p_rads * 1000.0f + 0.5f));
}

typedef enum { BALA_CALIB_AGAIN, BALA_CALIB_WAIT, BALA_CALIB_STOP } bala_calib_step_t;

/* After a refused calibration: end on a stop request, measure again on a retry request, else wait. */
static inline bala_calib_step_t bala_calib_after_fail(bool stop, bool retry)
{
    if (stop) return BALA_CALIB_STOP;
    return retry ? BALA_CALIB_AGAIN : BALA_CALIB_WAIT;
}
