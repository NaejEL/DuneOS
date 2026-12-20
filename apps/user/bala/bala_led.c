#include "bala_led.h"

#include <string.h>

#define SPEED_BREATHE_CALIB  128
#define SPEED_BREATHE_READY  64
#define BREATHE_INTENSITY    200

/* led_palette16_from_stops() of green (0), amber (96) and red (192) in OKLab, baked: building it
 * at run time would link the gradient, HSV and OKLCh code into the app for 16 colours. The host
 * test compares it with the generator. */
static const led_palette16_t k_gauge = { {
    { 0, 65535, 0 },     { 11177, 59044, 0 }, { 22247, 52680, 4 }, { 33215, 46441, 3 },
    { 44079, 40327, 0 }, { 54849, 34331, 0 }, { 65535, 28452, 0 }, { 65535, 22143, 0 },
    { 65535, 16512, 0 }, { 65535, 11514, 1 }, { 65535, 7114, 2 },  { 65535, 3290, 0 },
    { 65535, 0, 0 },     { 65535, 0, 0 },     { 65535, 0, 0 },     { 65535, 0, 0 },
} };

void bala_led_gauge_palette(led_palette16_t *out)
{
    *out = k_gauge;
}

led_rgb16_t bala_led_color(uint32_t rgb24)
{
    led_rgb8_t c = { (uint8_t)(rgb24 >> 16), (uint8_t)(rgb24 >> 8), (uint8_t)rgb24 };
    return led_rgb8_to_rgb16(c);
}

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static float absf(float v)
{
    return v < 0.0f ? -v : v;
}

/* Rounded up, so a level that is a whole number of pixels never falls just short of it. */
static uint16_t level_q16(float v)
{
    float x = clampf(v, 0.0f, 1.0f) * 65536.0f;
    uint32_t q = (uint32_t)x;
    if ((float)q < x) q++;
    return (uint16_t)(q > 65535u ? 65535u : q);
}

static bool driving(const bala_led_in_t *in)
{
    return absf(in->ref_speed) >= BALA_LED_DRIVE_MIN || absf(in->ref_turn) >= BALA_LED_DRIVE_MIN;
}

bala_led_state_t bala_led_classify(const bala_led_in_t *in)
{
    if (in->force_gauge) return BALA_LED_BALANCE;
    if (in->mode == BALA_FAULT || in->fault != BALA_FAULT_NONE || in->failed || in->gains_failed)
        return BALA_LED_FAULT;
    if (in->mode == BALA_FALLEN) return BALA_LED_FALLEN;
    if (in->wheel_busy) return BALA_LED_WHEEL;
    if (in->mode == BALA_CALIB) return BALA_LED_CALIB;
    if (in->mode == BALA_ARMING) return BALA_LED_ARMING;
    if (in->mode == BALA_RUN) return driving(in) ? BALA_LED_DRIVE : BALA_LED_BALANCE;
    return in->motors_on ? BALA_LED_READY : BALA_LED_OFF;
}

bala_led_marker_t bala_led_marker_of(const bala_led_in_t *in)
{
    bala_led_state_t s = bala_led_classify(in);
    if (s == BALA_LED_FAULT || s == BALA_LED_FALLEN) return BALA_LED_MARKER_NONE;
    if (in->remote == BALA_LED_REMOTE_LOST) return BALA_LED_MARKER_LOST;
    if (in->battery_valid && in->battery_percent <= BALA_LED_LOW_PERCENT && in->battery_discharging)
        return BALA_LED_MARKER_BATTERY;
    if (in->remote == BALA_LED_REMOTE_DRIVER) return BALA_LED_MARKER_DRIVER;
    return BALA_LED_MARKER_NONE;
}

static led_rgb16_t scale(led_rgb16_t c, uint16_t s)
{
    c.r = led_scale16(c.r, s);
    c.g = led_scale16(c.g, s);
    c.b = led_scale16(c.b, s);
    return c;
}

/* Cube root of 0..1 by Newton: runs once, at start, so a loop costs less than a library call. */
static float cbrt01(float v)
{
    if (v <= 0.0f) return 0.0f;
    float y = 1.0f;
    for (int i = 0; i < 20; i++) y = (2.0f * y + v / (y * y)) * (1.0f / 3.0f);
    return y;
}

/* The same colour half a turn round the OKLCh hue circle, which in OKLab is (L, -a, -b): with
 * l_ = L + A(a, b) that makes l_' = 2L - l_ for each of the three cone responses, so only the
 * two matrices of the transform are needed, not sdk/led's OKLab code. */
led_rgb16_t bala_led_backward(led_rgb16_t c)
{
    static const float m1[3][3] = {
        { 0.4122214708f, 0.5363325363f, 0.0514459929f },
        { 0.2119034982f, 0.6806995451f, 0.1073969566f },
        { 0.0883024619f, 0.2817188376f, 0.6299787005f },
    };
    static const float m3[3][3] = {
        { 4.0767416621f, -3.3077115913f, 0.2309699292f },
        { -1.2684380046f, 2.6097574011f, -0.3413193965f },
        { -0.0041960863f, -0.7034186147f, 1.7076147010f },
    };
    const float rgb[3] = { (float)c.r / 65535.0f, (float)c.g / 65535.0f, (float)c.b / 65535.0f };
    float cone[3], out[3];
    for (int i = 0; i < 3; i++)
        cone[i] = cbrt01(m1[i][0] * rgb[0] + m1[i][1] * rgb[1] + m1[i][2] * rgb[2]);
    float lum = 0.2104542553f * cone[0] + 0.7936177850f * cone[1] - 0.0040720468f * cone[2];
    for (int i = 0; i < 3; i++) {
        float t = 2.0f * lum - cone[i];
        cone[i] = t * t * t;
    }
    for (int i = 0; i < 3; i++) {
        float v = m3[i][0] * cone[0] + m3[i][1] * cone[1] + m3[i][2] * cone[2];
        out[i] = clampf(v, 0.0f, 1.0f) * 65535.0f + 0.5f;
    }
    return (led_rgb16_t){ (uint16_t)out[0], (uint16_t)out[1], (uint16_t)out[2] };
}

static void body_status(bala_led_op_t *op, led_status_t st)
{
    op->fx = LED_FX_STATUS;
    op->p.arg = (uint16_t)st;
}

static void body_level(bala_led_op_t *op, float level, led_rgb16_t colour)
{
    op->fx = LED_FX_LEVEL;
    op->p.arg = level_q16(level);
    op->p.color[0] = colour;
}

static void body_breathe(bala_led_op_t *op, led_rgb16_t colour, uint8_t speed)
{
    op->fx = LED_FX_BREATHE;
    op->p.speed = speed;
    op->p.intensity = BREATHE_INTENSITY;
    op->p.color[0] = colour;
}

static void body(bala_led_state_t s, const bala_led_in_t *in, unsigned bar, bala_led_op_t *op)
{
    switch (s) {
    case BALA_LED_FAULT:   body_status(op, LED_STATUS_ERROR); break;
    case BALA_LED_FALLEN:  body_status(op, LED_STATUS_WARN); break;
    case BALA_LED_WHEEL:   body_status(op, LED_STATUS_BUSY); break;
    case BALA_LED_CALIB:   body_breathe(op, in->accent, SPEED_BREATHE_CALIB); break;
    case BALA_LED_ARMING:  body_level(op, in->arm_frac, in->accent); break;
    case BALA_LED_DRIVE: {
        float share = bar == 0 ? in->ref_speed + in->ref_turn : in->ref_speed - in->ref_turn;
        share = clampf(share, -1.0f, 1.0f);
        body_level(op, absf(share), share >= 0.0f ? in->accent : in->accent_back);
        break;
    }
    case BALA_LED_BALANCE:
        body_level(op, absf(in->lean_deg - in->trim_deg) / BALA_LED_LEAN_FULL_DEG, in->accent);
        op->p.palette = in->gauge_pal;
        op->p.color[1] = in->fg;
        break;
    case BALA_LED_READY:   body_breathe(op, in->accent, SPEED_BREATHE_READY); break;
    default:
        op->fx = LED_FX_SOLID;
        op->p.color[0] = scale(in->accent, BALA_LED_IDLE_DIM_Q16);
        break;
    }
}

static void marker(bala_led_marker_t m, const bala_led_in_t *in, const led_segment_t *bar, bala_led_op_t *op)
{
    uint16_t top = bar->reverse ? bar->start : (uint16_t)(bar->start + bar->len - 1u);
    op->seg.start = top;
    op->seg.len = 1;
    op->seg.reverse = 0;
    switch (m) {
    case BALA_LED_MARKER_LOST:    body_status(op, LED_STATUS_ERROR); break;
    case BALA_LED_MARKER_BATTERY: body_status(op, LED_STATUS_WARN); break;
    default:
        op->fx = LED_FX_SOLID;
        op->p.color[0] = in->accent;
        break;
    }
}

void bala_led_plan(const bala_led_geom_t *geom, const bala_led_in_t *in, bala_led_plan_t *plan)
{
    memset(plan, 0, sizeof(*plan));
    plan->state = bala_led_classify(in);
    plan->marker = bala_led_marker_of(in);
    unsigned n = geom->n > BALA_LED_BARS ? BALA_LED_BARS : geom->n;
    for (unsigned b = 0; b < n; b++) {
        bala_led_op_t *op = &plan->op[b];
        led_fx_params_default(&op->p);
        op->seg = geom->bar[b];
        body(plan->state, in, b, op);
    }
    plan->nbody = (uint8_t)n;
    plan->body_fx = n ? plan->op[0].fx : LED_FX_SOLID;
    if (plan->marker == BALA_LED_MARKER_NONE) return;
    for (unsigned b = 0; b < n; b++) {
        bala_led_op_t *op = &plan->op[n + b];
        led_fx_params_default(&op->p);
        marker(plan->marker, in, &geom->bar[b], op);
    }
    plan->nmarker = (uint8_t)n;
}

size_t bala_led_state_bytes(const bala_led_plan_t *plan, unsigned bar)
{
    if (bar >= plan->nbody) return 0;
    return led_fx_state_size(plan->op[bar].fx, plan->op[bar].seg.len);
}

void bala_led_render(const bala_led_plan_t *plan, uint32_t now_ms, void *const state[BALA_LED_BARS],
                     led_rgb16_t *frame)
{
    for (unsigned b = 0; b < plan->nbody; b++)
        led_fx_render(plan->op[b].fx, &plan->op[b].seg, &plan->op[b].p, now_ms, state ? state[b] : NULL, frame);
    for (unsigned b = 0; b < plan->nmarker; b++) {
        const bala_led_op_t *op = &plan->op[plan->nbody + b];
        led_fx_render(op->fx, &op->seg, &op->p, now_ms, NULL, frame);
    }
}

const char *bala_led_state_name(bala_led_state_t s)
{
    switch (s) {
    case BALA_LED_FAULT:   return "fault";
    case BALA_LED_FALLEN:  return "fallen";
    case BALA_LED_WHEEL:   return "wheel";
    case BALA_LED_CALIB:   return "calib";
    case BALA_LED_ARMING:  return "arming";
    case BALA_LED_DRIVE:   return "drive";
    case BALA_LED_BALANCE: return "balance";
    case BALA_LED_READY:   return "ready";
    default:               return "off";
    }
}

const char *bala_led_fx_name(led_fx_id_t fx)
{
    switch (fx) {
    case LED_FX_SOLID:   return "solid";
    case LED_FX_BREATHE: return "breathe";
    case LED_FX_LEVEL:   return "level";
    case LED_FX_STATUS:  return "status";
    default:             return "other";
    }
}

const char *bala_led_marker_name(bala_led_marker_t m)
{
    switch (m) {
    case BALA_LED_MARKER_BATTERY: return "battery";
    case BALA_LED_MARKER_LOST:    return "lost";
    case BALA_LED_MARKER_DRIVER:  return "driver";
    default:                      return "none";
    }
}
