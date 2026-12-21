/*
 * The LED input the remote fills (apps/user/bala/bala_led_remote.h): the link state, the lost
 * window, and the driver's command standing in for the references. Nothing here can enable the
 * motors; the input struct only carries what to show.
 */
#include <string.h>

#include "bala_led.h"
#include "bala_led_remote.h"
#include "tassert.h"

static bala_led_in_t blank(void)
{
    bala_led_in_t in;
    memset(&in, 0, sizeof(in));
    in.mode = BALA_RUN;
    in.motors_on = true;
    return in;
}

static void test_the_link_state_reaches_the_led_input(void)
{
    bala_remote_t r;
    memset(&r, 0, sizeof(r));
    bala_led_in_t in = blank();

    r.state = BALA_REMOTE_OFF;
    bala_led_in_remote(&in, &r, 1000);
    CHECK_INT(in.remote, BALA_LED_REMOTE_NONE);
    r.state = BALA_REMOTE_WAIT;
    bala_led_in_remote(&in, &r, 1000);
    CHECK_INT(in.remote, BALA_LED_REMOTE_NONE);
    r.state = BALA_REMOTE_LISTEN;
    bala_led_in_remote(&in, &r, 1000);
    CHECK_INT(in.remote, BALA_LED_REMOTE_LISTENING);
    CHECK_INT(bala_led_marker_of(&in), BALA_LED_MARKER_NONE);
    r.state = BALA_REMOTE_DRIVE;
    bala_led_in_remote(&in, &r, 1000);
    CHECK_INT(in.remote, BALA_LED_REMOTE_DRIVER);
    CHECK_INT(bala_led_marker_of(&in), BALA_LED_MARKER_DRIVER);
}

static void test_a_lost_driver_shows_for_two_seconds(void)
{
    bala_remote_t r;
    memset(&r, 0, sizeof(r));
    bala_led_in_t in = blank();
    r.state = BALA_REMOTE_LISTEN;
    r.lost_ms = 5000;

    bala_led_in_remote(&in, &r, 5000);
    CHECK_INT(in.remote, BALA_LED_REMOTE_LOST);
    CHECK_INT(bala_led_marker_of(&in), BALA_LED_MARKER_LOST);
    bala_led_in_remote(&in, &r, 5000 + BALA_LED_REMOTE_LOST_MS - 1);
    CHECK_INT(in.remote, BALA_LED_REMOTE_LOST);
    bala_led_in_remote(&in, &r, 5000 + BALA_LED_REMOTE_LOST_MS);
    CHECK_INT(in.remote, BALA_LED_REMOTE_LISTENING);

    r.state = BALA_REMOTE_DRIVE;
    bala_led_in_remote(&in, &r, 5100);
    CHECK_INT(in.remote, BALA_LED_REMOTE_DRIVER);

    r.state = BALA_REMOTE_OFF;
    bala_led_in_remote(&in, &r, 5100);
    CHECK_INT(in.remote, BALA_LED_REMOTE_NONE);
}

static void test_the_drivers_command_is_the_reference_while_it_drives(void)
{
    bala_remote_t r;
    memset(&r, 0, sizeof(r));
    bala_led_in_t in = blank();
    in.ref_speed = 0.0f;
    in.ref_turn = 0.0f;
    CHECK_INT(bala_led_classify(&in), BALA_LED_BALANCE);

    r.state = BALA_REMOTE_DRIVE;
    r.st.speed = 0.6f;
    r.st.turn = -0.2f;
    bala_led_in_remote(&in, &r, 100);
    CHECK(in.ref_speed == 0.6f && in.ref_turn == -0.2f);
    CHECK_INT(bala_led_classify(&in), BALA_LED_DRIVE);

    in = blank();
    r.state = BALA_REMOTE_LISTEN;
    bala_led_in_remote(&in, &r, 100);
    CHECK(in.ref_speed == 0.0f && in.ref_turn == 0.0f);
    CHECK_INT(bala_led_classify(&in), BALA_LED_BALANCE);
}

static void test_the_remote_leaves_the_motor_flag_alone(void)
{
    bala_remote_t r;
    memset(&r, 0, sizeof(r));
    r.state = BALA_REMOTE_DRIVE;
    bala_led_in_t in = blank();
    in.motors_on = false;
    bala_led_in_remote(&in, &r, 0);
    CHECK(!in.motors_on);
    in.motors_on = true;
    bala_led_in_remote(&in, &r, 0);
    CHECK(in.motors_on);
}

int main(void)
{
    test_the_link_state_reaches_the_led_input();
    test_a_lost_driver_shows_for_two_seconds();
    test_the_drivers_command_is_the_reference_while_it_drives();
    test_the_remote_leaves_the_motor_flag_alone();
    return t_report("test_bala_led_remote");
}
