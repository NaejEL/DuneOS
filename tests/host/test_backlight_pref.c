/*
 * sdk/display/backlight.c — the `brightness` pref parser, compiled from the
 * shipped source with BACKLIGHT_PURE_ONLY so only the pure half builds.
 */

#define BACKLIGHT_PURE_ONLY
#include "../../sdk/display/backlight.c"
#include "tassert.h"

static void test_accepted(void)
{
    uint32_t v = 0;
    CHECK(backlight_pref_parse("10", &v));
    CHECK_INT(v, 10);
    CHECK(backlight_pref_parse("30", &v));
    CHECK_INT(v, 30);
    CHECK(backlight_pref_parse("99", &v));
    CHECK_INT(v, 99);
    CHECK(backlight_pref_parse("100", &v));
    CHECK_INT(v, 100);
    for (unsigned n = 10; n <= 100; n++) {
        char s[8];
        snprintf(s, sizeof(s), "%u", n);
        CHECK(backlight_pref_parse(s, &v));
        CHECK_INT(v, n);
    }
}

static void test_rejected(void)
{
    static const char *const bad[] = {
        "", "0", "9", "101", "abc", "50x", " 50", "50 ", "-10", "+50", "1e2",
        "1000", "99999999999999999999",
    };
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        uint32_t v = 77;
        CHECK(!backlight_pref_parse(bad[i], &v));
        CHECK_INT(v, 77);
    }
    uint32_t v = 77;
    CHECK(!backlight_pref_parse(NULL, &v));
    CHECK_INT(v, 77);
}

int main(void)
{
    test_accepted();
    test_rejected();
    return t_report("test_backlight_pref");
}
