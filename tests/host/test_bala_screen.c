/*
 * test_bala_screen.c — the main screen's plain words (apps/user/bala/bala_screen.c).
 */
#include <string.h>

#include "bala_screen.h"
#include "tassert.h"

#define SCREEN_PX    320
#define FONT_PX_MAX  8     /* the widest glyph of the main screen's font */

static bala_screen_in_t in(bala_mode_t m, bool motors, bool base, bool imu, bool no_sd)
{
    bala_screen_in_t i = { m, motors, base, imu, no_sd, false };
    return i;
}

static void test_each_mode_has_its_headline(void)
{
    static const struct { bala_mode_t m; const char *head; } want[] = {
        { BALA_CALIB, "HOLD STILL" }, { BALA_IDLE, "STAND UP" }, { BALA_ARMING, "ARMING" },
        { BALA_RUN, "RUN" }, { BALA_FALLEN, "FALLEN" }, { BALA_FAULT, "FALLEN" },
    };
    for (unsigned k = 0; k < sizeof(want) / sizeof(want[0]); k++) {
        bala_screen_in_t i = in(want[k].m, true, true, true, false);
        bala_screen_text_t t = bala_screen_text(&i);
        CHECK_STR(t.headline, want[k].head);
        CHECK(t.instruction && t.instruction[0]);
        CHECK(t.note == NULL);
    }
}

static void test_motors_off_never_says_stand_up(void)
{
    for (int m = BALA_CALIB; m <= BALA_FAULT; m++) {
        bala_screen_in_t i = in((bala_mode_t)m, false, true, true, true);
        bala_screen_text_t t = bala_screen_text(&i);
        CHECK_STR(t.headline, "MOTORS OFF");
        CHECK(t.instruction[0]);
    }
}

static void test_a_missing_base_or_sensor_comes_first(void)
{
    bala_screen_in_t b = in(BALA_RUN, true, false, true, true);
    CHECK_STR(bala_screen_text(&b).headline, "BASE ASLEEP");
    CHECK_STR(bala_screen_text(&b).instruction, "Press the button on the base");
    bala_screen_in_t s = in(BALA_RUN, true, true, false, true);
    CHECK_STR(bala_screen_text(&s).headline, "SENSOR PROBLEM");
    CHECK_STR(bala_screen_text(&s).instruction, "Sensor not answering, retrying");
    bala_screen_in_t both = in(BALA_IDLE, false, false, false, true);
    CHECK_STR(bala_screen_text(&both).headline, "SENSOR PROBLEM");
    bala_screen_in_t off = in(BALA_IDLE, false, false, true, true);
    CHECK_STR(bala_screen_text(&off).headline, "BASE ASLEEP");
}

static void test_no_card_is_said(void)
{
    bala_screen_in_t i = in(BALA_IDLE, true, true, true, true);
    CHECK_STR(bala_screen_text(&i).note, "No SD: not recording");
    bala_screen_in_t with_card = in(BALA_IDLE, true, true, true, false);
    CHECK(bala_screen_text(&with_card).note == NULL);
}

static void test_a_failed_recording_is_said(void)
{
    bala_screen_in_t i = in(BALA_IDLE, true, true, true, false);
    i.rec_failed = true;
    const char *note = bala_screen_text(&i).note;
    CHECK_STR(note, "SD recording failed: see dmesg");
    CHECK(strlen(note) <= BALA_SCREEN_CHARS);
    CHECK(strlen(note) * FONT_PX_MAX <= SCREEN_PX);
}

static void test_every_string_fits_the_screen(void)
{
    for (int m = BALA_CALIB; m <= BALA_FAULT; m++) {
        for (int bits = 0; bits < 16; bits++) {
            bala_screen_in_t i = in((bala_mode_t)m, bits & 1, bits & 2, bits & 4, bits & 8);
            bala_screen_text_t t = bala_screen_text(&i);
            CHECK(t.headline && t.headline[0]);
            CHECK(t.instruction && t.instruction[0]);
            CHECK(strlen(t.headline) <= BALA_SCREEN_CHARS);
            CHECK(strlen(t.instruction) <= BALA_SCREEN_CHARS);
            CHECK(strlen(t.headline) * FONT_PX_MAX <= SCREEN_PX);
            CHECK(strlen(t.instruction) * FONT_PX_MAX <= SCREEN_PX);
            if (t.note) CHECK(strlen(t.note) * FONT_PX_MAX <= SCREEN_PX);
        }
    }
}

static void test_capture_results_have_distinct_reasons(void)
{
    CHECK(bala_screen_capture(BALA_CAP_NONE) == NULL);
    CHECK(bala_screen_capture(BALA_CAP_BUSY) == NULL);
    const char *r[] = { bala_screen_capture(BALA_CAP_OK), bala_screen_capture(BALA_CAP_MOVING),
                        bala_screen_capture(BALA_CAP_LEAN), bala_screen_capture(BALA_CAP_MOTORS) };
    for (int a = 0; a < 4; a++) {
        CHECK(r[a] != NULL && strlen(r[a]) * FONT_PX_MAX <= SCREEN_PX);
        for (int b = a + 1; b < 4; b++) CHECK(strcmp(r[a], r[b]) != 0);
    }
}

int main(void)
{
    test_each_mode_has_its_headline();
    test_motors_off_never_says_stand_up();
    test_a_missing_base_or_sensor_comes_first();
    test_no_card_is_said();
    test_a_failed_recording_is_said();
    test_every_string_fits_the_screen();
    test_capture_results_have_distinct_reasons();
    return t_report("test_bala_screen");
}
