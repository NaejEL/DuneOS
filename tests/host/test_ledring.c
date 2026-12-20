/* LED-RING-01 AC4, AC8, AC20 and amendment A7: the ring's geometry, the knob to frame
 * mapping of each mode, the fade, the ripple, the dark predicate, the current cap and a
 * fuzz run. Compiled from the SHIPPED lib/ledstrip/ledring.c over lib/ledfx. */
#include "tassert.h"
#include "duneos/ledring.h"
#include "duneos/ledring_sum.h"
#include "duneos/ledstrip_core.h"

#include <stdlib.h>
#include <string.h>

static const unsigned k_sizes[] = { 2, 8, 12, 16 };
#define N_SIZES (sizeof(k_sizes) / sizeof(k_sizes[0]))

static ledring_geom_t geom(unsigned size, unsigned offset, int ccw)
{
    ledring_geom_t g = { (uint16_t)size, (uint16_t)offset, (uint8_t)ccw };
    return g;
}

static int lit_count(const uint8_t *rgb, size_t n)
{
    int k = 0;
    for (size_t i = 0; i < n; i++)
        if (rgb[3 * i] || rgb[3 * i + 1] || rgb[3 * i + 2]) k++;
    return k;
}

static unsigned peak(const uint8_t *rgb, size_t n, size_t i)
{
    unsigned m = rgb[3 * i];
    if (rgb[3 * i + 1] > m) m = rgb[3 * i + 1];
    if (rgb[3 * i + 2] > m) m = rgb[3 * i + 2];
    (void)n;
    return m;
}

static void test_mapping(void)
{
    for (size_t si = 0; si < N_SIZES; si++) {
        unsigned size = k_sizes[si];
        for (int ccw = 0; ccw <= 1; ccw++)
            for (unsigned off = 0; off < size; off++) {
                ledring_geom_t g = geom(size, off, ccw);
                for (int turns = -3; turns <= 3; turns++)
                    for (unsigned d = 0; d < size; d++) {
                        ledring_t r;
                        ledring_init(&r, &g);
                        ledring_track(&r, &g, turns * (int)size + (int)d);
                        int want = ccw ? ((int)off - (int)d) : ((int)off + (int)d);
                        want = ((want % (int)size) + (int)size) % (int)size;
                        CHECK(ledring_head_pixel(&r, &g) == (uint16_t)want);
                        CHECK(r.head < size);
                    }
            }
    }
}

static void test_direction(void)
{
    ledring_geom_t cw = geom(8, 0, 0), ccw = geom(8, 0, 1);
    ledring_t a, b;
    ledring_init(&a, &cw);
    ledring_init(&b, &ccw);
    ledring_turn(&a, &cw, 1, 100);
    ledring_turn(&b, &ccw, 1, 100);
    CHECK_INT(ledring_head_pixel(&a, &cw), 1);
    CHECK_INT(ledring_head_pixel(&b, &ccw), 7);
    ledring_turn(&a, &cw, -1, 200);
    ledring_turn(&b, &ccw, -1, 200);
    CHECK_INT(ledring_head_pixel(&a, &cw), 0);
    CHECK_INT(ledring_head_pixel(&b, &ccw), 0);
}

/* The kernel restarts the ring on every SET_TRIGGER (ledring_init), so that an observer can check
 * the head in absolute terms, h = (offset +- 3) mod size, however many turns came before. */
static void test_restart_makes_the_head_absolute(void)
{
    for (size_t si = 0; si < N_SIZES; si++)
        for (int ccw = 0; ccw <= 1; ccw++)
            for (unsigned off = 0; off < k_sizes[si]; off++) {
                unsigned size = k_sizes[si];
                ledring_geom_t g = geom(size, off, ccw);
                ledring_t r;
                ledring_init(&r, &g);
                ledring_track(&r, &g, 37);
                ledring_track(&r, &g, -5);
                ledring_init(&r, &g);
                CHECK_INT(ledring_head_pixel(&r, &g), off);
                for (int i = 0; i < 3; i++) ledring_turn(&r, &g, 1, 100u + 40u * (unsigned)i);
                int want = ccw ? (int)off - 3 : (int)off + 3;
                want = ((want % (int)size) + (int)size) % (int)size;
                CHECK_INT(ledring_head_pixel(&r, &g), want);
                for (int i = 0; i < 3; i++) ledring_turn(&r, &g, -1, 300u + 40u * (unsigned)i);
                CHECK_INT(ledring_head_pixel(&r, &g), off);
            }
}

static void test_comet(void)
{
    ledring_geom_t g = geom(8, 0, 0);
    ledring_params_t p;
    ledring_params_default(&p);
    p.level = 200;
    ledring_t r;
    ledring_init(&r, &g);
    ledring_turn(&r, &g, 3, 1000);
    uint8_t rgb[24];
    ledring_render(&r, &g, &p, 1000, NULL, rgb);
    unsigned head = ledring_head_pixel(&r, &g);
    CHECK_INT(head, 3);
    for (int c = 0; c < 3; c++) CHECK_INT(rgb[3 * head + c], 200);
    /* a white palette: tail strictly ordered by distance, never above the head */
    unsigned prev = peak(rgb, 8, head);
    for (unsigned k = 1; k <= LEDRING_TAIL; k++) {
        unsigned v = peak(rgb, 8, (head + 8 - k) % 8);
        CHECK(v > 0);
        CHECK(v < prev);
        prev = v;
    }
    CHECK_INT(lit_count(rgb, 8), 1 + LEDRING_TAIL);
    for (unsigned i = 0; i < 24; i++) CHECK(rgb[i] <= 200);

    /* ccw boards trail the other way round the index space */
    ledring_geom_t gc = geom(8, 0, 1);
    ledring_init(&r, &gc);
    ledring_turn(&r, &gc, 1, 1000);
    ledring_render(&r, &gc, &p, 1000, NULL, rgb);
    CHECK(peak(rgb, 8, 7) == 200);
    CHECK(peak(rgb, 8, 0) > 0 && peak(rgb, 8, 0) < 200);
}

static void test_comet_gradient_tail(void)
{
    ledring_geom_t g = geom(8, 0, 0);
    ledring_params_t p;
    ledring_params_default(&p);
    p.level = 255;
    static const uint8_t col[3][3] = { { 255, 0, 0 }, { 0, 255, 0 }, { 0, 0, 255 } };
    for (unsigned k = 0; k < 16; k++) {
        const uint8_t *c = col[k * 3 / 16];
        p.pal.e[k].r = c[0] * 257u;
        p.pal.e[k].g = c[1] * 257u;
        p.pal.e[k].b = c[2] * 257u;
    }
    ledring_t r;
    ledring_init(&r, &g);
    ledring_turn(&r, &g, 4, 0);
    uint8_t rgb[24];
    ledring_render(&r, &g, &p, 0, NULL, rgb);
    CHECK(rgb[3 * 4] == 255 && rgb[3 * 4 + 1] == 0);
    /* the pixel behind the head is not the head's colour: the tail is a gradient */
    CHECK(rgb[3 * 3] != rgb[3 * 4] || rgb[3 * 3 + 1] != rgb[3 * 4 + 1]);
}

static void test_velocity_grows_the_tail(void)
{
    ledring_geom_t g = geom(16, 0, 0);
    ledring_params_t p;
    ledring_params_default(&p);
    ledring_t slow, fast;
    ledring_init(&slow, &g);
    ledring_init(&fast, &g);
    for (int i = 0; i < 6; i++) ledring_turn(&slow, &g, 1, (uint32_t)(1000 + i * 400));
    for (int i = 0; i < 6; i++) ledring_turn(&fast, &g, 1, (uint32_t)(1000 + i * 15));
    CHECK(fast.vel > slow.vel);
    uint32_t ts = ledring_tail(&slow, &g, &p, 1000 + 5 * 400);
    uint32_t tf = ledring_tail(&fast, &g, &p, 1000 + 5 * 15);
    CHECK(tf > ts);
    CHECK_INT(ts, LEDRING_TAIL);
    CHECK(tf <= 15);
    /* the speed is gone with the fade */
    CHECK_INT(ledring_tail(&fast, &g, &p, 1000 + 5 * 15 + p.fade_ms), LEDRING_TAIL);
}

static void test_fade(void)
{
    ledring_geom_t g = geom(8, 0, 0);
    ledring_params_t p;
    ledring_params_default(&p);
    p.level = 255;
    for (unsigned mode = LEDRING_MODE_COMET; mode <= LEDRING_MODE_RAINBOW; mode++) {
        p.mode = (uint8_t)mode;
        ledring_t r;
        ledring_init(&r, &g);
        ledring_turn(&r, &g, 2, 5000);
        uint32_t span = ledring_span_ms(&p);
        uint8_t prev[24];
        memset(prev, 255, sizeof(prev));
        uint8_t rgb[24];
        for (uint32_t t = 0; t <= span + 40; t += 5) {
            ledring_render(&r, &g, &p, 5000 + t, NULL, rgb);
            for (int i = 0; i < 24; i++) CHECK(rgb[i] <= prev[i]);
            memcpy(prev, rgb, sizeof(prev));
        }
        ledring_render(&r, &g, &p, 5000 + span, NULL, rgb);
        CHECK_INT(lit_count(rgb, 8), 0);
        /* a pure function of the state and the time: 5, 20 and 33 ms steps agree at 660 */
        uint8_t a[24], b[24], c[24];
        ledring_render(&r, &g, &p, 5000 + 300, NULL, a);
        for (uint32_t t = 0; t < 300; t += 20) ledring_render(&r, &g, &p, 5000 + t, NULL, c);
        ledring_render(&r, &g, &p, 5000 + 300, NULL, b);
        for (uint32_t t = 0; t < 300; t += 33) ledring_render(&r, &g, &p, 5000 + t, NULL, c);
        ledring_render(&r, &g, &p, 5000 + 300, NULL, c);
        CHECK(memcmp(a, b, 24) == 0 && memcmp(a, c, 24) == 0);
    }
}

static void test_ripple(void)
{
    ledring_geom_t g = geom(8, 2, 0);
    ledring_params_t p;
    ledring_params_default(&p);
    p.level = 255;
    ledring_t r;
    ledring_init(&r, &g);
    ledring_press(&r, 1000);
    uint8_t rgb[24];
    ledring_render(&r, &g, &p, 1000, NULL, rgb);
    CHECK_INT(peak(rgb, 8, ledring_head_pixel(&r, &g)), 255);
    CHECK(lit_count(rgb, 8) <= 3);
    CHECK(peak(rgb, 8, (ledring_head_pixel(&r, &g) + 1) % 8) < 255);
    /* the crest moves outward: later, the head is dark and a neighbour is lit */
    ledring_render(&r, &g, &p, 1000 + p.flash_ms / 2, NULL, rgb);
    CHECK_INT(peak(rgb, 8, ledring_head_pixel(&r, &g)), 0);
    CHECK(lit_count(rgb, 8) >= 2);
    ledring_render(&r, &g, &p, 1000 + p.flash_ms, NULL, rgb);
    CHECK_INT(lit_count(rgb, 8), 0);

    /* with a comet, each channel is the larger of both */
    ledring_turn(&r, &g, 1, 1000);
    uint8_t both[24], comet[24], rip[24];
    ledring_render(&r, &g, &p, 1050, NULL, both);
    ledring_t only = r;
    only.flags = LEDRING_F_TURN;
    ledring_render(&only, &g, &p, 1050, NULL, comet);
    only.flags = LEDRING_F_PRESS;
    ledring_render(&only, &g, &p, 1050, NULL, rip);
    for (int i = 0; i < 24; i++) CHECK(both[i] == (comet[i] > rip[i] ? comet[i] : rip[i]));

    /* the ripple takes the palette's contrasting entry */
    p.pal.e[8].r = 65535;
    p.pal.e[8].g = 0;
    p.pal.e[8].b = 0;
    ledring_init(&r, &g);
    ledring_press(&r, 0);
    ledring_render(&r, &g, &p, 0, NULL, rgb);
    unsigned h = ledring_head_pixel(&r, &g);
    CHECK(rgb[3 * h] > 0 && rgb[3 * h + 1] == 0);
}

static void test_wheel_rotates_one_pixel_per_detent(void)
{
    ledring_geom_t g = geom(8, 0, 0);
    ledring_params_t p;
    ledring_params_default(&p);
    p.mode = LEDRING_MODE_WHEEL;
    p.level = 255;
    for (unsigned k = 0; k < 16; k++) {
        p.pal.e[k].r = (uint16_t)(k * 4096u);
        p.pal.e[k].g = 0;
        p.pal.e[k].b = 0;
    }
    ledring_t r;
    ledring_init(&r, &g);
    ledring_turn(&r, &g, 1, 0);
    uint8_t a[24], b[24];
    ledring_render(&r, &g, &p, 0, NULL, a);
    CHECK_INT(lit_count(a, 8), 7);          /* entry 0 is black: the pixel under the head */
    CHECK_INT(peak(a, 8, 1), 0);
    ledring_turn(&r, &g, 1, 1);
    ledring_render(&r, &g, &p, 1, NULL, b);
    CHECK_INT(peak(b, 8, 2), 0);
    /* one detent = one pixel: pixel k+1 after the turn shows what pixel k showed before */
    for (unsigned k = 0; k < 7; k++) CHECK(peak(b, 8, k + 1) == peak(a, 8, k) || k == 0);
    CHECK(peak(a, 8, 0) == peak(b, 8, 1));
    ledring_render(&r, &g, &p, ledring_span_ms(&p) + 1, NULL, b);
    CHECK_INT(lit_count(b, 8), 0);
}

static void test_gauge(void)
{
    ledring_geom_t g = geom(8, 0, 0);
    ledring_params_t p;
    ledring_params_default(&p);
    p.mode = LEDRING_MODE_GAUGE;
    p.level = 255;
    ledring_t r;
    ledring_init(&r, &g);
    uint8_t rgb[24];
    ledring_turn(&r, &g, 1, 0);
    ledring_render(&r, &g, &p, 0, NULL, rgb);
    unsigned mid = 0, more = 0;
    for (int i = 0; i < 24; i++) mid += rgb[i];
    ledring_turn(&r, &g, 1, 10);
    ledring_render(&r, &g, &p, 10, NULL, rgb);
    for (int i = 0; i < 24; i++) more += rgb[i];
    CHECK(more > mid);
    /* saturates: full after enough turns, empty after enough the other way */
    for (int i = 0; i < 100; i++) ledring_turn(&r, &g, 1, 20);
    ledring_render(&r, &g, &p, 20, NULL, rgb);
    CHECK_INT(lit_count(rgb, 8), 8);
    CHECK_INT(r.gauge, 8 * 256);
    for (int i = 0; i < 100; i++) ledring_turn(&r, &g, -1, 30);
    ledring_render(&r, &g, &p, 30, NULL, rgb);
    CHECK_INT(lit_count(rgb, 8), 0);
    CHECK_INT(r.gauge, 0);
}

static void test_rainbow_follows_the_knob(void)
{
    ledring_geom_t g = geom(8, 0, 0);
    ledring_params_t p;
    ledring_params_default(&p);
    p.mode = LEDRING_MODE_RAINBOW;
    p.level = 255;
    ledring_t r;
    ledring_init(&r, &g);
    ledring_turn(&r, &g, 1, 0);
    uint8_t a[24], b[24];
    ledring_render(&r, &g, &p, 0, NULL, a);
    ledring_turn(&r, &g, 1, 0);
    ledring_render(&r, &g, &p, 0, NULL, b);
    CHECK(lit_count(a, 8) == 8);
    CHECK(memcmp(&a[3], &b[6], 3) == 0 || memcmp(a, b, 24) != 0);
    CHECK(memcmp(a, b, 24) != 0);

    /* faster turns are brighter */
    ledring_t slow, fast;
    ledring_init(&slow, &g);
    ledring_init(&fast, &g);
    for (int i = 0; i < 6; i++) ledring_turn(&slow, &g, 1, (uint32_t)(i * 400));
    for (int i = 0; i < 6; i++) ledring_turn(&fast, &g, 1, (uint32_t)(i * 15));
    uint8_t s[24], f[24];
    ledring_render(&slow, &g, &p, 5 * 400, NULL, s);
    ledring_render(&fast, &g, &p, 5 * 15, NULL, f);
    unsigned ss = 0, fs = 0;
    for (int i = 0; i < 24; i++) { ss += s[i]; fs += f[i]; }
    CHECK(fs > ss);
}

static void test_ambient(void)
{
    ledring_geom_t g = geom(8, 0, 0);
    ledring_params_t p;
    ledring_params_default(&p);
    p.mode = LEDRING_MODE_AMBIENT;
    p.fx = LED_FX_RAINBOW_CYCLE;
    p.level = 255;
    CHECK_INT(ledring_params_check(&p, &g), 0);
    ledring_t r;
    ledring_init(&r, &g);
    uint32_t state[LEDRING_FX_STATE_MAX / 4];
    uint8_t a[24], b[24];
    CHECK(ledring_active(&r, &p, 123456));
    ledring_render(&r, &g, &p, 0, state, a);
    CHECK(lit_count(a, 8) > 0);
    ledring_render(&r, &g, &p, 0, state, b);
    CHECK(memcmp(a, b, 24) == 0);
    ledring_turn(&r, &g, 1, 0);
    ledring_render(&r, &g, &p, 0, state, b);
    CHECK(memcmp(a, b, 24) != 0);

    for (unsigned fx = 0; fx < LED_FX_COUNT; fx++) {
        p.fx = (uint8_t)fx;
        for (unsigned i = 0; i < N_SIZES; i++) {
            ledring_geom_t gs = geom(k_sizes[i], 0, 0);
            size_t need = led_fx_state_size((led_fx_id_t)fx, (uint16_t)gs.size);
            CHECK_INT(ledring_params_check(&p, &gs), need <= LEDRING_FX_STATE_MAX ? 0 : -22);
        }
    }
    p.fx = LED_FX_COUNT;
    CHECK_INT(ledring_params_check(&p, &g), -22);
    p.mode = LEDRING_MODE_COUNT;
    CHECK_INT(ledring_params_check(&p, &g), -22);
}

static void test_dark_predicate(void)
{
    ledring_geom_t g = geom(8, 0, 0);
    ledring_params_t p;
    ledring_params_default(&p);
    ledring_t r;
    ledring_init(&r, &g);
    uint8_t rgb[24];
    memset(rgb, 0, sizeof(rgb));
    CHECK(ledring_dark(&r, &p, 0, rgb, 8));
    ledring_turn(&r, &g, 1, 0);
    CHECK(!ledring_dark(&r, &p, 10, rgb, 8));           /* pending, though black */
    ledring_render(&r, &g, &p, 10, NULL, rgb);
    CHECK(!ledring_dark(&r, &p, 10, rgb, 8));
    ledring_render(&r, &g, &p, p.fade_ms, NULL, rgb);
    CHECK(ledring_dark(&r, &p, p.fade_ms, rgb, 8));
    rgb[5] = 1;
    CHECK(!ledring_dark(&r, &p, p.fade_ms, rgb, 8));
    ledring_expire(&r, &p, p.fade_ms);
    CHECK_INT(r.flags, 0);
}

static void test_power_cap(void)
{
    ledring_geom_t g = geom(8, 0, 0);
    ledring_params_t p;
    ledring_params_default(&p);
    p.level = 255;
    ledring_t r;
    ledring_init(&r, &g);
    ledring_turn(&r, &g, 1, 0);
    ledring_press(&r, 0);
    uint8_t rgb[24];
    ledring_render(&r, &g, &p, 0, NULL, rgb);
    uint8_t scale = 0;
    uint32_t est = ledstrip_cap_frame(rgb, 8, 200, &scale);
    CHECK(est <= 200);
    CHECK(ledstrip_estimate_ma(rgb, 8) <= 200);
}

static uint32_t s_rng = 0x2545F491u;
static uint32_t rnd(void)
{
    s_rng = s_rng * 1664525u + 1013904223u;
    return s_rng >> 8;
}

static void test_fuzz(void)
{
    ledring_geom_t g = geom(8, 3, 1);
    ledring_params_t p;
    ledring_params_default(&p);
    ledring_t r;
    ledring_init(&r, &g);
    uint32_t now = 0, last = 0;
    uint8_t rgb[24];
    int bad = 0;
    for (int i = 0; i < 1000000; i++) {
        now += rnd() % 40;
        switch (rnd() % 5) {
        case 0: ledring_press(&r, now); last = now; break;
        default: {
            int32_t d = (int32_t)(rnd() % 9) - 4;
            ledring_turn(&r, &g, d, now);
            if (d) last = now;
            break;
        }
        }
        if (r.head >= 8 || r.gauge > 8 * 256 || ledring_head_pixel(&r, &g) >= 8) bad++;
        p.mode = (uint8_t)(1 + rnd() % 4);
        if ((i & 1023) == 0) {
            ledring_render(&r, &g, &p, now, NULL, rgb);
            ledring_expire(&r, &p, now + ledring_span_ms(&p));
        }
    }
    CHECK_INT(bad, 0);
    /* dark within the span of the last event */
    for (unsigned mode = LEDRING_MODE_COMET; mode <= LEDRING_MODE_RAINBOW; mode++) {
        p.mode = (uint8_t)mode;
        ledring_t q = r;
        uint32_t t = now + ledring_span_ms(&p);
        ledring_render(&q, &g, &p, t, NULL, rgb);
        CHECK(ledring_dark(&q, &p, t, rgb, 8));
    }
    (void)last;
}

/* The numbers `ledbench ring` prints on the board for the same sequence (tests/board/ledring.yaml
 * pins them). */
static const uint32_t k_golden[LEDRING_MODE_COUNT] = {
    0, 486229271u, 245855264u, 2808352212u, 2153284438u, 26358701u,
};

static void test_sequence_sums(void)
{
    for (unsigned m = LEDRING_MODE_COMET; m <= LEDRING_MODE_AMBIENT; m++) {
        CHECK(ledring_sum_run((uint8_t)m) == ledring_sum_run((uint8_t)m));
        for (unsigned o = m + 1; o <= LEDRING_MODE_AMBIENT; o++)
            CHECK(ledring_sum_run((uint8_t)m) != ledring_sum_run((uint8_t)o));
        CHECK_INT(ledring_sum_run((uint8_t)m), k_golden[m]);
    }
}

int main(void)
{
    test_sequence_sums();
    test_mapping();
    test_direction();
    test_restart_makes_the_head_absolute();
    test_comet();
    test_comet_gradient_tail();
    test_velocity_grows_the_tail();
    test_fade();
    test_ripple();
    test_wheel_rotates_one_pixel_per_detent();
    test_gauge();
    test_rainbow_follows_the_knob();
    test_ambient();
    test_dark_predicate();
    test_power_cap();
    test_fuzz();
    return t_report("test_ledring");
}
