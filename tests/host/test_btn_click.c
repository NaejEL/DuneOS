/* One key, three meanings: btn_click.c, from the shipped source, looked at every 15 ms. */
#include "input/btn_click.h"
#include "tassert.h"

#define LONG_MS   500u
#define DOUBLE_MS 250u

static btn_click_t s;
static uint32_t    now;

/* Holds the key in one state for `ms`; what it said, one letter each. */
static const char *hold(bool down, uint32_t ms)
{
    static char said[8];
    int n = 0;
    for (uint32_t t = 0; t < ms; t += 15, now += 15) {
        btn_click_kind_t k = btn_click_step(&s, down, now, LONG_MS, DOUBLE_MS);
        if (k != BTN_CLICK_NONE && n < 7) said[n++] = " SLD"[k];
    }
    said[n] = '\0';
    return said;
}

static void run(uint32_t start)
{
    s = (btn_click_t){ 0 };
    now = start;
    CHECK_STR(hold(false, 1000), "");
    CHECK_STR(hold(true, 90), "");
    CHECK_STR(hold(false, 150), "");       /* not yet: a second press may come */
    CHECK_STR(hold(false, 90), "S");
    CHECK_STR(hold(false, 1000), "");

    CHECK_STR(hold(true, 90), "");
    CHECK_STR(hold(false, 90), "");
    CHECK_STR(hold(true, 900), "D");       /* at once, and holding on says nothing more */
    CHECK_STR(hold(false, 1000), "");

    CHECK_STR(hold(true, 480), "");
    CHECK_STR(hold(true, 600), "L");       /* while the finger is still there */
    CHECK_STR(hold(false, 1000), "");

    CHECK_STR(hold(true, 400), "");        /* slow but not long: a short press, on release */
    CHECK_STR(hold(false, 30), "S");
    CHECK_STR(hold(false, 1000), "");

    for (int i = 0; i < 3; i++) {          /* a steady rhythm slower than a double press */
        CHECK_STR(hold(true, 90), "");
        CHECK_STR(hold(false, 210), "S");
    }
    CHECK_STR(hold(false, 1000), "");
}

int main(void)
{
    run(1000);
    run(UINT32_MAX - 2000u);               /* across the clock's wrap */
    return t_report("test_btn_click");
}
