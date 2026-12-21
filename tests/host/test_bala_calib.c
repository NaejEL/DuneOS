/*
 * What bala says while it calibrates and when the calibration is refused (apps/user/bala/bala_calib.h).
 */
#include <string.h>

#include "bala_calib.h"
#include "tassert.h"

static void test_message_names_the_cause_and_the_bound(void)
{
    CHECK_STR(BALA_CALIB_MSG, "bala: gyro not still (p2p > 30 mrad/s), set it down and retry");
}

static void test_the_bound_in_rad_s_matches_the_one_in_the_message(void)
{
    CHECK((int)(BALA_CALIB_MAX_P2P_RADS * 1000.0f + 0.5f) == BALA_CALIB_MAX_P2P_MRADS);
}

static void test_hint_tells_the_person_to_hold_still(void)
{
    CHECK(strstr(BALA_CALIB_HINT, "keep still") != NULL);
}

int main(void)
{
    test_message_names_the_cause_and_the_bound();
    test_the_bound_in_rad_s_matches_the_one_in_the_message();
    test_hint_tells_the_person_to_hold_still();
    return t_report("test_bala_calib");
}
