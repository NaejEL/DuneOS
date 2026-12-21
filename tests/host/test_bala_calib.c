/*
 * What bala says while it calibrates and when the calibration is refused (apps/user/bala/bala_calib.h).
 */
#include <string.h>

#include "bala_calib.h"
#include "tassert.h"

static void test_message_names_the_cause_and_the_bound(void)
{
    char b[BALA_CALIB_MSG_BYTES];
    int n = bala_calib_msg(b, sizeof(b), BALA_CALIB_MAX_P2P_RADS);
    CHECK(n > 0 && (size_t)n < sizeof(b));
    CHECK_STR(b, "bala: gyro not still (p2p > 30 mrad/s), set it down and retry");
}

static void test_hint_tells_the_person_to_hold_still(void)
{
    CHECK(strstr(BALA_CALIB_HINT, "keep still") != NULL);
}

static void test_retry_state(void)
{
    CHECK_INT(bala_calib_after_fail(false, false), BALA_CALIB_WAIT);
    CHECK_INT(bala_calib_after_fail(false, true), BALA_CALIB_AGAIN);
    CHECK_INT(bala_calib_after_fail(true, true), BALA_CALIB_STOP);
    CHECK_INT(bala_calib_after_fail(true, false), BALA_CALIB_STOP);
}

int main(void)
{
    test_message_names_the_cause_and_the_bound();
    test_hint_tells_the_person_to_hold_still();
    test_retry_state();
    return t_report("test_bala_calib");
}
