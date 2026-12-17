/* apps/user/tone/tone_ui.h — pitch direction and hint-line width. Topologies
 * are built here (LEG-38). */

#include <string.h>

#include "duneos/gfx.h"
#include "tone_ui.h"
#include "tassert.h"

static input_topology_t keyboard_map(void)
{
    input_topology_t t;
    memset(&t, 0, sizeof(t));
    t.version = INPUT_TOPOLOGY_VERSION;
    t.flags   = INPUT_TOPO_KEYBOARD;
    return t;
}

static input_topology_t rotary_map(void)
{
    input_topology_t t;
    memset(&t, 0, sizeof(t));
    t.version = INPUT_TOPOLOGY_VERSION;
    t.n_axes = 1;
    t.axes[0].code = REL_WHEEL;
    t.axes[0].intent_neg = INPUT_INTENT_PREV;
    t.axes[0].intent_pos = INPUT_INTENT_NEXT;
    t.axes[0].counts_per_step = 1;
    t.n_keys = 2;
    t.keys[0].code = KEY_ENTER;
    t.keys[0].intent = INPUT_INTENT_VALIDATE;
    t.keys[1].code = KEY_ESC;
    t.keys[1].intent = INPUT_INTENT_BACK;
    return t;
}

static void test_keyboard_up_raises(void)
{
    input_topology_t t = keyboard_map();
    CHECK_INT(tone_pitch_step(&t, INPUT_INTENT_PREV), 1);
    CHECK_INT(tone_pitch_step(&t, INPUT_INTENT_NEXT), -1);
    CHECK_INT(tone_pitch_step(&t, INPUT_INTENT_ALT_NEXT), 1);
    CHECK_INT(tone_pitch_step(&t, INPUT_INTENT_ALT_PREV), -1);
    CHECK_INT(tone_pitch_step(&t, INPUT_INTENT_VALIDATE), 0);
}

static void test_rotary_clockwise_raises(void)
{
    input_topology_t t = rotary_map();
    CHECK_INT(tone_pitch_step(&t, INPUT_INTENT_NEXT), 1);
    CHECK_INT(tone_pitch_step(&t, INPUT_INTENT_ALT_NEXT), 1);
    CHECK_INT(tone_pitch_step(&t, INPUT_INTENT_PREV), -1);
    CHECK_INT(tone_pitch_step(&t, INPUT_INTENT_ALT_PREV), -1);
}

static void check_fits(const input_topology_t *t, int width_px)
{
    char l1[64], l2[64];
    int cols = width_px / GFX_FONT_W;
    tone_hint_lines(t, cols, l1, l2);
    CHECK((int)strlen(l1) <= cols);
    CHECK((int)strlen(l2) <= cols);
    CHECK(strstr(l2, "exit") != NULL);
    CHECK(strstr(l2, "play") != NULL);
}

static void test_hint_fits_both_panels(void)
{
    input_topology_t k = keyboard_map();
    input_topology_t r = rotary_map();
    check_fits(&k, 240);
    check_fits(&r, 320);
    check_fits(&r, 240);
}

int main(void)
{
    test_keyboard_up_raises();
    test_rotary_clockwise_raises();
    test_hint_fits_both_panels();
    return t_report("test_tone_ui");
}
