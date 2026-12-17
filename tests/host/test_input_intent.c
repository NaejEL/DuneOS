/*
 * sdk/input/libinput.c — the translation core. Pure: no fd, no allocation, no
 * FreeRTOS, no ESP-IDF, so it runs here exactly as it runs on target.
 *
 * Every map is constructed in the test body (LEG-38): nothing here reads a
 * generated board_config.h, so the suite behaves identically on a clean
 * checkout and on a machine where bspgen has run.
 */

#include <string.h>

#include "duneos/input.h"
#include "tassert.h"

/* ----- map builders ------------------------------------------------------ */

static input_topology_t keyboard_map(void)
{
    input_topology_t t;
    memset(&t, 0, sizeof(t));
    t.version   = INPUT_TOPOLOGY_VERSION;
    t.flags     = INPUT_TOPO_KEYBOARD;
    t.batch_max = INPUT_INTENT_BATCH_MAX;
    return t;
}

static input_topology_t rotary_map(uint16_t counts_per_step)
{
    input_topology_t t;
    memset(&t, 0, sizeof(t));
    t.version   = INPUT_TOPOLOGY_VERSION;
    t.batch_max = INPUT_INTENT_BATCH_MAX;
    t.n_axes    = 1;
    t.axes[0].code            = REL_WHEEL;
    t.axes[0].intent_neg      = INPUT_INTENT_PREV;
    t.axes[0].intent_pos      = INPUT_INTENT_NEXT;
    t.axes[0].counts_per_step = counts_per_step;
    return t;
}

static input_topology_t alt_axis_map(void)
{
    input_topology_t t = rotary_map(1);
    t.axes[0].intent_neg = INPUT_INTENT_ALT_PREV;
    t.axes[0].intent_pos = INPUT_INTENT_ALT_NEXT;
    return t;
}

/* A rotary board with a VALIDATE button — the T-Embed shape. The double-click
 * ALT latch needs both an axis to act on and a VALIDATE key to count. */
static input_topology_t rotary_with_validate(void)
{
    input_topology_t t = rotary_map(1);
    t.n_keys            = 1;
    t.keys[0].code      = KEY_ENTER;
    t.keys[0].intent    = INPUT_INTENT_VALIDATE;
    t.keys[0].intent_long = INPUT_INTENT_NONE;
    t.keys[0].long_ms   = 0;
    return t;
}

/* One button, with or without a long-press intent. */
static input_topology_t button_map(uint8_t shrt, uint8_t lng, uint16_t long_ms)
{
    input_topology_t t;
    memset(&t, 0, sizeof(t));
    t.version   = INPUT_TOPOLOGY_VERSION;
    t.batch_max = INPUT_INTENT_BATCH_MAX;
    t.n_keys    = 1;
    t.keys[0].code        = KEY_ENTER;
    t.keys[0].intent      = shrt;
    t.keys[0].intent_long = lng;
    t.keys[0].long_ms     = long_ms;
    return t;
}

/* ----- event builders ---------------------------------------------------- */

static input_event_t key_ev(uint16_t code, int32_t value, uint32_t t_ms)
{
    input_event_t e = { t_ms, INPUT_EV_KEY, code, value };
    return e;
}

static input_event_t rel_ev(int32_t delta)
{
    input_event_t e = { 0, INPUT_EV_REL, REL_WHEEL, delta };
    return e;
}

/* ----- harness ----------------------------------------------------------- */

typedef struct {
    input_topology_t     topo;
    duneos_input_state_t st;
    duneos_intent_t      out[INPUT_INTENT_BATCH_MAX];
    int                  n;
} fixture_t;

static void fx_init(fixture_t *f, input_topology_t topo)
{
    memset(f, 0, sizeof(*f));
    f->topo = topo;
}

static int feed(fixture_t *f, input_event_t ev, int max_out)
{
    memset(f->out, 0, sizeof(f->out));
    f->n = duneos_input_translate(&f->topo, &f->st, &ev, f->out, max_out);
    return f->n;
}

/* The single-intent case, which is most of them. */
static uint8_t one(fixture_t *f, input_event_t ev)
{
    int n = feed(f, ev, INPUT_INTENT_BATCH_MAX);
    CHECK_INT(n, 1);
    return n == 1 ? f->out[0].kind : INPUT_INTENT_NONE;
}

/* ----- criterion 1: keyboard, rotary, release, unmapped ------------------ */

static void test_keyboard_maps_the_vocabulary(void)
{
    fixture_t f;
    fx_init(&f, keyboard_map());

    CHECK_INT(one(&f, key_ev(KEY_UP,        INPUT_VAL_PRESS, 0)), INPUT_INTENT_PREV);
    CHECK_INT(one(&f, key_ev(KEY_DOWN,      INPUT_VAL_PRESS, 0)), INPUT_INTENT_NEXT);
    CHECK_INT(one(&f, key_ev(KEY_ENTER,     INPUT_VAL_PRESS, 0)), INPUT_INTENT_VALIDATE);
    CHECK_INT(one(&f, key_ev(KEY_ESC,       INPUT_VAL_PRESS, 0)), INPUT_INTENT_BACK);
    CHECK_INT(one(&f, key_ev(KEY_BACKSPACE, INPUT_VAL_PRESS, 0)), INPUT_INTENT_ERASE);
    CHECK_INT(one(&f, key_ev(KEY_LEFT,      INPUT_VAL_PRESS, 0)), INPUT_INTENT_ALT_PREV);
    CHECK_INT(one(&f, key_ev(KEY_RIGHT,     INPUT_VAL_PRESS, 0)), INPUT_INTENT_ALT_NEXT);
}

static void test_printable_keys_carry_their_character(void)
{
    fixture_t f;
    fx_init(&f, keyboard_map());

    CHECK_INT(one(&f, key_ev('k', INPUT_VAL_PRESS, 0)), INPUT_INTENT_TEXT);
    CHECK_INT(f.out[0].ch, 'k');

    CHECK_INT(one(&f, key_ev(' ', INPUT_VAL_PRESS, 0)), INPUT_INTENT_TEXT);
    CHECK_INT(f.out[0].ch, ' ');

    CHECK_INT(one(&f, key_ev('~', INPUT_VAL_PRESS, 0)), INPUT_INTENT_TEXT);
    CHECK_INT(f.out[0].ch, '~');
}

static void test_rotary_maps_to_prev_and_next(void)
{
    fixture_t f;
    fx_init(&f, rotary_map(1));

    CHECK_INT(one(&f, rel_ev(+1)), INPUT_INTENT_NEXT);
    CHECK_INT(one(&f, rel_ev(-1)), INPUT_INTENT_PREV);
}

static void test_release_yields_nothing(void)
{
    fixture_t f;
    fx_init(&f, keyboard_map());
    CHECK_INT(feed(&f, key_ev(KEY_UP, INPUT_VAL_RELEASE, 0), INPUT_INTENT_BATCH_MAX), 0);
    CHECK_INT(feed(&f, key_ev('k',    INPUT_VAL_RELEASE, 0), INPUT_INTENT_BATCH_MAX), 0);
}

static void test_repeat_yields_an_intent(void)
{
    fixture_t f;
    fx_init(&f, keyboard_map());
    CHECK_INT(one(&f, key_ev(KEY_DOWN, INPUT_VAL_REPEAT, 0)), INPUT_INTENT_NEXT);
}

static void test_unmapped_yields_nothing(void)
{
    fixture_t f;

    /* KEY_TAB and KEY_DELETE have no intent by design — they stay reachable
     * only through the unchanged raw path. */
    fx_init(&f, keyboard_map());
    CHECK_INT(feed(&f, key_ev(KEY_TAB,    INPUT_VAL_PRESS, 0), INPUT_INTENT_BATCH_MAX), 0);
    CHECK_INT(feed(&f, key_ev(KEY_DELETE, INPUT_VAL_PRESS, 0), INPUT_INTENT_BATCH_MAX), 0);
    CHECK_INT(feed(&f, key_ev(KEY_FN,     INPUT_VAL_PRESS, 0), INPUT_INTENT_BATCH_MAX), 0);

    /* A board with no keyboard does not get the keyboard mapping for free. */
    fx_init(&f, rotary_map(1));
    CHECK_INT(feed(&f, key_ev(KEY_UP, INPUT_VAL_PRESS, 0), INPUT_INTENT_BATCH_MAX), 0);
    CHECK_INT(feed(&f, key_ev('k',    INPUT_VAL_PRESS, 0), INPUT_INTENT_BATCH_MAX), 0);

    /* An axis the board does not declare. */
    fx_init(&f, keyboard_map());
    CHECK_INT(feed(&f, rel_ev(+1), INPUT_INTENT_BATCH_MAX), 0);
}

static void test_the_empty_map_translates_nothing(void)
{
    /* A board declaring no input source, and a kernel answering ENOTTY, both
     * land here. It must be quiet, not undefined. */
    fixture_t f;
    input_topology_t empty;
    memset(&empty, 0, sizeof(empty));
    fx_init(&f, empty);

    CHECK_INT(feed(&f, key_ev(KEY_UP, INPUT_VAL_PRESS, 0), INPUT_INTENT_BATCH_MAX), 0);
    CHECK_INT(feed(&f, rel_ev(+1),                         INPUT_INTENT_BATCH_MAX), 0);
    CHECK(!duneos_input_has_keyboard(&empty));
}

static void test_reserved_abs_events_are_ignored(void)
{
    fixture_t f;
    fx_init(&f, keyboard_map());
    input_event_t abs = { 0, INPUT_EV_ABS, ABS_X, 100 };
    CHECK_INT(feed(&f, abs, INPUT_INTENT_BATCH_MAX), 0);
}

/* ----- criterion 2: the relative-motion accumulator --------------------- */

static void test_counts_below_the_step_emit_nothing(void)
{
    const int32_t N = 4;
    fixture_t f;
    fx_init(&f, rotary_map((uint16_t)N));

    for (int32_t i = 0; i < N - 1; i++)
        CHECK_INT(feed(&f, rel_ev(+1), INPUT_INTENT_BATCH_MAX), 0);

    CHECK_INT(one(&f, rel_ev(+1)), INPUT_INTENT_NEXT);
}

static void test_a_whole_step_in_one_event_emits_once(void)
{
    fixture_t f;
    fx_init(&f, rotary_map(4));
    CHECK_INT(one(&f, rel_ev(+4)), INPUT_INTENT_NEXT);
    CHECK_INT(one(&f, rel_ev(-4)), INPUT_INTENT_PREV);
}

static void test_a_batch_above_the_clamp_is_clamped(void)
{
    fixture_t f;
    fx_init(&f, rotary_map(1));

    /* A fast spin: far more counts than the clamp allows intents. */
    int n = feed(&f, rel_ev(+1000), INPUT_INTENT_BATCH_MAX);
    CHECK_INT(n, INPUT_INTENT_BATCH_MAX);
    for (int i = 0; i < n; i++)
        CHECK_INT(f.out[i].kind, INPUT_INTENT_NEXT);

    /* The overflow is dropped, not banked: the next single count is one step,
     * not a replay of the spin. */
    CHECK_INT(one(&f, rel_ev(+1)), INPUT_INTENT_NEXT);
}

static void test_max_out_bounds_the_batch_too(void)
{
    fixture_t f;
    fx_init(&f, rotary_map(1));
    CHECK_INT(feed(&f, rel_ev(+5), 2), 2);
}

static void test_the_topology_clamp_bounds_the_batch(void)
{
    fixture_t f;
    input_topology_t t = rotary_map(1);
    t.batch_max = 3;
    fx_init(&f, t);
    CHECK_INT(feed(&f, rel_ev(+50), INPUT_INTENT_BATCH_MAX), 3);
}

static void test_a_reversal_does_not_leak_a_stale_partial_count(void)
{
    const int32_t N = 4;
    fixture_t f;
    fx_init(&f, rotary_map((uint16_t)N));

    /* Three counts one way — no step yet — then one the other way. The three
     * must not combine into an immediate step backwards. */
    for (int32_t i = 0; i < N - 1; i++) feed(&f, rel_ev(+1), INPUT_INTENT_BATCH_MAX);
    CHECK_INT(feed(&f, rel_ev(-1), INPUT_INTENT_BATCH_MAX), 0);

    /* And the new direction needs its own full N counts. */
    for (int32_t i = 0; i < N - 2; i++)
        CHECK_INT(feed(&f, rel_ev(-1), INPUT_INTENT_BATCH_MAX), 0);
    CHECK_INT(one(&f, rel_ev(-1)), INPUT_INTENT_PREV);
}

static void test_counts_per_step_zero_behaves_as_one(void)
{
    fixture_t f;
    fx_init(&f, rotary_map(0));
    CHECK_INT(one(&f, rel_ev(+1)), INPUT_INTENT_NEXT);
}

/* ----- criterion 3: the second axis ------------------------------------- */

static void test_a_declared_alt_axis_produces_alt_intents(void)
{
    fixture_t f;
    fx_init(&f, alt_axis_map());
    CHECK_INT(one(&f, rel_ev(+1)), INPUT_INTENT_ALT_NEXT);
    CHECK_INT(one(&f, rel_ev(-1)), INPUT_INTENT_ALT_PREV);
}

static void test_a_board_with_no_alt_source_never_produces_alt(void)
{
    fixture_t f;
    int32_t deltas[] = { +1, -1, +7, -7, +1000 };

    /* A primary-axis rotary and two buttons: the T-Embed's shape. No input it
     * can produce may surface as a second-axis intent, or an app would zoom
     * where the user asked to navigate. */
    input_topology_t t = rotary_map(1);
    t.n_keys = 2;
    t.keys[0].code = KEY_ENTER; t.keys[0].intent = INPUT_INTENT_VALIDATE;
    t.keys[1].code = KEY_ESC;   t.keys[1].intent = INPUT_INTENT_BACK;
    fx_init(&f, t);

    for (size_t i = 0; i < sizeof(deltas) / sizeof(deltas[0]); i++) {
        int n = feed(&f, rel_ev(deltas[i]), INPUT_INTENT_BATCH_MAX);
        for (int j = 0; j < n; j++) {
            CHECK(f.out[j].kind != INPUT_INTENT_ALT_PREV);
            CHECK(f.out[j].kind != INPUT_INTENT_ALT_NEXT);
        }
    }
    for (int v = INPUT_VAL_RELEASE; v <= INPUT_VAL_REPEAT; v++) {
        uint16_t codes[] = { KEY_ENTER, KEY_ESC, KEY_UP, KEY_LEFT, 'a' };
        for (size_t i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
            int n = feed(&f, key_ev(codes[i], v, 0), INPUT_INTENT_BATCH_MAX);
            for (int j = 0; j < n; j++) {
                CHECK(f.out[j].kind != INPUT_INTENT_ALT_PREV);
                CHECK(f.out[j].kind != INPUT_INTENT_ALT_NEXT);
            }
        }
    }
}

/* ----- criterion 4: long press ------------------------------------------ */

#define LONG_MS 500

static void test_a_short_press_yields_the_short_intent(void)
{
    fixture_t f;
    fx_init(&f, button_map(INPUT_INTENT_VALIDATE, INPUT_INTENT_BACK, LONG_MS));

    /* Nothing on press: the duration is not known yet. */
    CHECK_INT(feed(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 1000), INPUT_INTENT_BATCH_MAX), 0);
    CHECK_INT(one(&f, key_ev(KEY_ENTER, INPUT_VAL_RELEASE, 1000 + LONG_MS - 1)),
              INPUT_INTENT_VALIDATE);
}

static void test_a_long_press_yields_the_long_intent(void)
{
    fixture_t f;
    fx_init(&f, button_map(INPUT_INTENT_VALIDATE, INPUT_INTENT_BACK, LONG_MS));

    feed(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 1000), INPUT_INTENT_BATCH_MAX);
    CHECK_INT(one(&f, key_ev(KEY_ENTER, INPUT_VAL_RELEASE, 1000 + LONG_MS)),
              INPUT_INTENT_BACK);
}

static void test_the_threshold_resolves_on_repeat_when_one_arrives(void)
{
    fixture_t f;
    fx_init(&f, button_map(INPUT_INTENT_VALIDATE, INPUT_INTENT_BACK, LONG_MS));

    feed(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 0), INPUT_INTENT_BATCH_MAX);
    CHECK_INT(feed(&f, key_ev(KEY_ENTER, INPUT_VAL_REPEAT, LONG_MS - 1),
                   INPUT_INTENT_BATCH_MAX), 0);
    CHECK_INT(one(&f, key_ev(KEY_ENTER, INPUT_VAL_REPEAT, LONG_MS)),
              INPUT_INTENT_BACK);
}

static void test_a_button_with_no_long_intent_fires_whatever_the_duration(void)
{
    fixture_t f;

    /* On press, immediately — a button that cannot mean two things must not
     * wait for a release to say the one thing it means. */
    fx_init(&f, button_map(INPUT_INTENT_VALIDATE, INPUT_INTENT_NONE, 0));
    CHECK_INT(one(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 0)), INPUT_INTENT_VALIDATE);
    CHECK_INT(feed(&f, key_ev(KEY_ENTER, INPUT_VAL_RELEASE, 100000),
                   INPUT_INTENT_BATCH_MAX), 0);

    /* Held for an hour: still exactly the short intent, still exactly once. */
    fx_init(&f, button_map(INPUT_INTENT_VALIDATE, INPUT_INTENT_NONE, 0));
    CHECK_INT(one(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 0)), INPUT_INTENT_VALIDATE);
    CHECK_INT(feed(&f, key_ev(KEY_ENTER, INPUT_VAL_RELEASE, 3600000),
                   INPUT_INTENT_BATCH_MAX), 0);
}

static const uint32_t k_durations[] = {
    0, 1, LONG_MS - 1, LONG_MS, LONG_MS + 1, 100000
};
#define N_DURATIONS (sizeof(k_durations) / sizeof(k_durations[0]))

/* A press and its release are one intent at every duration, for a button that
 * declares a long intent and for one that does not. A double-fire here would
 * launch an app twice from one click. */
static void test_a_press_and_its_release_are_one_intent(void)
{
    for (size_t d = 0; d < N_DURATIONS; d++) {
        for (int lng = 0; lng < 2; lng++) {
            fixture_t f;
            fx_init(&f, button_map(INPUT_INTENT_VALIDATE,
                                   lng ? INPUT_INTENT_BACK : INPUT_INTENT_NONE,
                                   lng ? LONG_MS : 0));
            int total = feed(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 0),
                             INPUT_INTENT_BATCH_MAX);
            total += feed(&f, key_ev(KEY_ENTER, INPUT_VAL_RELEASE,
                                     k_durations[d]), INPUT_INTENT_BATCH_MAX);
            CHECK_INT(total, 1);
        }
    }
}

/* A REPEAT in the middle must not turn one press of a long-press button into
 * two intents: the threshold fires once, and the release that follows is
 * silent. (A button with no long intent is different on purpose — see
 * test_repeat_on_a_plain_button_is_an_auto_repeat.) */
static void test_a_repeat_does_not_double_fire_a_long_press_button(void)
{
    for (size_t d = 0; d < N_DURATIONS; d++) {
        fixture_t f;
        fx_init(&f, button_map(INPUT_INTENT_VALIDATE, INPUT_INTENT_BACK, LONG_MS));

        int total = feed(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 0),
                         INPUT_INTENT_BATCH_MAX);
        total += feed(&f, key_ev(KEY_ENTER, INPUT_VAL_REPEAT, k_durations[d]),
                      INPUT_INTENT_BATCH_MAX);
        total += feed(&f, key_ev(KEY_ENTER, INPUT_VAL_RELEASE, k_durations[d]),
                      INPUT_INTENT_BATCH_MAX);
        CHECK_INT(total, 1);
    }
}

/* On a button that cannot mean two things, REPEAT is auto-repeat and is meant
 * to yield an intent per event — that is how a held arrow scrolls. The press
 * fires, each repeat fires, the release is silent. */
static void test_repeat_on_a_plain_button_is_an_auto_repeat(void)
{
    fixture_t f;
    fx_init(&f, button_map(INPUT_INTENT_NEXT, INPUT_INTENT_NONE, 0));

    CHECK_INT(one(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 0)), INPUT_INTENT_NEXT);
    for (int i = 0; i < 3; i++)
        CHECK_INT(one(&f, key_ev(KEY_ENTER, INPUT_VAL_REPEAT, (uint32_t)(100 * i))),
                  INPUT_INTENT_NEXT);
    CHECK_INT(feed(&f, key_ev(KEY_ENTER, INPUT_VAL_RELEASE, 500),
                   INPUT_INTENT_BATCH_MAX), 0);
}

static void test_a_release_without_its_press_yields_nothing(void)
{
    /* The app may have opened the device mid-press. */
    fixture_t f;
    fx_init(&f, button_map(INPUT_INTENT_VALIDATE, INPUT_INTENT_BACK, LONG_MS));
    CHECK_INT(feed(&f, key_ev(KEY_ENTER, INPUT_VAL_RELEASE, 9999),
                   INPUT_INTENT_BATCH_MAX), 0);
}

static void test_a_declared_button_overrides_the_keyboard_mapping(void)
{
    /* A board with both a keyboard and a declared button: the declaration wins
     * for that code, and the keyboard still maps everything else. */
    fixture_t f;
    input_topology_t t = button_map(INPUT_INTENT_BACK, INPUT_INTENT_NONE, 0);
    t.flags |= INPUT_TOPO_KEYBOARD;
    fx_init(&f, t);

    CHECK_INT(one(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 0)), INPUT_INTENT_BACK);
    CHECK_INT(one(&f, key_ev(KEY_UP,    INPUT_VAL_PRESS, 0)), INPUT_INTENT_PREV);
    CHECK(duneos_input_has_keyboard(&t));
}

static void test_null_arguments_are_refused_quietly(void)
{
    fixture_t f;
    fx_init(&f, keyboard_map());
    input_event_t ev = key_ev(KEY_UP, INPUT_VAL_PRESS, 0);

    CHECK_INT(duneos_input_translate(0, &f.st, &ev, f.out, 4), 0);
    CHECK_INT(duneos_input_translate(&f.topo, 0, &ev, f.out, 4), 0);
    CHECK_INT(duneos_input_translate(&f.topo, &f.st, 0, f.out, 4), 0);
    CHECK_INT(duneos_input_translate(&f.topo, &f.st, &ev, 0, 4), 0);
    CHECK_INT(duneos_input_translate(&f.topo, &f.st, &ev, f.out, 0), 0);
    CHECK(!duneos_input_has_keyboard(0));
}

/* ----- rotary ALT latch (double-click of VALIDATE) ----------------------- */

static void test_a_double_click_latches_alt_on_the_wheel(void)
{
    fixture_t f;
    fx_init(&f, rotary_with_validate());

    /* At rest the wheel is the primary pair. */
    CHECK_INT(one(&f, rel_ev(+1)), INPUT_INTENT_NEXT);

    /* First click emits VALIDATE; second within the window is swallowed. */
    CHECK_INT(one(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 100)), INPUT_INTENT_VALIDATE);
    CHECK_INT(feed(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 300),
                   INPUT_INTENT_BATCH_MAX), 0);

    /* Now the wheel drives the ALT pair. */
    CHECK_INT(one(&f, rel_ev(+1)), INPUT_INTENT_ALT_NEXT);
    CHECK_INT(one(&f, rel_ev(-1)), INPUT_INTENT_ALT_PREV);
}

static void test_a_second_double_click_releases_the_latch(void)
{
    fixture_t f;
    fx_init(&f, rotary_with_validate());

    CHECK_INT(one(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 100)), INPUT_INTENT_VALIDATE);
    CHECK_INT(feed(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 300),
                   INPUT_INTENT_BATCH_MAX), 0);
    CHECK_INT(one(&f, rel_ev(+1)), INPUT_INTENT_ALT_NEXT);   /* latched */

    /* A second double-click, its gap measured from a fresh first press — the
     * toggle reset validate_last_ms, so t=300's press was NOT a usable anchor. */
    CHECK_INT(one(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 1000)), INPUT_INTENT_VALIDATE);
    CHECK_INT(feed(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 1200),
                   INPUT_INTENT_BATCH_MAX), 0);
    CHECK_INT(one(&f, rel_ev(+1)), INPUT_INTENT_NEXT);       /* back to primary */
}

static void test_a_single_click_does_not_latch(void)
{
    fixture_t f;
    fx_init(&f, rotary_with_validate());

    CHECK_INT(one(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 100)), INPUT_INTENT_VALIDATE);
    CHECK_INT(one(&f, rel_ev(+1)), INPUT_INTENT_NEXT);       /* still primary */
}

static void test_two_clicks_too_far_apart_do_not_latch(void)
{
    fixture_t f;
    fx_init(&f, rotary_with_validate());

    /* 500 ms apart, over the 400 ms window: two real VALIDATEs, no toggle. */
    CHECK_INT(one(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 100)), INPUT_INTENT_VALIDATE);
    CHECK_INT(one(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 600)), INPUT_INTENT_VALIDATE);
    CHECK_INT(one(&f, rel_ev(+1)), INPUT_INTENT_NEXT);
}

static void test_a_validate_auto_repeat_does_not_latch(void)
{
    fixture_t f;
    fx_init(&f, rotary_with_validate());

    /* A held VALIDATE: the PRESS, then a REPEAT inside the double-click window.
     * The REPEAT must auto-repeat the intent, not read as a second click —
     * only a PRESS toggles the latch (R1-F2). */
    CHECK_INT(one(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS,  100)), INPUT_INTENT_VALIDATE);
    CHECK_INT(one(&f, key_ev(KEY_ENTER, INPUT_VAL_REPEAT, 300)), INPUT_INTENT_VALIDATE);
    CHECK_INT(one(&f, rel_ev(+1)), INPUT_INTENT_NEXT);   /* still primary, not latched */
}

static void test_a_keyboard_board_never_latches_on_double_click(void)
{
    fixture_t f;
    fx_init(&f, keyboard_map());   /* n_axes == 0 */

    /* Both presses are plain VALIDATEs; the second is not swallowed, because a
     * keyboard board reaches ALT through its arrows and has no axis to latch. */
    CHECK_INT(one(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 100)), INPUT_INTENT_VALIDATE);
    CHECK_INT(one(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 200)), INPUT_INTENT_VALIDATE);
}

/* ----- INPUT-02: the T-Embed shape, knob press long-capable -------------- */

#define TEMBED_LONG_MS 600

/* Rotary, knob press = VALIDATE with intent_long MENU, side key = BACK: the
 * tracked T-Embed board.yaml, built here rather than read from a generated
 * header. */
static input_topology_t tembed_map(void)
{
    input_topology_t t = rotary_map(1);
    t.n_keys = 2;
    t.keys[0].code        = KEY_ENTER;
    t.keys[0].intent      = INPUT_INTENT_VALIDATE;
    t.keys[0].intent_long = INPUT_INTENT_MENU;
    t.keys[0].long_ms     = TEMBED_LONG_MS;
    t.keys[1].code        = KEY_ESC;
    t.keys[1].intent      = INPUT_INTENT_BACK;
    return t;
}

/* One press/release of the knob; returns how many intents it yielded in total
 * and leaves the last one in *kind. */
static int click(fixture_t *f, uint32_t press_ms, uint32_t release_ms, uint8_t *kind)
{
    *kind = INPUT_INTENT_NONE;
    int n = feed(f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, press_ms), INPUT_INTENT_BATCH_MAX);
    if (n > 0) *kind = f->out[n - 1].kind;
    int m = feed(f, key_ev(KEY_ENTER, INPUT_VAL_RELEASE, release_ms), INPUT_INTENT_BATCH_MAX);
    if (m > 0) *kind = f->out[m - 1].kind;
    return n + m;
}

static void test_tembed_short_press_validates_on_release(void)
{
    fixture_t f;
    fx_init(&f, tembed_map());

    CHECK_INT(feed(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 1000), INPUT_INTENT_BATCH_MAX), 0);
    CHECK_INT(one(&f, key_ev(KEY_ENTER, INPUT_VAL_RELEASE, 1100)), INPUT_INTENT_VALIDATE);
}

static void test_tembed_long_press_is_menu_and_not_validate(void)
{
    fixture_t f;
    fx_init(&f, tembed_map());

    CHECK_INT(feed(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 1000), INPUT_INTENT_BATCH_MAX), 0);
    CHECK_INT(one(&f, key_ev(KEY_ENTER, INPUT_VAL_RELEASE, 1700)), INPUT_INTENT_MENU);
}

static void test_tembed_double_click_still_latches_alt(void)
{
    fixture_t f;
    uint8_t kind;
    fx_init(&f, tembed_map());

    /* Two 50 ms clicks, presses 300 ms apart. */
    CHECK_INT(click(&f, 1000, 1050, &kind), 1);
    CHECK_INT(kind, INPUT_INTENT_VALIDATE);
    CHECK_INT(click(&f, 1300, 1350, &kind), 0);
    CHECK_INT(one(&f, rel_ev(+1)), INPUT_INTENT_ALT_NEXT);
    CHECK_INT(one(&f, rel_ev(-1)), INPUT_INTENT_ALT_PREV);

    /* And a second double-click releases it. */
    CHECK_INT(click(&f, 3000, 3050, &kind), 1);
    CHECK_INT(kind, INPUT_INTENT_VALIDATE);
    CHECK_INT(click(&f, 3300, 3350, &kind), 0);
    CHECK_INT(one(&f, rel_ev(+1)), INPUT_INTENT_NEXT);
    CHECK_INT(one(&f, rel_ev(-1)), INPUT_INTENT_PREV);
}

static void test_tembed_hold_then_click_does_not_latch(void)
{
    fixture_t f;
    uint8_t kind;
    fx_init(&f, tembed_map());

    /* A long press, then a short click 100 ms after its release. */
    CHECK_INT(click(&f, 1000, 1000 + TEMBED_LONG_MS, &kind), 1);
    CHECK_INT(kind, INPUT_INTENT_MENU);
    CHECK_INT(click(&f, 1700, 1750, &kind), 1);
    CHECK_INT(kind, INPUT_INTENT_VALIDATE);
    CHECK_INT(one(&f, rel_ev(+1)), INPUT_INTENT_NEXT);

    /* A click, then a hold starting inside the window: the hold is MENU and
     * not the second half of a double-click. */
    fx_init(&f, tembed_map());
    CHECK_INT(click(&f, 1000, 1050, &kind), 1);
    CHECK_INT(kind, INPUT_INTENT_VALIDATE);
    CHECK_INT(click(&f, 1200, 1200 + TEMBED_LONG_MS, &kind), 1);
    CHECK_INT(kind, INPUT_INTENT_MENU);
    CHECK_INT(one(&f, rel_ev(+1)), INPUT_INTENT_NEXT);

    /* ...nor does it anchor one: a click right after it is a plain VALIDATE. */
    CHECK_INT(click(&f, 1900, 1950, &kind), 1);
    CHECK_INT(kind, INPUT_INTENT_VALIDATE);
    CHECK_INT(one(&f, rel_ev(+1)), INPUT_INTENT_NEXT);
}

/* With TEMBED_LONG_MS above the 400 ms window, the click before a hold is
 * always out of reach of the click after it. A long_ms below the window is the
 * only shape where a hold that failed to clear the anchor would let
 * click, hold, click flip the latch. */
static void test_short_long_hold_clears_the_double_click_anchor(void)
{
    fixture_t f;
    uint8_t kind;
    input_topology_t t = tembed_map();
    t.keys[0].long_ms = 150;

    /* Hold resolved on release. Third press is 300 ms after the first. */
    fx_init(&f, t);
    CHECK_INT(click(&f, 1000, 1050, &kind), 1);
    CHECK_INT(kind, INPUT_INTENT_VALIDATE);
    CHECK_INT(click(&f, 1100, 1260, &kind), 1);
    CHECK_INT(kind, INPUT_INTENT_MENU);
    CHECK_INT(click(&f, 1300, 1350, &kind), 1);
    CHECK_INT(kind, INPUT_INTENT_VALIDATE);
    CHECK_INT(one(&f, rel_ev(+1)), INPUT_INTENT_NEXT);

    /* Hold resolved on REPEAT. Third press is 350 ms after the first. */
    fx_init(&f, t);
    CHECK_INT(click(&f, 1000, 1050, &kind), 1);
    CHECK_INT(kind, INPUT_INTENT_VALIDATE);
    CHECK_INT(feed(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 1100), INPUT_INTENT_BATCH_MAX), 0);
    CHECK_INT(one(&f, key_ev(KEY_ENTER, INPUT_VAL_REPEAT, 1260)), INPUT_INTENT_MENU);
    CHECK_INT(feed(&f, key_ev(KEY_ENTER, INPUT_VAL_RELEASE, 1300), INPUT_INTENT_BATCH_MAX), 0);
    CHECK_INT(click(&f, 1350, 1400, &kind), 1);
    CHECK_INT(kind, INPUT_INTENT_VALIDATE);
    CHECK_INT(one(&f, rel_ev(+1)), INPUT_INTENT_NEXT);
}

/* ----- INPUT-03c: the app opt-out from the latch ------------------------ */

static void test_tembed_latch_opt_out_emits_every_click(void)
{
    fixture_t f;
    uint8_t kind;
    fx_init(&f, tembed_map());
    f.st.alt_latch_off = true;

    /* Two short clicks, presses 100 ms apart: both are VALIDATE. */
    CHECK_INT(click(&f, 1000, 1030, &kind), 1);
    CHECK_INT(kind, INPUT_INTENT_VALIDATE);
    CHECK_INT(click(&f, 1100, 1130, &kind), 1);
    CHECK_INT(kind, INPUT_INTENT_VALIDATE);
    CHECK(!f.st.alt_latched);

    /* And the wheel stays on its primary pair. */
    CHECK_INT(one(&f, rel_ev(+1)), INPUT_INTENT_NEXT);
    CHECK_INT(one(&f, rel_ev(-1)), INPUT_INTENT_PREV);
}

static void test_latch_opt_out_on_a_plain_validate_key(void)
{
    fixture_t f;
    fx_init(&f, rotary_with_validate());
    f.st.alt_latch_off = true;

    CHECK_INT(one(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 1000)), INPUT_INTENT_VALIDATE);
    CHECK_INT(one(&f, key_ev(KEY_ENTER, INPUT_VAL_PRESS, 1100)), INPUT_INTENT_VALIDATE);
    CHECK(!f.st.alt_latched);
    CHECK_INT(one(&f, rel_ev(+1)), INPUT_INTENT_NEXT);
}

static void test_the_opt_out_is_clear_after_zeroing(void)
{
    duneos_input_state_t st;
    memset(&st, 0, sizeof(st));
    CHECK(!st.alt_latch_off);
}

/* ----- INPUT-02: hint labels -------------------------------------------- */

static bool str_is(const char *s, const char *want)
{
    return s && strcmp(s, want) == 0;
}

static void test_keyboard_labels(void)
{
    input_topology_t t = keyboard_map();

    CHECK(str_is(duneos_input_intent_label(&t, INPUT_INTENT_VALIDATE), "Enter"));
    CHECK(str_is(duneos_input_intent_label(&t, INPUT_INTENT_BACK), "Esc"));
    CHECK(duneos_input_intent_label(&t, INPUT_INTENT_MENU) == 0);
    CHECK(duneos_input_intent_label(&t, INPUT_INTENT_TEXT) == 0);
    CHECK(duneos_input_intent_label(&t, INPUT_INTENT_NONE) == 0);
}

static void test_tembed_labels(void)
{
    input_topology_t t = tembed_map();
    const uint8_t named[] = {
        INPUT_INTENT_PREV, INPUT_INTENT_NEXT, INPUT_INTENT_VALIDATE,
        INPUT_INTENT_BACK, INPUT_INTENT_MENU,
    };

    for (size_t i = 0; i < sizeof(named); i++) {
        const char *s = duneos_input_intent_label(&t, named[i]);
        CHECK(s != 0 && s[0] != '\0');
        CHECK(!str_is(s, "Enter"));
        CHECK(!str_is(s, "Esc"));
    }

    const char *v = duneos_input_intent_label(&t, INPUT_INTENT_VALIDATE);
    const char *m = duneos_input_intent_label(&t, INPUT_INTENT_MENU);
    CHECK(v && m && strcmp(v, m) != 0);

    /* The ALT pair is reached only through the latch, which has no single
     * control to name. */
    CHECK(duneos_input_intent_label(&t, INPUT_INTENT_ALT_NEXT) == 0);
}

static void test_empty_topology_has_no_label(void)
{
    input_topology_t empty;
    memset(&empty, 0, sizeof(empty));

    for (int k = INPUT_INTENT_NONE; k <= INPUT_INTENT_MENU; k++) {
        CHECK(duneos_input_intent_label(&empty, (uint8_t)k) == 0);
        CHECK(duneos_input_intent_label(0, (uint8_t)k) == 0);
    }
}

/* ----- SDK-SLIM-01: the maps, exhaustively, against a reference ------------ */

/* The keyboard vocabulary and the label strings as the switch ladders spelled
 * them before they became tables: the reference the shipped code must keep. */
static uint8_t ref_keyboard_intent(uint16_t code)
{
    switch (code) {
    case KEY_UP:        return INPUT_INTENT_PREV;
    case KEY_DOWN:      return INPUT_INTENT_NEXT;
    case KEY_LEFT:      return INPUT_INTENT_ALT_PREV;
    case KEY_RIGHT:     return INPUT_INTENT_ALT_NEXT;
    case KEY_ENTER:     return INPUT_INTENT_VALIDATE;
    case KEY_ESC:       return INPUT_INTENT_BACK;
    case KEY_BACKSPACE: return INPUT_INTENT_ERASE;
    default:
        if (code >= 0x20 && code < 0x7f) return INPUT_INTENT_TEXT;
        return INPUT_INTENT_NONE;
    }
}

static const char *ref_keyboard_label(uint8_t intent)
{
    switch (intent) {
    case INPUT_INTENT_PREV:     return "Up";
    case INPUT_INTENT_NEXT:     return "Down";
    case INPUT_INTENT_ALT_PREV: return "Left";
    case INPUT_INTENT_ALT_NEXT: return "Right";
    case INPUT_INTENT_VALIDATE: return "Enter";
    case INPUT_INTENT_BACK:     return "Esc";
    case INPUT_INTENT_ERASE:    return "Del";
    default:                    return 0;
    }
}

static const char *ref_button_label(uint8_t intent)
{
    switch (intent) {
    case INPUT_INTENT_PREV:     return "Prev";
    case INPUT_INTENT_NEXT:     return "Next";
    case INPUT_INTENT_ALT_PREV: return "Left";
    case INPUT_INTENT_ALT_NEXT: return "Right";
    case INPUT_INTENT_VALIDATE: return "Press";
    case INPUT_INTENT_BACK:     return "Back";
    case INPUT_INTENT_ERASE:    return "Erase";
    default:                    return 0;
    }
}

static void test_every_key_code_against_the_reference(void)
{
    for (uint32_t code = 0; code < 0x200; code++) {
        fixture_t f;
        fx_init(&f, keyboard_map());
        int n = feed(&f, key_ev((uint16_t)code, INPUT_VAL_PRESS, 0), INPUT_INTENT_BATCH_MAX);
        uint8_t want = ref_keyboard_intent((uint16_t)code);
        CHECK_INT(n, want == INPUT_INTENT_NONE ? 0 : 1);
        if (n == 1) {
            CHECK_INT(f.out[0].kind, want);
            CHECK_INT(f.out[0].ch, want == INPUT_INTENT_TEXT ? (char)code : 0);
        }
        fx_init(&f, rotary_map(1));
        CHECK_INT(feed(&f, key_ev((uint16_t)code, INPUT_VAL_PRESS, 0), INPUT_INTENT_BATCH_MAX), 0);
    }
}

static void test_every_label_against_the_reference(void)
{
    for (int k = 0; k <= INPUT_INTENT_MENU + 2; k++) {
        uint8_t in = (uint8_t)k;
        const char *kb = (in == INPUT_INTENT_NONE || in == INPUT_INTENT_TEXT)
                       ? 0 : ref_keyboard_label(in);
        const char *btn = (in == INPUT_INTENT_NONE || in == INPUT_INTENT_TEXT)
                        ? 0 : ref_button_label(in);
        input_topology_t t = keyboard_map();
        const char *got = duneos_input_intent_label(&t, in);
        CHECK(kb ? str_is(got, kb) : got == 0);

        t = button_map(in, INPUT_INTENT_NONE, 0);
        got = duneos_input_intent_label(&t, in);
        CHECK(btn ? str_is(got, btn) : got == 0);

        t = button_map(INPUT_INTENT_NONE, in, 600);
        got = duneos_input_intent_label(&t, in);
        CHECK((in == INPUT_INTENT_NONE || in == INPUT_INTENT_TEXT) ? got == 0 : str_is(got, "Hold"));

        t = rotary_map(1);
        t.axes[0].intent_neg = in;
        got = duneos_input_intent_label(&t, in);
        CHECK((in == INPUT_INTENT_NONE || in == INPUT_INTENT_TEXT) ? got == 0 : str_is(got, "Turn"));

        t = keyboard_map();
        t.n_keys = 1;
        t.keys[0].code = KEY_ENTER;
        t.keys[0].intent = INPUT_INTENT_VALIDATE;
        got = duneos_input_intent_label(&t, in);
        CHECK(in == INPUT_INTENT_VALIDATE ? str_is(got, "Press")
                                          : (kb ? str_is(got, kb) : got == 0));
    }
}

int main(void)
{
    test_every_key_code_against_the_reference();
    test_every_label_against_the_reference();
    test_keyboard_maps_the_vocabulary();
    test_printable_keys_carry_their_character();
    test_rotary_maps_to_prev_and_next();
    test_release_yields_nothing();
    test_repeat_yields_an_intent();
    test_unmapped_yields_nothing();
    test_the_empty_map_translates_nothing();
    test_reserved_abs_events_are_ignored();

    test_counts_below_the_step_emit_nothing();
    test_a_whole_step_in_one_event_emits_once();
    test_a_batch_above_the_clamp_is_clamped();
    test_max_out_bounds_the_batch_too();
    test_the_topology_clamp_bounds_the_batch();
    test_a_reversal_does_not_leak_a_stale_partial_count();
    test_counts_per_step_zero_behaves_as_one();

    test_a_declared_alt_axis_produces_alt_intents();
    test_a_board_with_no_alt_source_never_produces_alt();

    test_a_short_press_yields_the_short_intent();
    test_a_long_press_yields_the_long_intent();
    test_the_threshold_resolves_on_repeat_when_one_arrives();
    test_a_button_with_no_long_intent_fires_whatever_the_duration();
    test_a_press_and_its_release_are_one_intent();
    test_a_repeat_does_not_double_fire_a_long_press_button();
    test_repeat_on_a_plain_button_is_an_auto_repeat();
    test_a_release_without_its_press_yields_nothing();
    test_a_declared_button_overrides_the_keyboard_mapping();
    test_null_arguments_are_refused_quietly();

    test_a_double_click_latches_alt_on_the_wheel();
    test_a_second_double_click_releases_the_latch();
    test_a_single_click_does_not_latch();
    test_two_clicks_too_far_apart_do_not_latch();
    test_a_validate_auto_repeat_does_not_latch();
    test_a_keyboard_board_never_latches_on_double_click();

    test_tembed_short_press_validates_on_release();
    test_tembed_long_press_is_menu_and_not_validate();
    test_tembed_double_click_still_latches_alt();
    test_tembed_hold_then_click_does_not_latch();
    test_short_long_hold_clears_the_double_click_anchor();

    test_tembed_latch_opt_out_emits_every_click();
    test_latch_opt_out_on_a_plain_validate_key();
    test_the_opt_out_is_clear_after_zeroing();

    test_keyboard_labels();
    test_tembed_labels();
    test_empty_topology_has_no_label();

    return t_report("test_input_intent");
}
