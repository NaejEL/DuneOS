/*
 * test_bala_cmd.c — command arbitration (apps/user/bala/bala_cmd.c): freshness,
 * clamping, slewing, trick ownership, and that the module cannot enable the motors.
 */
#include "bala_cmd.h"
#include "tassert.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static void settle(bala_cmd_t *c, uint32_t t0, float *s, float *t)
{
    for (int i = 0; i < 100; i++) bala_cmd_step(c, t0 + 2 * (uint32_t)i, 0.01f, s, t);
}

static void test_fresh_source_drives(void)
{
    bala_cmd_t c;
    bala_cmd_init(&c, BALA_CMD_TIMEOUT_MS);
    float s, t;
    bala_cmd_step(&c, 0, 0.01f, &s, &t);
    CHECK(s == 0.0f && t == 0.0f);
    bala_cmd_post(&c, BALA_SRC_LOCAL, 0.5f, -0.25f, 1000);
    for (int i = 0; i < 100; i++) bala_cmd_step(&c, 1000 + (uint32_t)i, 0.01f, &s, &t);
    CHECK(fabsf(s - 0.5f) < 1e-5f && fabsf(t + 0.25f) < 1e-5f);
}

static void test_silent_source_contributes_zero(void)
{
    bala_cmd_t c;
    bala_cmd_init(&c, 300);
    bala_cmd_post(&c, BALA_SRC_REMOTE, 1.0f, 1.0f, 1000);
    float s, t;
    for (int i = 0; i < 100; i++) bala_cmd_step(&c, 1000 + (uint32_t)i, 0.01f, &s, &t);
    CHECK(s > 0.99f);
    bala_cmd_step(&c, 1301, 0.01f, &s, &t);
    CHECK(s < 0.99f);
    for (int i = 0; i < 100; i++) bala_cmd_step(&c, 1400 + (uint32_t)i, 0.01f, &s, &t);
    CHECK(s == 0.0f && t == 0.0f);
}

static void test_edge_of_the_timeout(void)
{
    bala_cmd_t c;
    bala_cmd_init(&c, 300);
    bala_cmd_post(&c, BALA_SRC_LOCAL, 1.0f, 0.0f, 1000);
    float s = 0, t = 0;
    for (int i = 0; i < 30; i++) bala_cmd_step(&c, 1300, 0.01f, &s, &t);
    CHECK(s > 0.5f);
    float s2 = s;
    bala_cmd_step(&c, 1301, 0.01f, &s, &t);
    CHECK(s < s2);
}

static void test_inputs_are_clamped(void)
{
    bala_cmd_t c;
    bala_cmd_init(&c, 300);
    bala_cmd_post(&c, BALA_SRC_LOCAL, 7.0f, -9.0f, 0);
    float s, t;
    settle(&c, 0, &s, &t);
    CHECK(s == 1.0f && t == -1.0f);
}

static void test_slew_limits_the_change(void)
{
    bala_cmd_t c;
    bala_cmd_init(&c, 300);
    bala_cmd_post(&c, BALA_SRC_LOCAL, 1.0f, 0.0f, 0);
    float s, t;
    bala_cmd_step(&c, 0, 0.01f, &s, &t);
    CHECK(fabsf(s - BALA_CMD_SLEW_PER_S * 0.01f) < 1e-6f);
}

static void test_newest_source_wins(void)
{
    bala_cmd_t c;
    bala_cmd_init(&c, 300);
    bala_cmd_post(&c, BALA_SRC_LOCAL, 0.2f, 0.0f, 100);
    bala_cmd_post(&c, BALA_SRC_REMOTE, -0.6f, 0.0f, 110);
    float s, t;
    for (int i = 0; i < 100; i++) bala_cmd_step(&c, 120, 0.01f, &s, &t);
    CHECK(fabsf(s + 0.6f) < 1e-5f);
    bala_cmd_post(&c, BALA_SRC_LOCAL, 0.2f, 0.0f, 130);
    for (int i = 0; i < 100; i++) bala_cmd_step(&c, 140, 0.01f, &s, &t);
    CHECK(fabsf(s - 0.2f) < 1e-5f);
}

static void test_falls_back_to_the_other_live_source(void)
{
    bala_cmd_t c;
    bala_cmd_init(&c, 300);
    bala_cmd_post(&c, BALA_SRC_LOCAL, 0.4f, 0.0f, 1200);
    bala_cmd_post(&c, BALA_SRC_REMOTE, -0.6f, 0.0f, 1000);
    float s, t;
    for (int i = 0; i < 100; i++) bala_cmd_step(&c, 1350, 0.01f, &s, &t);
    CHECK(fabsf(s - 0.4f) < 1e-5f);
}

static void test_trick_request_and_owner(void)
{
    bala_cmd_t c;
    bala_cmd_init(&c, 300);
    CHECK_INT(bala_cmd_take_trick(&c), BALA_TRICK_NONE);
    bala_cmd_trick(&c, BALA_SRC_REMOTE, BALA_TRICK_TURN_R90, 1000);
    CHECK_INT(bala_cmd_take_trick(&c), BALA_TRICK_TURN_R90);
    CHECK_INT(bala_cmd_take_trick(&c), BALA_TRICK_NONE);
    bala_cmd_trick_started(&c);
    CHECK(!bala_cmd_trick_orphaned(&c, 1200));
    CHECK(bala_cmd_trick_orphaned(&c, 1301));
    CHECK(!bala_cmd_trick_orphaned(&c, 1400));
}

static void test_trick_owner_keeps_alive_by_posting(void)
{
    bala_cmd_t c;
    bala_cmd_init(&c, 300);
    bala_cmd_trick(&c, BALA_SRC_LOCAL, BALA_TRICK_SPIN_R360, 0);
    (void)bala_cmd_take_trick(&c);
    bala_cmd_trick_started(&c);
    for (uint32_t t = 100; t < 2000; t += 100) {
        bala_cmd_post(&c, BALA_SRC_LOCAL, 0.0f, 0.0f, t);
        CHECK(!bala_cmd_trick_orphaned(&c, t + 50));
    }
}

static void test_trick_done_clears_ownership(void)
{
    bala_cmd_t c;
    bala_cmd_init(&c, 300);
    bala_cmd_trick(&c, BALA_SRC_LOCAL, BALA_TRICK_STEP_FWD, 0);
    (void)bala_cmd_take_trick(&c);
    bala_cmd_trick_started(&c);
    bala_cmd_trick_done(&c);
    CHECK(!bala_cmd_trick_orphaned(&c, 5000));
}

static void test_bad_trick_and_source_ignored(void)
{
    bala_cmd_t c;
    bala_cmd_init(&c, 300);
    bala_cmd_trick(&c, BALA_SRC_LOCAL, BALA_TRICK_NONE, 0);
    bala_cmd_trick(&c, BALA_SRC_LOCAL, BALA_TRICK_COUNT, 0);
    bala_cmd_trick(&c, (bala_src_t)7, BALA_TRICK_TURN_R90, 0);
    bala_cmd_post(&c, (bala_src_t)7, 1.0f, 1.0f, 0);
    CHECK_INT(bala_cmd_take_trick(&c), BALA_TRICK_NONE);
    CHECK_INT(c.newest, -1);
}

static void test_header_cannot_enable_the_motors(void)
{
    FILE *f = fopen("../../apps/user/bala/bala_cmd.h", "r");
    CHECK(f != NULL);
    if (!f) return;
    char line[256];
    int bad = 0;
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == ' ' || line[0] == '/' || line[0] == '*') continue;
        if (strstr(line, "enable")) bad++;
    }
    fclose(f);
    CHECK_INT(bad, 0);
}

int main(void)
{
    test_fresh_source_drives();
    test_silent_source_contributes_zero();
    test_edge_of_the_timeout();
    test_inputs_are_clamped();
    test_slew_limits_the_change();
    test_newest_source_wins();
    test_falls_back_to_the_other_live_source();
    test_trick_request_and_owner();
    test_trick_owner_keeps_alive_by_posting();
    test_trick_done_clears_ownership();
    test_bad_trick_and_source_ignored();
    test_header_cannot_enable_the_motors();
    return t_report("test_bala_cmd");
}
