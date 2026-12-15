/*
 * SETTINGS-07 — the two input preferences applied to a topology, compiled from
 * the shipped sdk/input/libinput.c (no fd, no libdune). Every topology is built
 * here, never read from a generated header (LEG-38).
 */

#include <string.h>

#include "duneos/input.h"
#include "tassert.h"

static input_topology_t tembed_map(void)
{
    input_topology_t t;
    memset(&t, 0, sizeof(t));
    t.version   = INPUT_TOPOLOGY_VERSION;
    t.batch_max = INPUT_INTENT_BATCH_MAX;
    t.n_axes    = 1;
    t.axes[0].code            = REL_WHEEL;
    t.axes[0].intent_neg      = INPUT_INTENT_PREV;
    t.axes[0].intent_pos      = INPUT_INTENT_NEXT;
    t.axes[0].counts_per_step = 1;
    t.n_keys = 2;
    t.keys[0].code        = KEY_ENTER;
    t.keys[0].intent      = INPUT_INTENT_VALIDATE;
    t.keys[0].intent_long = INPUT_INTENT_MENU;
    t.keys[0].long_ms     = 600;
    t.keys[1].code        = KEY_ESC;
    t.keys[1].intent      = INPUT_INTENT_BACK;
    return t;
}

static input_topology_t keyboard_map(void)
{
    input_topology_t t;
    memset(&t, 0, sizeof(t));
    t.version   = INPUT_TOPOLOGY_VERSION;
    t.flags     = INPUT_TOPO_KEYBOARD;
    t.batch_max = INPUT_INTENT_BATCH_MAX;
    return t;
}

typedef struct {
    input_topology_t     topo;
    duneos_input_state_t st;
} fx_t;

static void fx_init(fx_t *f, input_topology_t t)
{
    memset(f, 0, sizeof(*f));
    f->topo = t;
}

static int feed(fx_t *f, uint16_t type, uint16_t code, int32_t value, uint32_t ms,
                duneos_intent_t *out)
{
    input_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type    = type;
    ev.code    = code;
    ev.value   = value;
    ev.time_ms = ms;
    return duneos_input_translate(&f->topo, &f->st, &ev, out, INPUT_INTENT_BATCH_MAX);
}

/* The kind of the one intent a wheel notch yields, or NONE when it yields not
 * exactly one. */
static uint8_t notch(fx_t *f, int32_t delta)
{
    duneos_intent_t out[INPUT_INTENT_BATCH_MAX];
    int n = feed(f, INPUT_EV_REL, REL_WHEEL, delta, 0, out);
    return n == 1 ? out[0].kind : INPUT_INTENT_NONE;
}

static uint8_t key(fx_t *f, uint16_t code, int32_t value, uint32_t ms)
{
    duneos_intent_t out[INPUT_INTENT_BATCH_MAX];
    int n = feed(f, INPUT_EV_KEY, code, value, ms, out);
    return n >= 1 ? out[n - 1].kind : INPUT_INTENT_NONE;
}

static void double_click_validate(fx_t *f, uint32_t t0)
{
    key(f, KEY_ENTER, INPUT_VAL_PRESS, t0);
    key(f, KEY_ENTER, INPUT_VAL_RELEASE, t0 + 50);
    key(f, KEY_ENTER, INPUT_VAL_PRESS, t0 + 150);
    key(f, KEY_ENTER, INPUT_VAL_RELEASE, t0 + 200);
}

static void test_invert_flips_the_wheel_and_its_alt_pair(void)
{
    fx_t f;
    input_topology_t t = tembed_map();
    duneos_input_apply_prefs(&t, "1", 0);
    fx_init(&f, t);
    CHECK_INT(notch(&f, +1), INPUT_INTENT_PREV);
    CHECK_INT(notch(&f, -1), INPUT_INTENT_NEXT);

    double_click_validate(&f, 1000);
    CHECK(f.st.alt_latched);
    CHECK_INT(notch(&f, +1), INPUT_INTENT_ALT_PREV);

    fx_t g;
    fx_init(&g, tembed_map());
    CHECK_INT(notch(&g, +1), INPUT_INTENT_NEXT);
    CHECK_INT(notch(&g, -1), INPUT_INTENT_PREV);
    double_click_validate(&g, 1000);
    CHECK_INT(notch(&g, +1), INPUT_INTENT_ALT_NEXT);
}

static void test_invert_is_relative_to_a_board_that_reverses(void)
{
    input_topology_t t = tembed_map();
    t.axes[0].intent_neg = INPUT_INTENT_NEXT;
    t.axes[0].intent_pos = INPUT_INTENT_PREV;
    duneos_input_apply_prefs(&t, "1", 0);
    fx_t f;
    fx_init(&f, t);
    CHECK_INT(notch(&f, +1), INPUT_INTENT_NEXT);
    CHECK_INT(notch(&f, -1), INPUT_INTENT_PREV);
}

static void test_invert_leaves_a_keyboard_board_alone(void)
{
    input_topology_t t = keyboard_map();
    duneos_input_apply_prefs(&t, "1", "1000");
    fx_t f;
    fx_init(&f, t);
    CHECK_INT(key(&f, KEY_UP, INPUT_VAL_PRESS, 10), INPUT_INTENT_PREV);
    CHECK_INT(key(&f, KEY_DOWN, INPUT_VAL_PRESS, 20), INPUT_INTENT_NEXT);
}

static void test_hold_1000_moves_the_threshold_up(void)
{
    input_topology_t t = tembed_map();
    duneos_input_apply_prefs(&t, 0, "1000");
    fx_t f;

    fx_init(&f, t);
    key(&f, KEY_ENTER, INPUT_VAL_PRESS, 0);
    CHECK_INT(key(&f, KEY_ENTER, INPUT_VAL_RELEASE, 700), INPUT_INTENT_VALIDATE);

    fx_init(&f, t);
    key(&f, KEY_ENTER, INPUT_VAL_PRESS, 0);
    CHECK_INT(key(&f, KEY_ENTER, INPUT_VAL_RELEASE, 1000), INPUT_INTENT_MENU);

    fx_init(&f, t);
    key(&f, KEY_ENTER, INPUT_VAL_PRESS, 0);
    CHECK_INT(key(&f, KEY_ENTER, INPUT_VAL_REPEAT, 1000), INPUT_INTENT_MENU);
    CHECK_INT(key(&f, KEY_ENTER, INPUT_VAL_RELEASE, 1100), INPUT_INTENT_NONE);
}

static void test_hold_400_moves_the_threshold_down(void)
{
    input_topology_t t = tembed_map();
    duneos_input_apply_prefs(&t, 0, "400");
    fx_t f;
    fx_init(&f, t);
    key(&f, KEY_ENTER, INPUT_VAL_PRESS, 0);
    CHECK_INT(key(&f, KEY_ENTER, INPUT_VAL_RELEASE, 500), INPUT_INTENT_MENU);
}

static void test_a_long_press_still_neither_completes_nor_anchors_a_double_click(void)
{
    input_topology_t t = tembed_map();
    duneos_input_apply_prefs(&t, 0, "400");
    fx_t f;
    fx_init(&f, t);

    key(&f, KEY_ENTER, INPUT_VAL_PRESS, 1000);
    CHECK_INT(key(&f, KEY_ENTER, INPUT_VAL_RELEASE, 1500), INPUT_INTENT_MENU);
    key(&f, KEY_ENTER, INPUT_VAL_PRESS, 1600);
    key(&f, KEY_ENTER, INPUT_VAL_RELEASE, 1650);
    CHECK(!f.st.alt_latched);
}

static void test_a_key_without_intent_long_fires_on_press_under_the_pref(void)
{
    input_topology_t t = tembed_map();
    duneos_input_apply_prefs(&t, 0, "1000");
    CHECK_INT(t.keys[1].long_ms, 0);
    CHECK_INT(t.keys[1].intent_long, INPUT_INTENT_NONE);
    fx_t f;
    fx_init(&f, t);
    CHECK_INT(key(&f, KEY_ESC, INPUT_VAL_PRESS, 0), INPUT_INTENT_BACK);
    CHECK_INT(key(&f, KEY_ESC, INPUT_VAL_RELEASE, 5000), INPUT_INTENT_NONE);
}

static void test_a_rejected_value_leaves_the_board_topology(void)
{
    const char *bad_ms[] = { "", "abc", "-5", "600ms", " 600", "299", "2001", "99999",
                             "0", "0x400", "1e3" };
    const input_topology_t board = tembed_map();

    for (size_t i = 0; i < sizeof(bad_ms) / sizeof(bad_ms[0]); i++) {
        input_topology_t t = board;
        duneos_input_apply_prefs(&t, 0, bad_ms[i]);
        CHECK(memcmp(&t, &board, sizeof(t)) == 0);
    }

    const char *bad_inv[] = { "", "0", "true", "11", "01", "1 ", "yes" };
    for (size_t i = 0; i < sizeof(bad_inv) / sizeof(bad_inv[0]); i++) {
        input_topology_t t = board;
        duneos_input_apply_prefs(&t, bad_inv[i], 0);
        CHECK(memcmp(&t, &board, sizeof(t)) == 0);
    }

    input_topology_t t = board;
    duneos_input_apply_prefs(&t, 0, 0);
    CHECK(memcmp(&t, &board, sizeof(t)) == 0);
}

static void test_the_bounds_are_inclusive(void)
{
    input_topology_t t = tembed_map();
    duneos_input_apply_prefs(&t, 0, "300");
    CHECK_INT(t.keys[0].long_ms, 300);
    t = tembed_map();
    duneos_input_apply_prefs(&t, 0, "2000");
    CHECK_INT(t.keys[0].long_ms, 2000);
}

static void test_applying_is_from_the_board_not_cumulative(void)
{
    const input_topology_t board = tembed_map();
    input_topology_t t = board;
    duneos_input_apply_prefs(&t, "1", "800");
    input_topology_t u = board;
    duneos_input_apply_prefs(&u, "", "");
    CHECK(memcmp(&u, &board, sizeof(u)) == 0);
    CHECK(memcmp(&t, &board, sizeof(t)) != 0);
}

static void test_labels_ignore_the_prefs(void)
{
    const input_topology_t board = tembed_map();
    input_topology_t t = board;
    duneos_input_apply_prefs(&t, "1", "1000");
    const uint8_t intents[] = { INPUT_INTENT_PREV, INPUT_INTENT_NEXT,
                                INPUT_INTENT_VALIDATE, INPUT_INTENT_BACK,
                                INPUT_INTENT_MENU };
    for (size_t i = 0; i < sizeof(intents); i++) {
        const char *a = duneos_input_intent_label(&board, intents[i]);
        const char *b = duneos_input_intent_label(&t, intents[i]);
        CHECK(a != 0 && b != 0 && strcmp(a, b) == 0);
    }
    CHECK_STR(duneos_input_intent_label(&t, INPUT_INTENT_PREV), "Turn");
    CHECK_STR(duneos_input_intent_label(&t, INPUT_INTENT_MENU), "Hold");
    CHECK_STR(duneos_input_intent_label(&t, INPUT_INTENT_VALIDATE), "Press");
    CHECK_STR(duneos_input_intent_label(&t, INPUT_INTENT_BACK), "Back");
}

static void test_has_long_key_names_what_a_pref_can_touch(void)
{
    input_topology_t t = tembed_map();
    CHECK(duneos_input_has_long_key(&t));
    CHECK(!duneos_input_has_long_key(0));
    input_topology_t k = keyboard_map();
    CHECK(!duneos_input_has_long_key(&k));
    t.keys[0].long_ms = 0;
    CHECK(!duneos_input_has_long_key(&t));
}

int main(void)
{
    test_invert_flips_the_wheel_and_its_alt_pair();
    test_invert_is_relative_to_a_board_that_reverses();
    test_invert_leaves_a_keyboard_board_alone();
    test_hold_1000_moves_the_threshold_up();
    test_hold_400_moves_the_threshold_down();
    test_a_long_press_still_neither_completes_nor_anchors_a_double_click();
    test_a_key_without_intent_long_fires_on_press_under_the_pref();
    test_a_rejected_value_leaves_the_board_topology();
    test_the_bounds_are_inclusive();
    test_applying_is_from_the_board_not_cumulative();
    test_labels_ignore_the_prefs();
    test_has_long_key_names_what_a_pref_can_touch();
    return t_report("test_input_prefs");
}
