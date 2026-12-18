/* The radar control line offers demo only when a sensor is open. */
#include <string.h>
#include "radar_hint.h"
#include "tassert.h"

static void check(bool kb, bool sensor, const char *zoom, const char *demo, const char *want)
{
    char h[32];
    radar_hint(h, sizeof(h), kb, sensor, zoom, demo);
    CHECK_STR(h, want);
}

int main(void)
{
    check(true,  true,  NULL, NULL, "z zoom  d demo");
    check(true,  false, NULL, NULL, "z zoom");
    check(false, true,  "Turn", "Press", "Turn zoom  Press demo");
    check(false, false, "Turn", "Press", "Turn zoom");
    check(false, true,  NULL, "Press", "Press demo");
    check(false, false, NULL, "Press", "");
    return t_report("test_radar_hint");
}
