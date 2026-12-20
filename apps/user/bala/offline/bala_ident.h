#pragma once

/*
 * Turning a logged swing or fall into the pendulum length of the model, pure.
 *
 * Hung by its axle and left to swing, the body is a physical pendulum: with the
 * small-angle period T, T = 2 pi sqrt(l / g), so l = g (T / 2 pi)^2, where l is the
 * equivalent length (inertia about the pivot over mass times the distance to the
 * centre of mass).
 *
 * Held near upright and let to fall onto a cushion, theta grows as exp(lambda t) with
 * lambda = sqrt(g / l), so l = g / lambda^2, with lambda the slope of ln|theta| over
 * the part of the fall between two bounds.
 */

#include <stddef.h>

#include "bala_model.h"

#define BALA_IDENT_L_MIN 0.02f
#define BALA_IDENT_L_MAX 0.50f

/* Equivalent length from a swing period in seconds. 0, or -EINVAL for a period <= 0
 * or a length outside the bounds. */
int bala_ident_from_swing(float period_s, float *l);

/* Equivalent length from a growth rate in 1/s. Same returns. */
int bala_ident_from_growth(float lambda, float *l);

/* Least-squares slope of ln|theta| against time over the samples whose |theta| lies in
 * [lo, hi] rad, taken at dt seconds. At least 5 samples are needed: -ENODATA otherwise;
 * -EINVAL for bad bounds or dt; -ERANGE when the slope is not above 1e-3 1/s (no fall). */
int bala_ident_growth_rate(const float *theta, size_t n, float dt, float lo, float hi, float *lambda);

/* The model made consistent with an identified equivalent length l_eq = I_pivot / (m l_com),
 * where I_pivot = i_body + m l_com^2 is the inertia about the axle. The measurement fixes one
 * relation between l_com and i_body, l_eq = l_com + i_body / (m l_com); the model keeps its
 * assumed radius of gyration k (i_body = m k^2) and takes the larger root of
 * l_com^2 - l_eq l_com + k^2 = 0, or l_eq / 2 when l_eq < 2 k has none; i_body is then set so
 * the relation holds exactly. The gains are then re-derived with bala_model_gains. */
void bala_ident_apply_length(bala_model_t *m, float l_eq);
