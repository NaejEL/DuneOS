#pragma once

/*
 * What the person sees while the gyro bias is measured, and what a refused measurement says.
 * Header-only so the host suite compiles what the app ships. The bound is shared with bala_run.c.
 */

#define BALA_CALIB_MAX_P2P_MRADS 30
#define BALA_CALIB_MAX_P2P_RADS  ((float)BALA_CALIB_MAX_P2P_MRADS / 1000.0f)

#define BALA_CALIB_STR_(x) #x
#define BALA_CALIB_STR(x)  BALA_CALIB_STR_(x)

#define BALA_CALIB_HINT "calibrating: keep still"
#define BALA_CALIB_MSG \
    "bala: gyro not still (p2p > " BALA_CALIB_STR(BALA_CALIB_MAX_P2P_MRADS) " mrad/s), set it down and retry"
