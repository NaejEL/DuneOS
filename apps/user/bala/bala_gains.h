#pragma once

/*
 * The state-feedback gains for the default model (bala_model_default) at 100 Hz,
 * solved offline by bala_model_gains with the default weights: state order
 * (p, v, theta, omega, u_previous), Q = diag(32.3, 2.65, 584, 2.23, 0), R = 118. test_bala_sim
 * solves them again and fails when these drift from the result by more than 1 %.
 */

#define BALA_K_100HZ  { -0.449588f, -3.671036f, -3.434816f, -0.247334f, 0.275007f }
#define BALA_K_RATE_HZ 100
