/*
 * AUDIO-01 — the integer tone generator, from the SHIPPED sdk/audio/libtone.c.
 */

#include "duneos/tone.h"
#include "tassert.h"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define RATE 16000u

static int sign_changes(const int16_t *s, size_t n)
{
    int changes = 0;
    for (size_t i = 1; i < n; i++)
        if ((s[i] < 0) != (s[i - 1] < 0)) changes++;
    return changes;
}

static void test_square_crossings(void)
{
    static const uint32_t freqs[] = { 440, 1000, 3000 };
    int16_t *buf = malloc(RATE * sizeof(int16_t));
    CHECK(buf != NULL);
    if (!buf) return;
    for (size_t i = 0; i < sizeof(freqs) / sizeof(freqs[0]); i++) {
        tone_t t;
        CHECK_INT(tone_init(&t, TONE_SQUARE, freqs[i], RATE, 8192), 0);
        tone_render(&t, buf, RATE);
        int got = sign_changes(buf, RATE);
        int want = (int)(2 * freqs[i]);
        CHECK(got >= want - 1 && got <= want + 1);
        CHECK(buf[0] == 8192);
        int off_level = 0;
        for (size_t k = 0; k < RATE; k++)
            if (buf[k] != 8192 && buf[k] != -8192) off_level++;
        CHECK_INT(off_level, 0);
    }
    free(buf);
}

static void test_sine_peak(void)
{
    static const int16_t amps[] = { 8192, 32767, 1000 };
    static const uint32_t freqs[] = { 440, 1000, 3000 };
    int16_t *buf = malloc(RATE * sizeof(int16_t));
    CHECK(buf != NULL);
    if (!buf) return;
    for (size_t a = 0; a < sizeof(amps) / sizeof(amps[0]); a++) {
        for (size_t f = 0; f < sizeof(freqs) / sizeof(freqs[0]); f++) {
            tone_t t;
            CHECK_INT(tone_init(&t, TONE_SINE, freqs[f], RATE, amps[a]), 0);
            tone_render(&t, buf, RATE);
            int peak = 0;
            for (size_t k = 0; k < RATE; k++) {
                int v = abs(buf[k]);
                if (v > peak) peak = v;
            }
            CHECK(peak <= amps[a]);
            CHECK(peak * 100 >= amps[a] * 99);
            int got = sign_changes(buf, RATE);
            CHECK(got >= (int)(2 * freqs[f]) - 2 && got <= (int)(2 * freqs[f]) + 2);
        }
    }
    free(buf);
}

static void test_phase_continuity(void)
{
    static const tone_wave_t waves[] = { TONE_SINE, TONE_SQUARE };
    static const size_t ns[] = { 1, 7, 240, 1000 };
    for (size_t w = 0; w < 2; w++) {
        for (size_t i = 0; i < sizeof(ns) / sizeof(ns[0]); i++) {
            size_t n = ns[i];
            int16_t *one = calloc(2 * n, sizeof(int16_t));
            int16_t *two = calloc(2 * n, sizeof(int16_t));
            CHECK(one && two);
            if (one && two) {
                tone_t a, b;
                tone_init(&a, waves[w], 1234, RATE, 8192);
                tone_init(&b, waves[w], 1234, RATE, 8192);
                tone_render(&a, one, 2 * n);
                tone_render(&b, two, n);
                tone_render(&b, two + n, n);
                CHECK(memcmp(one, two, 2 * n * sizeof(int16_t)) == 0);
                CHECK(a.phase == b.phase);
            }
            free(one);
            free(two);
        }
    }
}

static void test_set_freq_keeps_phase(void)
{
    tone_t t;
    int16_t buf[100];
    CHECK_INT(tone_init(&t, TONE_SINE, 440, RATE, 8192), 0);
    tone_render(&t, buf, 100);
    uint32_t phase = t.phase;
    CHECK_INT(tone_set_freq(&t, 880), 0);
    CHECK(t.phase == phase);
    uint32_t step = t.step;
    CHECK_INT(tone_set_freq(&t, 0), -EINVAL);
    CHECK_INT(tone_set_freq(&t, RATE / 2 + 1), -EINVAL);
    CHECK(t.step == step);
}

static void test_rejections(void)
{
    tone_t t;
    CHECK_INT(tone_init(&t, TONE_SINE, 0, RATE, 8192), -EINVAL);
    CHECK_INT(tone_init(&t, TONE_SQUARE, 0, RATE, 8192), -EINVAL);
    CHECK_INT(tone_init(&t, TONE_SINE, RATE / 2 + 1, RATE, 8192), -EINVAL);
    CHECK_INT(tone_init(&t, TONE_SQUARE, 20000, RATE, 8192), -EINVAL);
    CHECK_INT(tone_init(&t, TONE_SINE, 440, 0, 8192), -EINVAL);
    CHECK_INT(tone_init(&t, TONE_SINE, 440, RATE, -1), -EINVAL);
    CHECK_INT(tone_init(&t, (tone_wave_t)7, 440, RATE, 8192), -EINVAL);
    CHECK_INT(tone_init(&t, TONE_SINE, RATE / 2, RATE, 8192), 0);
}

int main(void)
{
    test_square_crossings();
    test_sine_peak();
    test_phase_continuity();
    test_set_freq_keeps_phase();
    test_rejections();
    return t_report("test_tone");
}
