# Control and estimation blocks

`<duneos/control.h>` is one pure C library of the blocks a small robot needs: filters,
limiters, PID, an angle estimator, a dead-zone compensation, state feedback and a
discrete LQR solver. It is float only, allocates nothing, keeps no writable static, reads
no clock and does no I/O, so the same source runs in an app and in a host test. The caller
owns every state struct.

## Linking

```yaml
sources:
  - $SDK/control/control.c
```

`control.c` calls only `fabsf`, which the app libc provides, so it needs no kernel export. A block never converts between degrees and
radians: give it one consistent set of units.

## Blocks

| Block | State | Step | Notes |
| --- | --- | --- | --- |
| Low-pass | `ctl_lpf_t` | `ctl_lpf_step` | `y += a (x - y)`, `a = dt / (dt + 1 / (2 pi fc))` |
| Slew limiter, ramp | `ctl_slew_t` | `ctl_slew_step` | reaches the target in exactly `ceil(D / (rate dt))` steps, no overshoot |
| PID | `ctl_pid_t` | `ctl_pid_step` | derivative on the measurement (no kick), optional derivative filter, conditional-integration anti-windup, output limits |
| Clamped PI | `ctl_pi_t` | `ctl_pi_step` | on an error you formed, same anti-windup |
| Complementary filter | `ctl_comp_t` | `ctl_comp_step` | gain 1 from the accelerometer at DC, the gyro above `1 / (2 pi tau)` |
| Kalman, angle and gyro bias | `ctl_kalman_t` | `ctl_kalman_step` | the measurement can be gated off (`r_scale <= 0`) or trusted less (`r_scale > 1`) |
| Dead-zone compensation | `ctl_deadzone_t` | `ctl_deadzone_comp` | continuous, odd, monotone, `f(0) = 0`, `f(+-1) = +-1`, Lipschitz constant `ctl_deadzone_lipschitz`; an optional `knee` fades the over-lift at small commands to the exact inverse of `dz_far`, so a drive with an uncertain dead zone is moved at small commands without being pushed at large ones |
| State feedback | none | `ctl_sfb` | `u = -K (x - x_ref)`, `n <= CTL_NMAX` (6) |
| Discretisation | none | `ctl_c2d` | zero-order hold of `x' = Ac x + Bc u` |
| Discrete LQR | none | `ctl_lqr_dare` | one input, Riccati iteration, `n <= 6`; returns `-EDOM` when it does not converge |
| Helpers | none | `ctl_clampf`, `ctl_signf`, `ctl_is_sat`, `ctl_headroom` | `ctl_headroom(u, limit)` is what a secondary term may still add once a primary took `|u|` |

Each block has an `init` and a `reset`; the header states the units of every field.

## Dead-zone compensation

A motor that does nothing below a normalised command `dz` needs the command lifted. The
textbook lift `sign(u) (dz + (1 - dz) |u|)` jumps at zero, which a feedback loop turns
into chatter. This one rises linearly to `dz` over `|u| <= w`, then continues linearly to 1,
so it is continuous.

## Example

```c
#include "duneos/control.h"

static ctl_pid_t pid;

void setup(void)
{
    ctl_pid_init(&pid, 2.0f, 0.5f, 0.05f, -1.0f, 1.0f, 0.02f);
}

float loop_step(float setpoint, float measured, float dt)
{
    return ctl_pid_step(&pid, setpoint, measured, dt);
}
```

A discrete LQR gain is solved once, off the control loop:

```c
float K[4];
int it;
if (ctl_lqr_dare(A, B, Q, 1.0f, 4, K, 5000, 1e-7f, &it) != 0)
    return;                      /* keep the actuator off */
/* in the loop: u = ctl_sfb(K, x, x_ref, 4); */
```

The discretisation depends on the sample period, so a gain is only valid at the rate it
was solved for.
