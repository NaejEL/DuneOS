/* The radar loop must block for at least RADAR_MIN_YIELD_MS however late a frame ends. */
#include "radar_pace.h"
#include "tassert.h"

static void test_wait_never_below_the_yield(void)
{
    CHECK_INT((int)radar_wait_ms(1000, 1000), (int)RADAR_MIN_YIELD_MS);   /* due now */
    CHECK_INT((int)radar_wait_ms(1000, 1500), (int)RADAR_MIN_YIELD_MS);   /* frame ran late */
    CHECK_INT((int)radar_wait_ms(1000, 995),  (int)RADAR_MIN_YIELD_MS);   /* a tick shorter */
}

static void test_wait_is_the_remaining_time(void)
{
    CHECK_INT((int)radar_wait_ms(1040, 1000), 40);
}

static void test_wait_across_the_clock_wrap(void)
{
    CHECK_INT((int)radar_wait_ms(20, 0xFFFFFFF0u), 36);
    CHECK_INT((int)radar_wait_ms(0xFFFFFFF0u, 20), (int)RADAR_MIN_YIELD_MS);
}

int main(void)
{
    test_wait_never_below_the_yield();
    test_wait_is_the_remaining_time();
    test_wait_across_the_clock_wrap();
    return t_report("test_radar_pace");
}
