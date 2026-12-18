/*
 * sdk/input/libinput.c, the touch half: frames to pointer samples and gesture
 * intents. Pure core, host-compiled; every topology and frame is built here.
 * Ranges 0..479 x 0..799: every threshold scales from the short side (480):
 * slop 19, step 48 on both axes, edge band 29, edge travel 72.
 */

#include <string.h>

#include "duneos/input.h"
#include "tassert.h"

#include <stddef.h>

/* AC2: the layout the kernel copies out whole, as it was before touch. */
_Static_assert(sizeof(input_topology_t) == 92, "input_topology_t grew");
_Static_assert(offsetof(input_topology_t, flags) == 2, "flags moved");
_Static_assert(offsetof(input_topology_t, keys) == 8, "keys moved");
_Static_assert(offsetof(input_topology_t, axes) == 80, "axes moved");
_Static_assert(INPUT_TOPOLOGY_VERSION == 1, "topology version bumped");
_Static_assert(sizeof(input_event_t) == 12, "input_event_t changed");

typedef struct {
    input_topology_t     topo;
    duneos_input_state_t st;
    uint32_t             t;
    duneos_intent_t      intents[64];
    int                  n_intents;
    duneos_pointer_t     samples[64];
    int                  n_samples;
} rig_t;

static void rig_init(rig_t *r)
{
    memset(r, 0, sizeof(*r));
    r->topo.version   = INPUT_TOPOLOGY_VERSION;
    r->topo.flags     = INPUT_TOPO_TOUCH;
    r->topo.batch_max = INPUT_INTENT_BATCH_MAX;
    input_absinfo_t abs = { 0, 479, 0, 799 };
    duneos_input_set_abs(&r->st, &abs);
}

static void feed(rig_t *r, uint8_t type, uint16_t code, int32_t value)
{
    input_event_t ev = { .time_ms = r->t, .type = type, .code = code, .value = value };
    duneos_intent_t out[INPUT_INTENT_BATCH_MAX];
    duneos_pointer_t pt;
    int np = 0;
    int n = duneos_input_translate_ptr(&r->topo, &r->st, &ev, out, INPUT_INTENT_BATCH_MAX,
                                       &pt, 1, &np);
    for (int i = 0; i < n && r->n_intents < 64; i++) r->intents[r->n_intents++] = out[i];
    if (np && r->n_samples < 64) r->samples[r->n_samples++] = pt;
}

static void press(rig_t *r, int x, int y)
{
    feed(r, INPUT_EV_KEY, BTN_TOUCH, INPUT_VAL_PRESS);
    feed(r, INPUT_EV_ABS, ABS_X, x);
    feed(r, INPUT_EV_ABS, ABS_Y, y);
    feed(r, INPUT_EV_SYN, SYN_REPORT, 0);
}

static void move(rig_t *r, int x, int y)
{
    feed(r, INPUT_EV_ABS, ABS_X, x);
    feed(r, INPUT_EV_ABS, ABS_Y, y);
    feed(r, INPUT_EV_SYN, SYN_REPORT, 0);
}

static void lift(rig_t *r)
{
    feed(r, INPUT_EV_KEY, BTN_TOUCH, INPUT_VAL_RELEASE);
    feed(r, INPUT_EV_SYN, SYN_REPORT, 0);
}

static int count(const rig_t *r, uint8_t kind)
{
    int n = 0;
    for (int i = 0; i < r->n_intents; i++) n += r->intents[i].kind == kind;
    return n;
}

static void case_samples(void)
{
    rig_t r;
    rig_init(&r);
    r.t = 100;
    press(&r, 10, 20);
    CHECK_INT(r.n_samples, 1);
    CHECK_INT(r.samples[0].phase, DUNEOS_POINTER_DOWN);
    CHECK_INT(r.samples[0].x, 10);
    CHECK_INT(r.samples[0].y, 20);
    CHECK_INT(r.samples[0].time_ms, 100);

    /* a lone ABS event assembles nothing until SYN_REPORT */
    r.t = 110;
    feed(&r, INPUT_EV_ABS, ABS_X, 12);
    CHECK_INT(r.n_samples, 1);
    feed(&r, INPUT_EV_SYN, SYN_REPORT, 0);
    CHECK_INT(r.n_samples, 2);
    CHECK_INT(r.samples[1].phase, DUNEOS_POINTER_MOVE);
    CHECK_INT(r.samples[1].x, 12);
    CHECK_INT(r.samples[1].time_ms, 110);

    /* a frame that changed nothing yields nothing */
    feed(&r, INPUT_EV_SYN, SYN_REPORT, 0);
    CHECK_INT(r.n_samples, 2);

    r.t = 120;
    lift(&r);
    CHECK_INT(r.n_samples, 3);
    CHECK_INT(r.samples[2].phase, DUNEOS_POINTER_UP);
    CHECK_INT(r.samples[2].x, 12);
    CHECK_INT(r.samples[2].y, 20);
    CHECK_INT(r.samples[2].time_ms, 120);
}

static void case_press_while_open_cancels(void)
{
    rig_t r;
    rig_init(&r);
    r.t = 100;
    press(&r, 100, 300);
    r.t = 200;
    press(&r, 200, 300);
    CHECK_INT(r.n_samples, 3);
    CHECK_INT(r.samples[1].phase, DUNEOS_POINTER_CANCEL);
    CHECK_INT(r.samples[2].phase, DUNEOS_POINTER_DOWN);
    r.t = 250;
    lift(&r);
    /* the cancelled contact gave no intent; the new one is a tap */
    CHECK_INT(r.n_intents, 1);
    CHECK_INT(r.intents[0].kind, INPUT_INTENT_VALIDATE);
}

static void case_tap_and_hold(void)
{
    rig_t r;
    rig_init(&r);
    r.t = 1000;
    press(&r, 200, 300);
    move(&r, 205, 305);
    r.t = 1599;
    lift(&r);
    CHECK_INT(r.n_intents, 1);
    CHECK_INT(r.intents[0].kind, INPUT_INTENT_VALIDATE);

    rig_init(&r);
    r.t = 1000;
    press(&r, 200, 300);
    r.t = 1600;
    move(&r, 202, 300);
    CHECK_INT(count(&r, INPUT_INTENT_MENU), 1);
    r.t = 1700;
    lift(&r);
    CHECK_INT(r.n_intents, 1);
    CHECK_INT(count(&r, INPUT_INTENT_VALIDATE), 0);

    /* no frame before the release: the hold resolves there, once */
    rig_init(&r);
    r.t = 1000;
    press(&r, 200, 300);
    r.t = 2500;
    lift(&r);
    CHECK_INT(r.n_intents, 1);
    CHECK_INT(r.intents[0].kind, INPUT_INTENT_MENU);
}

static void case_axis_lock(void)
{
    rig_t r;
    rig_init(&r);
    r.t = 1000;
    press(&r, 200, 300);
    move(&r, 200, 330);          /* 30 > slop 19, vertical */
    r.t = 1700;
    move(&r, 200, 331);          /* past the hold time: no MENU after a lock */
    lift(&r);
    CHECK_INT(count(&r, INPUT_INTENT_MENU), 0);
    CHECK_INT(count(&r, INPUT_INTENT_VALIDATE), 0);
}

static void case_vertical_drag(void)
{
    rig_t r;
    rig_init(&r);
    r.t = 1000;
    press(&r, 200, 700);
    for (int i = 1; i <= 5; i++) { r.t += 10; move(&r, 200, 700 - 40 * i); }
    CHECK_INT(count(&r, INPUT_INTENT_NEXT), 4);     /* 200 px up, 48 px per step */
    CHECK_INT(count(&r, INPUT_INTENT_PREV), 0);
    lift(&r);
    CHECK_INT(r.n_intents, 4);

    rig_init(&r);
    r.t = 1000;
    press(&r, 200, 100);
    for (int i = 1; i <= 10; i++) { r.t += 10; move(&r, 200, 100 + 40 * i); }
    CHECK_INT(count(&r, INPUT_INTENT_PREV), 8);
}

static void case_landscape_steps_match_portrait(void)
{
    rig_t r;
    rig_init(&r);
    input_absinfo_t abs = { 0, 799, 0, 479 };
    duneos_input_set_abs(&r.st, &abs);
    r.t = 1000;
    press(&r, 400, 400);
    for (int i = 1; i <= 5; i++) { r.t += 10; move(&r, 400, 400 - 40 * i); }
    CHECK_INT(count(&r, INPUT_INTENT_NEXT), 4);     /* the same 48 px per step as portrait */
    lift(&r);

    rig_init(&r);
    duneos_input_set_abs(&r.st, &abs);
    r.t = 1000;
    press(&r, 200, 200);
    for (int i = 1; i <= 5; i++) { r.t += 10; move(&r, 200 - 40 * i, 200); }
    CHECK_INT(count(&r, INPUT_INTENT_ALT_NEXT), 4);

    rig_init(&r);
    duneos_input_set_abs(&r.st, &abs);
    r.t = 1000;
    press(&r, 20, 200);                             /* band 29 px of the short side, not 6 % of 800 */
    for (int i = 1; i <= 8; i++) { r.t += 10; move(&r, 20 + 12 * i, 200); }
    CHECK_INT(count(&r, INPUT_INTENT_BACK), 1);     /* 96 px travel, past 72 */
}

static void case_horizontal_drag(void)
{
    rig_t r;
    rig_init(&r);
    r.t = 1000;
    press(&r, 300, 400);
    for (int i = 1; i <= 6; i++) { r.t += 10; move(&r, 300 - 24 * i, 400); }
    CHECK_INT(count(&r, INPUT_INTENT_ALT_NEXT), 3);
    CHECK_INT(count(&r, INPUT_INTENT_ALT_PREV), 0);

    rig_init(&r);
    r.t = 1000;
    press(&r, 100, 400);
    for (int i = 1; i <= 4; i++) { r.t += 10; move(&r, 100 + 24 * i, 400); }
    CHECK_INT(count(&r, INPUT_INTENT_ALT_PREV), 2);
}

static void case_batch_cap(void)
{
    rig_t r;
    rig_init(&r);
    r.topo.batch_max = 2;
    r.t = 1000;
    press(&r, 200, 790);
    move(&r, 200, 100);                  /* 690 px: 8 steps in one frame */
    CHECK_INT(count(&r, INPUT_INTENT_NEXT), 2);
    move(&r, 200, 99);
    CHECK_INT(count(&r, INPUT_INTENT_NEXT), 2);   /* the surplus is gone, not carried */
}

static void case_edge_swipe(void)
{
    rig_t r;
    rig_init(&r);
    r.t = 1000;
    press(&r, 10, 400);
    for (int i = 1; i <= 8; i++) { r.t += 10; move(&r, 10 + 20 * i, 400); }
    CHECK_INT(count(&r, INPUT_INTENT_BACK), 1);
    CHECK_INT(count(&r, INPUT_INTENT_ALT_PREV), 0);
    CHECK_INT(count(&r, INPUT_INTENT_ALT_NEXT), 0);
    lift(&r);
    CHECK_INT(r.n_intents, 1);

    rig_init(&r);
    r.t = 1000;
    press(&r, 10, 400);
    move(&r, 60, 400);                   /* 50 px: short of 72 */
    lift(&r);
    CHECK_INT(r.n_intents, 0);

    rig_init(&r);
    r.t = 1000;
    press(&r, 10, 400);
    lift(&r);
    CHECK_INT(r.n_intents, 1);
    CHECK_INT(r.intents[0].kind, INPUT_INTENT_VALIDATE);

    /* from the band edge exclusive: x = 29 is not an edge start */
    rig_init(&r);
    r.t = 1000;
    press(&r, 29, 400);
    move(&r, 120, 400);
    CHECK_INT(count(&r, INPUT_INTENT_BACK), 0);
    CHECK_INT(count(&r, INPUT_INTENT_ALT_PREV), 1);
}

static void case_opt_out(void)
{
    rig_t r;
    rig_init(&r);
    r.st.touch_gestures_off = true;
    r.t = 1000;
    press(&r, 200, 300);
    lift(&r);
    press(&r, 200, 300);
    r.t = 2000;
    lift(&r);
    press(&r, 200, 700);
    move(&r, 200, 300);
    move(&r, 300, 300);
    lift(&r);
    CHECK_INT(r.n_intents, 0);
    CHECK_INT(r.n_samples, 8);

    r.t = 3000;
    press(&r, 5, 400);
    for (int i = 1; i <= 5; i++) { r.t += 10; move(&r, 5 + 20 * i, 400); }
    CHECK_INT(r.n_intents, 1);
    CHECK_INT(r.intents[0].kind, INPUT_INTENT_BACK);
}

static void case_labels(void)
{
    input_topology_t t;
    memset(&t, 0, sizeof(t));
    t.version = INPUT_TOPOLOGY_VERSION;
    t.flags   = INPUT_TOPO_TOUCH;
    CHECK_STR(duneos_input_intent_label(&t, INPUT_INTENT_VALIDATE), "Tap");
    CHECK_STR(duneos_input_intent_label(&t, INPUT_INTENT_MENU), "Hold");
    CHECK_STR(duneos_input_intent_label(&t, INPUT_INTENT_BACK), "Edge");
    CHECK_STR(duneos_input_intent_label(&t, INPUT_INTENT_PREV), "Swipe");
    CHECK_STR(duneos_input_intent_label(&t, INPUT_INTENT_NEXT), "Swipe");
    CHECK_STR(duneos_input_intent_label(&t, INPUT_INTENT_ALT_PREV), "Swipe");
    CHECK_STR(duneos_input_intent_label(&t, INPUT_INTENT_ALT_NEXT), "Swipe");
    CHECK(duneos_input_intent_label(&t, INPUT_INTENT_TEXT) == NULL);
    CHECK(duneos_input_intent_label(&t, INPUT_INTENT_ERASE) == NULL);
    t.flags = 0;
    CHECK(duneos_input_intent_label(&t, INPUT_INTENT_VALIDATE) == NULL);
}

static void case_other_topologies_ignore_touch(void)
{
    input_topology_t kb, te;
    memset(&kb, 0, sizeof(kb));
    kb.version = INPUT_TOPOLOGY_VERSION;
    kb.flags   = INPUT_TOPO_KEYBOARD;
    kb.batch_max = INPUT_INTENT_BATCH_MAX;

    memset(&te, 0, sizeof(te));
    te.version = INPUT_TOPOLOGY_VERSION;
    te.batch_max = INPUT_INTENT_BATCH_MAX;
    te.n_axes = 1;
    te.axes[0].code = REL_WHEEL;
    te.axes[0].intent_neg = INPUT_INTENT_PREV;
    te.axes[0].intent_pos = INPUT_INTENT_NEXT;
    te.axes[0].counts_per_step = 1;
    te.n_keys = 1;
    te.keys[0].code = KEY_ENTER;
    te.keys[0].intent = INPUT_INTENT_VALIDATE;

    const input_topology_t *topos[2] = { &kb, &te };
    for (int k = 0; k < 2; k++) {
        duneos_input_state_t st;
        memset(&st, 0, sizeof(st));
        const input_event_t evs[] = {
            { 100, INPUT_EV_KEY, BTN_TOUCH, INPUT_VAL_PRESS },
            { 100, INPUT_EV_ABS, ABS_X, 40 },
            { 100, INPUT_EV_ABS, ABS_Y, 50 },
            { 100, INPUT_EV_SYN, SYN_REPORT, 0 },
            { 700, INPUT_EV_ABS, ABS_X, 400 },
            { 700, INPUT_EV_SYN, SYN_REPORT, 0 },
            { 710, INPUT_EV_KEY, BTN_TOUCH, INPUT_VAL_RELEASE },
            { 710, INPUT_EV_SYN, SYN_REPORT, 0 },
        };
        int total = 0;
        for (unsigned i = 0; i < sizeof(evs) / sizeof(evs[0]); i++) {
            duneos_intent_t out[INPUT_INTENT_BATCH_MAX];
            total += duneos_input_translate(topos[k], &st, &evs[i], out, INPUT_INTENT_BATCH_MAX);
        }
        CHECK_INT(total, 0);
    }
}

static void case_alt_latch_never_toggles_on_touch(void)
{
    rig_t r;
    rig_init(&r);
    r.t = 1000;
    press(&r, 200, 300);
    r.t = 1050;
    lift(&r);
    r.t = 1100;
    press(&r, 200, 300);
    r.t = 1150;
    lift(&r);
    CHECK_INT(count(&r, INPUT_INTENT_VALIDATE), 2);
    CHECK(!r.st.alt_latched);
}

static void case_no_range_means_samples_only(void)
{
    rig_t r;
    rig_init(&r);
    memset(&r.st, 0, sizeof(r.st));
    r.t = 1000;
    press(&r, 200, 300);
    lift(&r);
    CHECK_INT(r.n_intents, 0);
    CHECK_INT(r.n_samples, 2);
}

int main(void)
{
    case_samples();
    case_press_while_open_cancels();
    case_tap_and_hold();
    case_axis_lock();
    case_vertical_drag();
    case_horizontal_drag();
    case_landscape_steps_match_portrait();
    case_batch_cap();
    case_edge_swipe();
    case_opt_out();
    case_labels();
    case_other_topologies_ignore_touch();
    case_alt_latch_never_toggles_on_touch();
    case_no_range_means_samples_only();
    return t_report("test_input_touch");
}
