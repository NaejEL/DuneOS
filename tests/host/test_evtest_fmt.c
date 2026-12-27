/*
 * tests/host/test_evtest_fmt.c — evtest's event and header lines, from the shipped
 * apps/system/bin/evtest/evtest_fmt.c.
 */

#include <stdio.h>
#include <string.h>

#include "evtest_fmt.h"
#include "tassert.h"

static void test_key_event(void)
{
    char b[128];
    input_event_t ev = { .time_ms = 1234, .type = INPUT_EV_KEY, .code = KEY_ENTER, .value = 1 };
    CHECK(evtest_fmt_event(&ev, b, sizeof b) > 0);
    CHECK_STR(b, "Event: time 1.234000, type 1 (EV_KEY), code 13 (KEY_ENTER), value 1");

    ev = (input_event_t){ .time_ms = 61005, .type = INPUT_EV_KEY, .code = 'a', .value = 0 };
    CHECK(evtest_fmt_event(&ev, b, sizeof b) > 0);
    CHECK_STR(b, "Event: time 61.005000, type 1 (EV_KEY), code 97 (KEY_A), value 0");

    ev = (input_event_t){ .time_ms = 5, .type = INPUT_EV_KEY, .code = KEY_UP, .value = 2 };
    CHECK(evtest_fmt_event(&ev, b, sizeof b) > 0);
    CHECK(strstr(b, "time 0.005000") != NULL);
    CHECK(strstr(b, "code 132 (KEY_UP), value 2") != NULL);

    ev.code = '#';
    CHECK(evtest_fmt_event(&ev, b, sizeof b) > 0);
    CHECK(strstr(b, "code 35 (?)") != NULL);
}

static void test_rel_event(void)
{
    char b[128];
    input_event_t ev = { .time_ms = 2000, .type = INPUT_EV_REL, .code = REL_WHEEL, .value = -1 };
    CHECK(evtest_fmt_event(&ev, b, sizeof b) > 0);
    CHECK_STR(b, "Event: time 2.000000, type 2 (EV_REL), code 8 (REL_WHEEL), value -1");
}

static void test_no_fit(void)
{
    char b[8];
    input_event_t ev = { .time_ms = 1, .type = INPUT_EV_KEY, .code = KEY_ENTER, .value = 1 };
    CHECK_INT(evtest_fmt_event(&ev, b, sizeof b), -1);
}

#ifdef DUNEOS_HAVE_TOUCH
static void test_touch(void)
{
    char b[128];
    input_topology_t t = { .flags = INPUT_TOPO_TOUCH };
    CHECK(evtest_fmt_header(3, "d", &t, b, sizeof b) > 0);
    CHECK_STR(b, "  Event type 1 (EV_KEY)\n    Event code 330 (BTN_TOUCH)");
    CHECK(evtest_fmt_header(5, "d", &t, b, sizeof b) > 0);
    CHECK(strstr(b, "(EV_ABS)") && strstr(b, "(ABS_X)") && strstr(b, "(ABS_Y)"));
    CHECK(evtest_fmt_header(6, "d", &t, b, sizeof b) > 0);
    CHECK(strstr(b, "Testing") == b);

    input_event_t ev = { .time_ms = 1, .type = INPUT_EV_ABS, .code = ABS_Y, .value = 239 };
    CHECK(evtest_fmt_event(&ev, b, sizeof b) > 0);
    CHECK_STR(b, "Event: time 0.001000, type 3 (EV_ABS), code 1 (ABS_Y), value 239");
}
#endif

static void collect(const input_topology_t *t, char out[EVTEST_HEADER_LINES][64])
{
    for (unsigned i = 0; i < EVTEST_HEADER_LINES; i++) {
        out[i][0] = '\0';
        int n = evtest_fmt_header(i, "/dev/input/event0", t, out[i], 64);
        if (n <= 0) out[i][0] = '\0';
    }
}

static void test_header(void)
{
    char h[EVTEST_HEADER_LINES][64];
    input_topology_t t;

    memset(&t, 0, sizeof t);
    t.flags = INPUT_TOPO_KEYBOARD;
    collect(&t, h);
    CHECK(strstr(h[0], "Input driver version") == h[0]);
    CHECK_STR(h[1], "Input device name: \"/dev/input/event0\"");
    CHECK_STR(h[2], "Supported events:");
    CHECK_STR(h[3], "  Event type 1 (EV_KEY)");
    CHECK_STR(h[4], "");
    CHECK_STR(h[EVTEST_HEADER_LINES - 1], "Testing ... (interrupt to exit)");

    memset(&t, 0, sizeof t);
    t.n_axes = 1;
    t.n_keys = 1;
    collect(&t, h);
    CHECK_STR(h[3], "  Event type 1 (EV_KEY)");
    CHECK_STR(h[4], "  Event type 2 (EV_REL)");

    memset(&t, 0, sizeof t);
    collect(&t, h);
    CHECK_STR(h[3], "");
    CHECK_STR(h[4], "");
}

int main(void)
{
    test_key_event();
    test_rel_event();
    test_no_fit();
    test_header();
#ifdef DUNEOS_HAVE_TOUCH
    test_touch();
#endif
    return t_report("test_evtest_fmt");
}
