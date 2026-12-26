/*
 * Touch, from the shipped sources: the controller's registers to screen positions, the pending
 * positions in the event ring, and the gestures of libinput (built with DUNEOS_HAVE_TOUCH).
 */
#include "duneos/input.h"
#include "duneos/ui_vkbd.h"
#include "touch_point.h"
#include "tassert.h"

static void test_registers(void)
{
    touch_point_t p = ft6x36_parse((const uint8_t[5]){ 1, 0x80, 0xE0, 0x00, 0x12 });
    CHECK(p.down);
    CHECK_INT(p.x, 0xE0);
    CHECK_INT(p.y, 0x12);
    CHECK(!ft6x36_parse((const uint8_t[5]){ 0, 0x40, 10, 0, 10 }).down);
    p = cst3530_parse((const uint8_t[9]){ 0, 0, 0, 1, 0x2C, 0x3A, 40, 0x10, 0x20 });
    CHECK(p.down);
    CHECK_INT(p.x, 0x2C);
    CHECK_INT(p.y, 0x13A);
    CHECK(!ft6x36_parse((const uint8_t[5]){ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF }).down);
}

static void at(touch_point_t p, unsigned turns, uint16_t w, uint16_t h, int x, int y)
{
    touch_point_t s = touch_to_screen(p, w, h, turns);
    CHECK(s.down);
    CHECK_INT(s.x, x);
    CHECK_INT(s.y, y);
}

/* A 200 x 100 controller; the screen turned clockwise under it. */
static void test_rotation(void)
{
    touch_point_t p = { .down = true, .x = 30, .y = 10 };
    at(p, 0, 200, 100, 30, 10);
    at(p, 1, 100, 200, 10, 169);
    at(p, 2, 200, 100, 169, 89);
    at(p, 3, 100, 200, 89, 30);
    p.x = 500; p.y = 500;
    at(p, 0, 200, 100, 199, 99);
    at(p, 1, 100, 200, 99, 0);
    at(p, 2, 200, 100, 0, 0);
    at(p, 3, 100, 200, 0, 199);
}

#define RING 8
static void test_pending_positions(void)
{
    input_event_t r[RING];
    int head = 6, tail = 6, kept = 0;
    input_event_t in[] = {
        { .type = INPUT_EV_KEY, .code = BTN_TOUCH, .value = 1 },
        { .type = INPUT_EV_ABS, .code = ABS_X, .value = 10 },
        { .type = INPUT_EV_ABS, .code = ABS_Y, .value = 20 },
        { .type = INPUT_EV_ABS, .code = ABS_X, .value = 11 },
        { .type = INPUT_EV_ABS, .code = ABS_X, .value = 12 },
        { .type = INPUT_EV_ABS, .code = ABS_Y, .value = 21 },
        { .type = INPUT_EV_ABS, .code = ABS_X, .value = 90 },
        { .type = INPUT_EV_KEY, .code = BTN_TOUCH, .value = 0 },
        { .type = INPUT_EV_ABS, .code = ABS_X, .value = 5 },
    };
    for (unsigned i = 0; i < sizeof(in) / sizeof(in[0]); i++) {
        if (touch_coalesce(r, RING, head, tail, &in[i])) continue;
        r[head] = in[i];
        head = (head + 1) % RING;
        kept++;
    }
    static const int want[] = { 1, 10, 20, 90, 21, 0, 5 };
    CHECK_INT(kept, 7);
    for (int i = 0; i < 7; i++) CHECK_INT(r[(tail + i) % RING].value, want[i]);
}

/* ----- gestures ----- */

static const input_topology_t s_topo = {
    .version = INPUT_TOPOLOGY_VERSION, .flags = INPUT_TOPO_TOUCH, .batch_max = INPUT_INTENT_BATCH_MAX,
};
static duneos_input_state_t s_st;
static uint32_t s_ms;
static char     s_got[64];

static void feed(uint8_t type, uint16_t code, int value)
{
    static const char k_name[] = "-pnlrvb..m";
    duneos_intent_t out[INPUT_INTENT_BATCH_MAX];
    input_event_t ev = { .time_ms = s_ms, .type = type, .code = code, .value = value };
    int n = duneos_input_translate(&s_topo, &s_st, &ev, out, INPUT_INTENT_BATCH_MAX);
    size_t at = strlen(s_got);
    for (int i = 0; i < n; i++) s_got[at++] = k_name[out[i].kind];
    s_got[at] = '\0';
}

static void move_to(int x, int y) { feed(INPUT_EV_ABS, ABS_X, x); feed(INPUT_EV_ABS, ABS_Y, y); }

static void swipe(int x0, int y0, int x1, int y1, int steps, uint32_t ms)
{
    s_got[0] = '\0';
    s_ms += 1000;
    feed(INPUT_EV_KEY, BTN_TOUCH, INPUT_VAL_PRESS);
    move_to(x0, y0);
    for (int i = 1; i <= steps; i++) {
        s_ms += ms / (uint32_t)steps;
        move_to(x0 + (x1 - x0) * i / steps, y0 + (y1 - y0) * i / steps);
    }
    feed(INPUT_EV_KEY, BTN_TOUCH, INPUT_VAL_RELEASE);
}

static void test_gestures(void)
{
    swipe(120, 120, 123, 118, 2, 80);   CHECK_STR(s_got, "v");
    swipe(120, 120, 122, 121, 2, 700);  CHECK_STR(s_got, "m");
    swipe(120, 150, 120, 130, 2, 60);   CHECK_STR(s_got, "n");
    swipe(120, 100, 121, 125, 2, 60);   CHECK_STR(s_got, "p");
    swipe(120, 100, 100, 102, 2, 60);   CHECK_STR(s_got, "l");
    swipe(120, 100, 140, 102, 2, 60);   CHECK_STR(s_got, "r");
    swipe(120, 200, 120, 100, 50, 900); CHECK_STR(s_got, "nnn");
    swipe(120, 200, 120, 40, 1, 40);    CHECK_STR(s_got, "n");
    swipe(5, 100, 90, 104, 9, 200);     CHECK_STR(s_got, "b");
    swipe(5, 100, 30, 104, 9, 200);     CHECK_STR(s_got, "");       /* taken back */
    swipe(5, 100, 5, 60, 4, 200);       CHECK_STR(s_got, "n");

    s_st.touch_follow = true;
    swipe(200, 100, 60, 104, 9, 200);   CHECK_STR(s_got, "");
    CHECK_INT(s_st.touch.move, INPUT_TOUCH_HORIZONTAL);
    CHECK_INT(s_st.touch.x - s_st.touch.x0, -140);
    swipe(120, 150, 120, 130, 2, 60);   CHECK_STR(s_got, "n");
    s_st.touch_follow = false;

    /* The rest of a touch that woke the screen: no press was seen. */
    s_got[0] = '\0';
    move_to(10, 10);
    move_to(200, 10);
    feed(INPUT_EV_KEY, BTN_TOUCH, INPUT_VAL_RELEASE);
    CHECK_STR(s_got, "");
}

static void test_labels(void)
{
    CHECK_STR(duneos_input_intent_label(&s_topo, INPUT_INTENT_VALIDATE), "Tap");
    CHECK_STR(duneos_input_intent_label(&s_topo, INPUT_INTENT_NEXT), "Swipe");
    CHECK_STR(duneos_input_intent_label(&s_topo, INPUT_INTENT_BACK), "Edge");
    CHECK_STR(duneos_input_intent_label(&s_topo, INPUT_INTENT_MENU), "Hold");
}

/* The on-screen keyboard's selection goes where the finger goes. */
static void test_keyboard(void)
{
    char buf[8] = "";
    ui_vkbd_t k;
    ui_vkbd_init(&k, 0, 0, 240, 120, buf, sizeof(buf));
    int at0 = k.sel;
    duneos_intent_t down = { .kind = INPUT_INTENT_PREV }, right = { .kind = INPUT_INTENT_ALT_NEXT };
    ui_vkbd_intent(&k, &down);
    CHECK_INT(k.sel, at0 + UI_VKBD_COLS);
    ui_vkbd_intent(&k, &right);
    CHECK_INT(k.sel, at0 + UI_VKBD_COLS + 1);
}

int main(void)
{
    test_registers();
    test_rotation();
    test_pending_positions();
    test_gestures();
    test_labels();
    test_keyboard();
    return t_report("test_touch");
}
