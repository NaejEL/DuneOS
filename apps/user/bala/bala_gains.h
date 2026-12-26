#pragma once

/*
 * The state-feedback gains for the default model (bala_model_default) at 100 Hz,
 * solved offline by bala_model_gains with the default weights: state order
 * (p, v, theta, omega, u_previous), Q = diag(2646, 47.99, 4103, 0.02737, 0), R = 5.593. test_bala_sim
 * solves them again and fails when these drift from the result by more than 1 %.
 */

#define BALA_K_100HZ  { -16.576046f, -15.131091f, -27.432537f, -1.747520f, 0.531248f }
#define BALA_K_RATE_HZ 100
