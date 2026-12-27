#include "bala_frame.h"

#include <math.h>
#include <string.h>

#define G_MS2 9.80665f

bala_frame_t bala_frame_default(void)
{
    bala_frame_t f = { .fwd = 2, .up = 3, .gyro_sign = 1, .yaw_sign = 1,
                       .motor_sign = 1, .swap = 0 };
    return f;
}

static bool axis_ok(int8_t a)
{
    return a >= -3 && a <= 3 && a != 0;
}

bool bala_frame_valid(const bala_frame_t *f)
{
    if (!axis_ok(f->fwd) || !axis_ok(f->up)) return false;
    if ((f->fwd < 0 ? -f->fwd : f->fwd) == (f->up < 0 ? -f->up : f->up)) return false;
    if (f->gyro_sign != 1 && f->gyro_sign != -1) return false;
    if (f->yaw_sign != 1 && f->yaw_sign != -1) return false;
    if (f->motor_sign != 1 && f->motor_sign != -1) return false;
    return f->swap == 0 || f->swap == 1;
}

void bala_frame_axis(int8_t a, float v[3])
{
    v[0] = v[1] = v[2] = 0.0f;
    v[(a < 0 ? -a : a) - 1] = a < 0 ? -1.0f : 1.0f;
}

static float dot(const float a[3], const float b[3])
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

void bala_frame_imu(const bala_frame_t *f, const float accel[3], const float gyro[3],
                    bala_frame_out_t *out)
{
    float fwd[3], up[3], axle[3];
    bala_frame_axis(f->fwd, fwd);
    bala_frame_axis(f->up, up);
    axle[0] = fwd[1] * up[2] - fwd[2] * up[1];
    axle[1] = fwd[2] * up[0] - fwd[0] * up[2];
    axle[2] = fwd[0] * up[1] - fwd[1] * up[0];

    /* At rest the accelerometer reads +1 g along up; leaning forward tilts the
     * forward axis downwards, so its reading goes negative. */
    float a_fwd = dot(accel, fwd), a_up = dot(accel, up);
    out->lean = atan2f(-a_fwd, a_up);
    out->acc_norm = sqrtf(dot(accel, accel)) / G_MS2;
    out->lean_rate = -(float)f->gyro_sign * dot(gyro, axle);
    out->turn_rate = -(float)f->yaw_sign * dot(gyro, up);
}

void bala_frame_counts(const bala_frame_t *f, int e0, int e1, int *left, int *right)
{
    int w0 = -e0 * f->motor_sign;
    int w1 = e1 * f->motor_sign;
    if (f->swap) { *left = w1; *right = w0; }
    else         { *left = w0; *right = w1; }
}

static int to_pwm(float u, int sign)
{
    float v = u * 255.0f * (float)sign;
    if (!(v == v)) return 0;
    if (v > 255.0f) v = 255.0f;
    if (v < -255.0f) v = -255.0f;
    return (int)lrintf(v);
}

void bala_frame_motors(const bala_frame_t *f, float left, float right, int *m0, int *m1)
{
    int l = to_pwm(left, f->motor_sign), r = to_pwm(right, f->motor_sign);
    if (f->swap) { *m0 = r; *m1 = l; }
    else         { *m0 = l; *m1 = r; }
}

bool bala_frame_parse_axis(const char *s, int8_t *out)
{
    int sign = 1;
    if (*s == '+' || *s == '-') { sign = *s == '-' ? -1 : 1; s++; }
    if (s[0] == '\0' || s[1] != '\0') return false;
    int idx;
    switch (s[0]) {
    case 'x': idx = 1; break;
    case 'y': idx = 2; break;
    case 'z': idx = 3; break;
    default:  return false;
    }
    *out = (int8_t)(sign * idx);
    return true;
}

const char *bala_frame_axis_name(int8_t a)
{
    static const char *const names[] = { "-z", "-y", "-x", "?", "x", "y", "z" };
    return (a >= -3 && a <= 3) ? names[a + 3] : "?";
}
