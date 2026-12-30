/*
 * libinput — the translation core. Pure by contract: see duneos/input.h.
 *
 * Nothing here opens a file, allocates, or names a FreeRTOS or ESP-IDF symbol,
 * so tests/host compiles it with the host CC. The fd side is libinput_fd.c.
 */

#include "duneos/input.h"

/* The keyboard's own mapping. A board with INPUT_TOPO_KEYBOARD does not
 * enumerate 80 keys in its topology — the vocabulary is fixed, so the map is
 * here, in the one place that consumes it.
 *
 * The primary axis (PREV/NEXT) is the pair a single rotary drives; the second
 * (ALT_*) is what a widget with two axes pans with. Widgets having only one
 * axis accept both pairs, so every arrow navigates them.
 */
static uint8_t keyboard_intent(uint16_t code)
{
    static const struct { uint8_t code, intent; } k_keys[] = {
        { KEY_UP,        INPUT_INTENT_PREV },
        { KEY_DOWN,      INPUT_INTENT_NEXT },
        { KEY_LEFT,      INPUT_INTENT_ALT_PREV },
        { KEY_RIGHT,     INPUT_INTENT_ALT_NEXT },
        { KEY_ENTER,     INPUT_INTENT_VALIDATE },
        { KEY_ESC,       INPUT_INTENT_BACK },
        { KEY_BACKSPACE, INPUT_INTENT_ERASE },
    };
    for (unsigned i = 0; i < sizeof(k_keys) / sizeof(k_keys[0]); i++)
        if (k_keys[i].code == code) return k_keys[i].intent;
    return (code >= 0x20 && code < 0x7f) ? INPUT_INTENT_TEXT : INPUT_INTENT_NONE;
}

/* Two VALIDATE presses closer than this toggle the rotary ALT latch. Generous:
 * a knob press is deliberate, and the cost of a miss is one stray VALIDATE,
 * which waves ignores. Short enough that two unrelated taps do not couple. */
#define INPUT_DOUBLECLICK_MS 400

/* The ALT counterpart of a primary intent, for the rotary latch. Anything that
 * is not PREV/NEXT passes through — the latch only has meaning for the axis. */
_Static_assert(INPUT_INTENT_NEXT == INPUT_INTENT_PREV + 1 &&
               INPUT_INTENT_ALT_PREV == INPUT_INTENT_NEXT + 1 &&
               INPUT_INTENT_ALT_NEXT == INPUT_INTENT_ALT_PREV + 1,
               "alt_of() relies on PREV, NEXT, ALT_PREV, ALT_NEXT being consecutive");

static uint8_t alt_of(uint8_t intent)
{
    return (intent == INPUT_INTENT_PREV || intent == INPUT_INTENT_NEXT)
         ? (uint8_t)(intent + 2) : intent;
}

static const input_key_map_t *find_key(const input_topology_t *topo, uint16_t code)
{
    int n = topo->n_keys;
    if (n > INPUT_MAP_MAX_KEYS) n = INPUT_MAP_MAX_KEYS;
    for (int i = 0; i < n; i++)
        if (topo->keys[i].code == code) return &topo->keys[i];
    return 0;
}

static int axis_index(const input_topology_t *topo, uint16_t code)
{
    int n = topo->n_axes;
    if (n > INPUT_MAP_MAX_AXES) n = INPUT_MAP_MAX_AXES;
    for (int i = 0; i < n; i++)
        if (topo->axes[i].code == code) return i;
    return -1;
}

static int emit(duneos_intent_t *out, int at, uint8_t kind, char ch, int32_t value)
{
    out[at].kind  = kind;
    out[at].ch    = ch;
    out[at].value = value;
    return at + 1;
}

static int clamp_out(const input_topology_t *topo, int max_out)
{
    int cap = topo->batch_max ? topo->batch_max : INPUT_INTENT_BATCH_MAX;
    if (cap > INPUT_INTENT_BATCH_MAX) cap = INPUT_INTENT_BATCH_MAX;
    return (max_out < cap) ? max_out : cap;
}

bool duneos_input_has_keyboard(const input_topology_t *topo)
{
    return topo && (topo->flags & INPUT_TOPO_KEYBOARD) != 0;
}

/* One string pool and byte offsets rather than a pointer table: a table of
 * pointers is relocated data in an ET_REL object, and this file keeps no .data
 * so a captured app can link it. A keyboard names a key; a declared button is
 * named by what it does, since the topology carries no button names. Offset 0
 * (an empty name) is "no label": the pool opens with a NUL. */
#ifdef DUNEOS_HAVE_TOUCH
#define LABEL_POOL_TOUCH "\0Tap\0Swipe\0Edge"
#else
#define LABEL_POOL_TOUCH ""
#endif
#define LABEL_POOL "\0Up\0Down\0Left\0Right\0Enter\0Esc\0Del\0Prev\0Next\0Press\0Back\0Erase\0Hold\0Turn" LABEL_POOL_TOUCH
enum { L_NONE = 0, L_UP = 1, L_DOWN = 4, L_LEFT = 9, L_RIGHT = 14, L_ENTER = 20,
       L_ESC = 26, L_DEL = 30, L_PREV = 34, L_NEXT = 39, L_PRESS = 44,
       L_BACK = 50, L_ERASE = 55, L_HOLD = 61, L_TURN = 66,
       L_TAP = 71, L_SWIPE = 75, L_EDGE = 81 };

static const char *label_of(uint8_t off)
{
    static const char pool[] = LABEL_POOL;
    return off ? pool + off : 0;
}

/* Indexed by intent, PREV..ERASE; TEXT and anything past ERASE have none. */
static const char *label_at(const uint8_t *offs, uint8_t intent)
{
    return (intent >= INPUT_INTENT_PREV && intent <= INPUT_INTENT_ERASE)
         ? label_of(offs[intent - INPUT_INTENT_PREV]) : 0;
}

static const char *keyboard_label(uint8_t intent)
{
    static const uint8_t offs[] = { L_UP, L_DOWN, L_LEFT, L_RIGHT, L_ENTER, L_ESC,
                                    L_NONE, L_DEL };
    return label_at(offs, intent);
}

static const char *button_label(uint8_t intent)
{
    static const uint8_t offs[] = { L_PREV, L_NEXT, L_LEFT, L_RIGHT, L_PRESS, L_BACK,
                                    L_NONE, L_ERASE };
    return label_at(offs, intent);
}

const char *duneos_input_intent_label(const input_topology_t *topo,
                                      uint8_t intent)
{
    if (!topo || intent == INPUT_INTENT_NONE || intent == INPUT_INTENT_TEXT)
        return 0;

    /* Declared keys first, the same precedence translate_key gives them over
     * the keyboard map. */
    int n = topo->n_keys;
    if (n > INPUT_MAP_MAX_KEYS) n = INPUT_MAP_MAX_KEYS;
    for (int i = 0; i < n; i++)
        if (topo->keys[i].intent == intent) return button_label(intent);
    for (int i = 0; i < n; i++)
        if (topo->keys[i].intent_long == intent && topo->keys[i].long_ms > 0)
            return label_of(L_HOLD);

    int na = topo->n_axes;
    if (na > INPUT_MAP_MAX_AXES) na = INPUT_MAP_MAX_AXES;
    for (int i = 0; i < na; i++)
        if (topo->axes[i].intent_neg == intent || topo->axes[i].intent_pos == intent)
            return label_of(L_TURN);

#ifdef DUNEOS_HAVE_TOUCH
    if (topo->flags & INPUT_TOPO_TOUCH) {
        static const uint8_t offs[] = { L_SWIPE, L_SWIPE, L_SWIPE, L_SWIPE, L_TAP, L_EDGE,
                                        L_NONE, L_NONE };
        return intent == INPUT_INTENT_MENU ? label_of(L_HOLD) : label_at(offs, intent);
    }
#endif
    return duneos_input_has_keyboard(topo) ? keyboard_label(intent) : 0;
}

/* Double-click of VALIDATE toggles the rotary ALT latch — but only on a board
 * that has an axis for it to act on. On a keyboard board n_axes is 0, so
 * VALIDATE there is only ever VALIDATE, and the CardPuter is untouched. The
 * first click still emits VALIDATE (harmless in waves); the second is swallowed
 * so the gesture does not also validate twice. `press_ms` is when the click's
 * PRESS happened, whether it resolved on press or on release, so the gap is
 * press-to-press on every kind of key. Returns true when the click is
 * swallowed. */
static bool validate_toggles_latch(const input_topology_t *topo,
                                   duneos_input_state_t *st, uint32_t press_ms)
{
    if (topo->n_axes == 0 || st->alt_latch_off) return false;
    uint32_t gap = press_ms - st->validate_last_ms;
    if (st->validate_last_ms != 0 && gap <= INPUT_DOUBLECLICK_MS) {
        st->alt_latched = !st->alt_latched;
        st->validate_last_ms = 0;   /* a triple-click is one toggle, not two */
        return true;
    }
    st->validate_last_ms = press_ms ? press_ms : 1;  /* 0 means "none" */
    return false;
}

/* A button declaring intent_long resolves on release (or on the first REPEAT
 * past the threshold), so exactly one intent leaves one press. A button with no
 * intent_long never waits: it fires on press, whatever the duration. */
static int translate_held_key(const input_topology_t *topo,
                              const input_key_map_t *km,
                              duneos_input_state_t *st,
                              const input_event_t *ev,
                              duneos_intent_t *out, int max_out)
{
    bool mine = st->held_active && st->held_code == ev->code;

    if (ev->value == INPUT_VAL_PRESS) {
        st->held_active    = true;
        st->held_code      = ev->code;
        st->held_since_ms  = ev->time_ms;
        st->held_long_sent = false;
        return 0;
    }

    if (!mine) return 0;

    uint32_t held_ms = ev->time_ms - st->held_since_ms;

    if (ev->value == INPUT_VAL_REPEAT) {
        if (!st->held_long_sent && held_ms >= km->long_ms) {
            st->held_long_sent = true;
            st->validate_last_ms = 0;
            return (max_out > 0)
                 ? emit(out, 0, km->intent_long, 0, 0) : 0;
        }
        return 0;
    }

    /* RELEASE */
    st->held_active = false;
    if (st->held_long_sent) return 0;
    if (held_ms >= km->long_ms) {
        /* A long press is not a click: it must neither complete a double-click
         * nor anchor one, or hold-then-click would flip the latch. */
        st->validate_last_ms = 0;
        return (max_out > 0) ? emit(out, 0, km->intent_long, 0, 0) : 0;
    }
    if (km->intent == INPUT_INTENT_VALIDATE
            && validate_toggles_latch(topo, st, st->held_since_ms))
        return 0;
    return (max_out > 0) ? emit(out, 0, km->intent, 0, 0) : 0;
}

static int translate_key(const input_topology_t *topo,
                         duneos_input_state_t *st,
                         const input_event_t *ev,
                         duneos_intent_t *out, int max_out)
{
    const input_key_map_t *km = find_key(topo, ev->code);

    if (km && km->intent_long != INPUT_INTENT_NONE && km->long_ms > 0)
        return translate_held_key(topo, km, st, ev, out, max_out);

    if (ev->value == INPUT_VAL_RELEASE) return 0;

    uint8_t kind = km ? km->intent
                      : (duneos_input_has_keyboard(topo)
                             ? keyboard_intent(ev->code)
                             : INPUT_INTENT_NONE);
    if (kind == INPUT_INTENT_NONE || max_out <= 0) return 0;

    /* Only a PRESS can toggle: a held VALIDATE auto-repeats the intent, it does
     * not flip the latch. */
    if (kind == INPUT_INTENT_VALIDATE && ev->value == INPUT_VAL_PRESS
            && validate_toggles_latch(topo, st, ev->time_ms))
        return 0;

    char ch = (kind == INPUT_INTENT_TEXT) ? (char)ev->code : 0;
    return emit(out, 0, kind, ch, 0);
}

static int translate_rel(const input_topology_t *topo,
                         duneos_input_state_t *st,
                         const input_event_t *ev,
                         duneos_intent_t *out, int max_out)
{
    int ai = axis_index(topo, ev->code);
    if (ai < 0 || max_out <= 0) return 0;

    const input_axis_map_t *am = &topo->axes[ai];
    int32_t step = am->counts_per_step ? (int32_t)am->counts_per_step : 1;

    /* While the ALT latch is armed, the axis emits the ALT pair — the wheel
     * drives waves' second axis (pan) instead of its primary (zoom). */
    uint8_t pos = st->alt_latched ? alt_of(am->intent_pos) : am->intent_pos;
    uint8_t neg = st->alt_latched ? alt_of(am->intent_neg) : am->intent_neg;

    /* A reversal discards the partial count rather than carrying it across: a
     * leftover +N would turn the first count back the other way into an
     * immediate step, so one notch back would move two items. */
    if ((st->accum[ai] > 0 && ev->value < 0) || (st->accum[ai] < 0 && ev->value > 0))
        st->accum[ai] = 0;

    st->accum[ai] += ev->value;

    int n = 0;
    while (n < max_out && (st->accum[ai] >= step || st->accum[ai] <= -step)) {
        bool fwd = st->accum[ai] >= step;
        st->accum[ai] += fwd ? -step : step;
        n = emit(out, n, fwd ? pos : neg, 0, ev->value);
    }
    /* Clamped: drop what did not fit instead of letting it arrive later as a
     * phantom step the user did not ask for. */
    if (n == max_out) st->accum[ai] = 0;
    return n;
}

#ifdef DUNEOS_HAVE_TOUCH
static int iabs(int v) { return v < 0 ? -v : v; }

static int touch_steps(duneos_input_state_t *st, duneos_intent_t *out, int max_out)
{
    duneos_touch_t *t = &st->touch;
    bool vertical = t->move == INPUT_TOUCH_VERTICAL;
    int  pos = vertical ? t->y : t->x;
    int  n = 0;
    if (!vertical && st->touch_follow) return 0;
    while (iabs(pos - t->anchor) >= INPUT_TOUCH_STEP_PX) {
        bool plus = pos > t->anchor;
        t->anchor = (int16_t)(t->anchor + (plus ? INPUT_TOUCH_STEP_PX : -INPUT_TOUCH_STEP_PX));
        if (n == max_out) continue;
        n = emit(out, n, vertical ? (plus ? INPUT_INTENT_PREV : INPUT_INTENT_NEXT)
                                  : (plus ? INPUT_INTENT_ALT_NEXT : INPUT_INTENT_ALT_PREV), 0, 0);
    }
    return n;
}

static int touch_move(duneos_input_state_t *st, duneos_intent_t *out, int max_out)
{
    duneos_touch_t *t = &st->touch;
    if (t->has != 3) return 0;
    if (t->move == INPUT_TOUCH_STILL) {
        int dx = t->x - t->x0, dy = t->y - t->y0;
        if (iabs(dx) < INPUT_TOUCH_SLOP_PX && iabs(dy) < INPUT_TOUCH_SLOP_PX) return 0;
        if (iabs(dy) > iabs(dx)) {
            t->move = INPUT_TOUCH_VERTICAL;
            /* The first step at once: a short flick is one item. */
            t->anchor = (int16_t)(t->y + (dy > 0 ? -INPUT_TOUCH_STEP_PX : INPUT_TOUCH_STEP_PX));
        } else if (dx > 0 && t->x0 < INPUT_TOUCH_EDGE_PX) {
            t->move = INPUT_TOUCH_BACK;
        } else {
            t->move = INPUT_TOUCH_HORIZONTAL;
            t->anchor = (int16_t)(t->x + (dx > 0 ? -INPUT_TOUCH_STEP_PX : INPUT_TOUCH_STEP_PX));
        }
    }
    return t->move == INPUT_TOUCH_BACK ? 0 : touch_steps(st, out, max_out);
}

static int translate_abs(duneos_input_state_t *st, const input_event_t *ev,
                         duneos_intent_t *out, int max_out)
{
    duneos_touch_t *t = &st->touch;
    if (!t->down) return 0;
    if (ev->code == ABS_X) {
        t->x = (int16_t)ev->value;
        if (!(t->has & 1)) t->x0 = t->x;
        t->has |= 1;
    } else if (ev->code == ABS_Y) {
        t->y = (int16_t)ev->value;
        if (!(t->has & 2)) t->y0 = t->y;
        t->has |= 2;
    }
    return touch_move(st, out, max_out);
}

static int translate_touch(duneos_input_state_t *st, const input_event_t *ev,
                           duneos_intent_t *out)
{
    duneos_touch_t *t = &st->touch;
    if (ev->value == INPUT_VAL_PRESS) {
        *t = (duneos_touch_t){ .down = true, .since_ms = ev->time_ms };
        return 0;
    }
    if (!t->down) return 0;
    t->down = false;
    if (t->move == INPUT_TOUCH_BACK)
        return t->x - t->x0 >= INPUT_TOUCH_BACK_PX ? emit(out, 0, INPUT_INTENT_BACK, 0, 0) : 0;
    if (t->move != INPUT_TOUCH_STILL) return 0;
    return emit(out, 0, ev->time_ms - t->since_ms >= INPUT_TOUCH_LONG_MS ? INPUT_INTENT_MENU
                                                                       : INPUT_INTENT_VALIDATE, 0, 0);
}
#endif

bool duneos_input_has_long_key(const input_topology_t *topo)
{
    if (!topo) return false;
    int n = topo->n_keys;
    if (n > INPUT_MAP_MAX_KEYS) n = INPUT_MAP_MAX_KEYS;
    for (int i = 0; i < n; i++)
        if (topo->keys[i].intent_long != INPUT_INTENT_NONE && topo->keys[i].long_ms > 0)
            return true;
    return false;
}

/* Digits only, so "600ms", "-5" and "" are refused rather than guessed at. */
static bool parse_long_ms(const char *s, uint16_t *out)
{
    if (!s || !*s) return false;
    uint32_t v = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return false;
        v = v * 10u + (uint32_t)(*s - '0');
        if (v > INPUT_LONG_MS_MAX) return false;
    }
    if (v < INPUT_LONG_MS_MIN) return false;
    *out = (uint16_t)v;
    return true;
}

void duneos_input_apply_prefs(input_topology_t *topo,
                              const char *encoder_invert, const char *long_ms)
{
    if (!topo) return;

    if (encoder_invert && encoder_invert[0] == '1' && encoder_invert[1] == '\0') {
        int na = topo->n_axes;
        if (na > INPUT_MAP_MAX_AXES) na = INPUT_MAP_MAX_AXES;
        for (int i = 0; i < na; i++) {
            uint8_t neg = topo->axes[i].intent_neg;
            topo->axes[i].intent_neg = topo->axes[i].intent_pos;
            topo->axes[i].intent_pos = neg;
        }
    }

    uint16_t ms;
    if (parse_long_ms(long_ms, &ms)) {
        int n = topo->n_keys;
        if (n > INPUT_MAP_MAX_KEYS) n = INPUT_MAP_MAX_KEYS;
        for (int i = 0; i < n; i++)
            if (topo->keys[i].intent_long != INPUT_INTENT_NONE && topo->keys[i].long_ms > 0)
                topo->keys[i].long_ms = ms;
    }
}

int duneos_input_translate(const input_topology_t *topo,
                           duneos_input_state_t *st,
                           const input_event_t *ev,
                           duneos_intent_t *out, int max_out)
{
    if (!topo || !st || !ev || !out) return 0;

    max_out = clamp_out(topo, max_out);
    if (max_out <= 0) return 0;

#ifdef DUNEOS_HAVE_TOUCH
    if (ev->type == INPUT_EV_ABS) return translate_abs(st, ev, out, max_out);
    if (ev->type == INPUT_EV_KEY && ev->code == BTN_TOUCH) return translate_touch(st, ev, out);
#endif
    switch (ev->type) {
    case INPUT_EV_KEY: return translate_key(topo, st, ev, out, max_out);
    case INPUT_EV_REL: return translate_rel(topo, st, ev, out, max_out);
    default:           return 0;
    }
}
