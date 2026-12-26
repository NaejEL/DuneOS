/*
 * The shipped controller in closed loop on twelve models fitted to recordings of the real robot.
 * They reproduce the slow swing, the fall and the vibration that were recorded; they rank settings before a try on
 * the robot, they do not replace it.
 *
 *   test_bala_sim                       the defaults stand, through pushes and missed samples
 *   test_bala_sim rank FILE.conf...     one line per settings file ("-" is the defaults)
 *   test_bala_sim trace PLANT FILE.conf  the run of one model, as CSV
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bala_conf.h"
#include "bala_ctrl.h"
#include "bala_gains.h"
#include "tassert.h"

#define SUB 20
#define H   (0.01f / SUB)

/* v' and w' over (v, lean, w), the drive (m/s2 and rad/s2 at full command), its dead zone, delay and lag (s), and how
 * much stronger it is on a fast change (`boost`, gone after `tc` seconds). The first six are fitted to the slow motion;
 * the last six have the gain and the delay measured in the vibration, 218 rad/s2 and 14 ms at 18 Hz. */
typedef struct { float av[3], aw[3], bv, bw, dz, delay, lag, boost, tc; } plant_t;
static const plant_t k_plants[] = {
    { { -10.36f, 1.76f, 0.2227f }, { 390.1f, 83.2f, -8.388f }, 3.45f, -129.8f, 0.117f, 0.0060f, 0.0192f, 0.0f, 0.1f },
    { { -7.84f, 1.85f, 0.1686f }, { 325.5f, 87.9f, -6.998f }, 2.71f, -112.4f, 0.113f, 0.0120f, 0.0018f, 0.0f, 0.1f },
    { { -10.44f, 1.76f, 0.2244f }, { 392.1f, 83.1f, -8.430f }, 3.44f, -129.1f, 0.116f, 0.0120f, 0.0129f, 0.0f, 0.1f },
    { { -13.40f, 1.71f, 0.2881f }, { 481.3f, 81.2f, -10.348f }, 4.26f, -153.1f, 0.121f, 0.0200f, 0.0145f, 0.0f, 0.1f },
    { { -11.58f, 2.09f, 0.2490f }, { 454.2f, 98.5f, -9.766f }, 3.86f, -151.4f, 0.121f, 0.0060f, 0.0201f, 0.0f, 0.1f },
    { { -8.30f, 2.19f, 0.1785f }, { 353.7f, 102.9f, -7.605f }, 2.92f, -124.4f, 0.118f, 0.0120f, 0.0004f, 0.0f, 0.1f },
    { { -11.86f, 2.07f, 0.2550f }, { 458.4f, 97.8f, -9.855f }, 3.89f, -150.4f, 0.120f, 0.010f, 0.002f, 0.46f, 0.03f },
    { { -15.08f, 2.03f, 0.3243f }, { 559.4f, 95.6f, -12.028f }, 4.79f, -177.8f, 0.123f, 0.013f, 0.002f, 0.24f, 0.09f },
    { { -13.59f, 2.20f, 0.2923f }, { 499.7f, 104.2f, -10.744f }, 4.55f, -167.4f, 0.124f, 0.010f, 0.002f, 0.31f, 0.03f },
    { { -9.69f, 2.22f, 0.2083f }, { 358.0f, 104.0f, -7.697f }, 3.42f, -126.5f, 0.120f, 0.013f, 0.002f, 0.74f, 0.09f },
    { { -13.99f, 2.20f, 0.3007f }, { 512.4f, 103.8f, -11.017f }, 4.61f, -168.8f, 0.123f, 0.010f, 0.002f, 0.30f, 0.03f },
    { { -17.02f, 2.19f, 0.3659f }, { 618.4f, 103.3f, -13.295f }, 5.43f, -197.3f, 0.125f, 0.013f, 0.002f, 0.12f, 0.09f },
};
/* The gears hold, so a push rolls the robot as one body, 1 / r of turn per metre. SLOPE_X: m/s2 of a slope, times its sine. */
#define ROLL    46.5f
#define SLOPE_X 2.0f
#define TOP_M   0.048f
#define N_PLANTS ((int)(sizeof(k_plants) / sizeof(k_plants[0])))

typedef struct { bool fell; float swing_deg, buzz_dps, sat, drift_mm, end_mm, creep_mmps, at_s; bala_fault_t fault; } res_t;

/* What happens to the robot. A hand moves its top along a straight line of `move` metres from the second `at` on, for
 * `secs`, then lets go; `grip` also holds its lean. `lift` takes it off the ground at `at`, held by hand. */
typedef struct {
    float push;                  /* rad/s, every two seconds, alternately each way */
    int   miss;                  /* one period in 200 has no sample for that many periods */
    float slope;                 /* degrees */
    float move, at, secs;
    bool  grip, lift;
} scene_t;

static float noise(uint32_t *s, float amp)
{
    *s = *s * 1664525u + 1013904223u;
    return amp * ((float)(*s >> 8) / 8388608.0f - 1.0f);
}

static bala_ctrl_cfg_t cfg_from(const bala_conf_t *c)
{
    bala_ctrl_cfg_t g = bala_ctrl_cfg_default();
    for (int i = 0; i < BALA_NX; i++) g.K[i] *= (float)c->k_milli[i] / 100000.0f * (float)c->gain_pct / 100.0f;
    g.dz_factor = (float)c->dz_factor_milli / 1000.0f;
    g.dt_max_periods = (float)c->dt_max_milli / 1000.0f;
    g.i2c_fail_max = c->i2c_fail_max;
    return g;
}

/* `secs` of balancing from 1.5 degrees off. The swing and the buzz (the lean rate less its
 * mean over 60 ms, one period of the vibration) are those of the last 1.2 s before each next push. */
static res_t run(const plant_t *p, float strength, const bala_conf_t *conf, const scene_t *sc, float secs, bool trace)
{
    bala_ctrl_cfg_t cfg = cfg_from(conf);
    bala_ctrl_t c;
    bala_ctrl_init(&c, &cfg);
    bala_ctrl_in_t in = { .imu.acc_norm = 1.0f, .dt = 0.01f, .calibrated = true, .motors_enabled = true };
    bala_ctrl_out_t out;
    uint32_t seed = 7;
    float x = 0, v = 0, th = 0, w = 0, f = 0, slow = 0, cmd[8] = { 0 }, per = c.est.m_per_count, r = cfg.model.r_wheel;
    long counted = 0, base = 0;
    float rates[6] = { 0 };
    res_t res = { 0 };
    int settled = 0, sat = 0;
    double buzz2 = 0;
    float grab_x = 0, grab_th = 0;
    int armed = -1, n = (int)(secs * 100.0f), blind = 0;
    for (int k = 0; armed < 0 || k < armed + n; k++) {
        if (armed < 0) {                   /* held by hand */
            th = 1.5f * BALA_DEG * (strength < 1.0f ? -1.0f : 1.0f);
            v = w = x = 0;
            if (k > 400) { res.fell = true; return res; }
        }
        int t = armed < 0 ? -1 : k - armed;
        if (sc->miss && t > 0 && t % 200 == 77) blind = sc->miss;
        in.i2c_ok = blind == 0;
        if (blind) blind--;
        if (in.i2c_ok) {
            in.imu.lean = th + noise(&seed, 0.02f);
            in.imu.lean_rate = w + noise(&seed, 0.01f);
            base = (long)floorf((x - r * th) / per);
            in.left_counts = in.right_counts = (int)(base - counted);
            counted = base;
        }
        bala_ctrl_step(&c, &in, &out);
        if (armed < 0 && c.mode == BALA_RUN) armed = k;
        if (armed >= 0 && c.mode != BALA_RUN) {
            res.fell = true;
            res.fault = c.fault;
            res.at_s = (float)t * 0.01f;
            break;
        }
        float now = out.computed ? 0.5f * (out.c_l + out.c_r) : cmd[0];
        memmove(&cmd[1], &cmd[0], sizeof(cmd) - sizeof(cmd[0]));
        cmd[0] = now;
        if (armed < 0) continue;
        if (t % 400 == 200) w += sc->push;
        if (t % 400 == 0 && t > 0) w -= sc->push;
        float hand_s = (float)t * 0.01f - sc->at;
        bool held = sc->move != 0.0f && hand_s >= 0.0f && hand_s < sc->secs;
        if (held && t == (int)(sc->at * 100.0f)) { grab_x = x + TOP_M * th; grab_th = th; }
        float hand_v = sc->move / sc->secs, hand_x = grab_x + hand_v * hand_s;
        bool up = sc->lift && hand_s >= 0.0f;
        for (int s = 0; s < SUB; s++) {
            int back = (int)ceilf((p->delay - ((float)s + 0.5f) * H) / 0.01f);
            float u = cmd[back < 0 ? 0 : back > 7 ? 7 : back];
            u = fabsf(u) > p->dz ? strength * copysignf(fabsf(u) - p->dz, u) : 0.0f;
            f += (u - f) * H / (p->lag + H);
            slow += (f - slow) * H / (p->tc + H);
            float force = f + p->boost * (f - slow);
            float dv = p->av[0] * v + p->av[1] * th + p->av[2] * w + p->bv * force;
            float dw = p->aw[0] * v + p->aw[1] * th + p->aw[2] * w + p->bw * force;
            dv += SLOPE_X * sinf(sc->slope * BALA_DEG);
            dw += SLOPE_X * ROLL * sinf(sc->slope * BALA_DEG);
            if (held) {                    /* a spring of about 2.5 Hz at the top, and one on the lean when it grips */
                float a = 77.0f * (hand_x - x - TOP_M * th) + 6.8f * (hand_v - v - TOP_M * w);
                dv += a;
                dw += ROLL * a;
                if (sc->grip) dw += 900.0f * (grab_th - th) - 60.0f * w;
            }
            if (up) {                      /* the wheels run free, the body follows an unsteady hand */
                dv = (0.28f / (1.0f - p->dz) * f - v) / 0.05f;
                dw = -88.0f * th - 6.0f * w + 1.5f * sinf(4.0f * hand_s);
            }
            x += H * v; th += H * w; v += H * dv; w += H * dw;
        }
        memmove(&rates[1], &rates[0], sizeof(rates) - sizeof(rates[0]));
        rates[0] = w;
        if (trace) printf("%d,%.3f,%.1f,%.1f,%.0f,%.3f\n", t * 10, th / BALA_DEG, w / BALA_DEG, x * 1000.0f, v * 1000.0f, now);
        if (fabsf(now) >= 0.98f) sat++;
        if (t % 200 < 80) continue;
        float mean = 0;
        for (int i = 0; i < 6; i++) mean += rates[i] / 6.0f;
        float b = (rates[2] + rates[3]) * 0.5f - mean;
        buzz2 += b * b;
        settled++;
        res.swing_deg = fmaxf(res.swing_deg, fabsf(th - c.trim_learned) / BALA_DEG);
        res.drift_mm = fmaxf(res.drift_mm, fabsf(x) * 1000.0f);
    }
    res.buzz_dps = settled ? (float)sqrt(buzz2 / settled) / BALA_DEG : 0.0f;
    res.sat = (float)sat / (float)n;
    res.end_mm = x * 1000.0f;
    res.creep_mmps = c.est.v * 1000.0f;
    return res;
}

static bool read_conf(const char *path, bala_conf_t *c)
{
    static char text[BALA_CONF_TEXT_MAX + 1];
    *c = bala_conf_default();
    if (!strcmp(path, "-")) return true;
    FILE *f = fopen(path, "r");
    if (!f) return false;
    size_t n = fread(text, 1, BALA_CONF_TEXT_MAX, f);
    fclose(f);
    text[n] = '\0';
    return bala_conf_parse(c, text) == 0;
}

static int rank_main(int argc, char **argv)
{
    static const float strengths[] = { 0.75f, 1.0f, 1.3f }, pushes[] = { 0.0f, 0.8f, 1.6f, 2.4f };
    for (int a = 2; a < argc; a++) {
        bala_conf_t c;
        if (!read_conf(argv[a], &c)) { fprintf(stderr, "%s: not a settings file\n", argv[a]); return 2; }
        printf("%s\n", argv[a]);
        for (unsigned q = 0; q < 4; q++) {
            float swing = 0, buzz = 0, sat = 0, drift = 0;
            int falls = 0, runs = 0;
            for (int i = 0; i < N_PLANTS; i++)
                for (unsigned s = 0; s < 3; s++, runs++) {
                    res_t r = run(&k_plants[i], strengths[s], &c, &(scene_t){ .push = pushes[q] }, 10.0f, false);
                    if (r.fell) { falls++; continue; }
                    swing += r.swing_deg; buzz += r.buzz_dps; sat += r.sat; drift += r.drift_mm;
                }
            float up = (float)(runs - falls > 0 ? runs - falls : 1);
            printf("  push %.1f rad/s: falls %2d of %d, swing %.2f deg, buzz %5.1f deg/s, saturated %4.1f %%, drift %3.0f mm\n",
                   (double)pushes[q], falls, runs, (double)(swing / up), (double)(buzz / up), (double)(100 * sat / up), (double)(drift / up));
        }
    }
    return 0;
}

static void test_the_defaults_stand(void)
{
    bala_conf_t c = bala_conf_default();
    for (int i = 0; i < N_PLANTS; i++) {
        CHECK(!run(&k_plants[i], 1.0f, &c, &(scene_t){ 0 }, 10.0f, false).fell);
        CHECK(!run(&k_plants[i], 1.0f, &c, &(scene_t){ .push = 0.8f }, 10.0f, false).fell);
        CHECK(!run(&k_plants[i], 1.0f, &c, &(scene_t){ .miss = 5 }, 10.0f, false).fell);
    }
}

/* Pushed by its top or carried by the body, it takes its new place; on a slope it settles instead of creeping off. */
static void test_a_hand_moves_it_and_a_slope_does_not(void)
{
    bala_conf_t c = bala_conf_default();
    static const float strengths[] = { 0.75f, 1.0f, 1.25f };
    for (int i = 0; i < N_PLANTS; i++)
        for (int s = 0; s < 3; s++) {
            for (int grip = 0; grip < 2; grip++) {
                res_t r = run(&k_plants[i], strengths[s], &c, &(scene_t){ .move = 0.3f, .at = 4, .secs = 3, .grip = grip }, 14.0f, false);
                CHECK(!r.fell);
                CHECK(r.end_mm > 220.0f && r.end_mm < 330.0f);
            }
            res_t r = run(&k_plants[i], strengths[s], &c, &(scene_t){ .push = 2.4f }, 12.0f, false);
            CHECK(!r.fell);
            CHECK(fabsf(r.end_mm) < 30.0f);
            r = run(&k_plants[i], strengths[s], &c, &(scene_t){ .slope = 4 }, 40.0f, false);
            CHECK(!r.fell);
            CHECK(r.end_mm < 100.0f && fabsf(r.creep_mmps) < 10.0f);
        }
}

static void test_a_lifted_robot_is_cut(void)
{
    bala_conf_t c = bala_conf_default();
    for (int i = 0; i < N_PLANTS; i++) {
        res_t r = run(&k_plants[i], 1.0f, &c, &(scene_t){ .at = 4, .lift = true }, 12.0f, false);
        CHECK_INT(r.fault, BALA_FAULT_RUNAWAY);
        CHECK(r.at_s < 5.5f);
        r = run(&k_plants[i], 0.75f, &c, &(scene_t){ .at = 4, .lift = true }, 12.0f, false);
        CHECK_INT(r.fault, BALA_FAULT_RUNAWAY);
        CHECK(r.at_s < 7.0f);
    }
}

static void test_the_shipped_gains_are_the_solution_for_the_shipped_model(void)
{
    const float k[BALA_NX] = BALA_K_100HZ;
    bala_model_t m = bala_model_default();
    bala_weights_t w = bala_weights_default();
    float got[BALA_NX];
    CHECK(bala_model_gains(&m, &w, 1.0f / (float)BALA_K_RATE_HZ, got) >= 0);
    for (int i = 0; i < BALA_NX; i++) CHECK(fabsf(got[i] / k[i] - 1.0f) < 0.01f);
}

int main(int argc, char **argv)
{
    if (argc > 2 && !strcmp(argv[1], "rank")) return rank_main(argc, argv);
    if (argc > 3 && !strcmp(argv[1], "trace")) {
        bala_conf_t c;
        if (!read_conf(argv[3], &c)) return 2;
        res_t r = run(&k_plants[(unsigned)atoi(argv[2]) % (unsigned)N_PLANTS], argc > 5 ? strtof(argv[5], NULL) : 1.0f, &c, &(scene_t){ .push = argc > 4 ? strtof(argv[4], NULL) : 0.0f }, 10.0f, true);
        return r.fell;
    }
    test_the_shipped_gains_are_the_solution_for_the_shipped_model();
    test_the_defaults_stand();
    test_a_hand_moves_it_and_a_slope_does_not();
    test_a_lifted_robot_is_cut();
    return t_report("test_bala_sim");
}
