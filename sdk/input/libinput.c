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
#ifndef DUNEOS_INPUT_NO_TOUCH
#define LABEL_POOL "\0Up\0Down\0Left\0Right\0Enter\0Esc\0Del\0Prev\0Next\0Press\0Back\0Erase\0Hold\0Turn\0Tap\0Edge\0Swipe"
#else
#define LABEL_POOL "\0Up\0Down\0Left\0Right\0Enter\0Esc\0Del\0Prev\0Next\0Press\0Back\0Erase\0Hold\0Turn"
#endif
enum { L_NONE = 0, L_UP = 1, L_DOWN = 4, L_LEFT = 9, L_RIGHT = 14, L_ENTER = 20,
       L_ESC = 26, L_DEL = 30, L_PREV = 34, L_NEXT = 39, L_PRESS = 44,
       L_BACK = 50, L_ERASE = 55, L_HOLD = 61, L_TURN = 66, L_TAP = 71,
       L_EDGE = 75, L_SWIPE = 80 };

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

#ifndef DUNEOS_INPUT_NO_TOUCH
static const char *touch_label(uint8_t intent)
{
    switch (intent) {
    case INPUT_INTENT_VALIDATE: return label_of(L_TAP);
    case INPUT_INTENT_MENU:     return label_of(L_HOLD);
    case INPUT_INTENT_BACK:     return label_of(L_EDGE);
    case INPUT_INTENT_PREV:
    case INPUT_INTENT_NEXT:
    case INPUT_INTENT_ALT_PREV:
    case INPUT_INTENT_ALT_NEXT: return label_of(L_SWIPE);
    default:                    return 0;
    }
}
#endif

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

    const char *kb = duneos_input_has_keyboard(topo) ? keyboard_label(intent) : 0;
    if (kb) return kb;
#ifndef DUNEOS_INPUT_NO_TOUCH
    return (topo->flags & INPUT_TOPO_TOUCH) ? touch_label(intent) : 0;
#else
    return 0;
#endif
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

/* ----- touch: frames to pointer samples and gesture intents (ADR 073) ------ */

#ifndef DUNEOS_INPUT_NO_TOUCH
void duneos_input_set_abs(duneos_input_state_t *st, const input_absinfo_t *abs)
{
    if (!st || !abs) return;
    st->touch.x_min = abs->x_min;
    st->touch.y_min = abs->y_min;
    st->touch.w = abs->x_max - abs->x_min + 1;
    st->touch.h = abs->y_max - abs->y_min + 1;
}
#endif

#ifndef DUNEOS_INPUT_NO_TOUCH
static int32_t iabs(int32_t v)
{
    return v < 0 ? -v : v;
}

/* Every threshold scales from the short side, so a finger travels the same
 * distance per item whichever way the screen is held (ADR 073). */
static int32_t touch_short(const duneos_touch_state_t *t)
{
    return t->w < t->h ? t->w : t->h;
}

static int touch_sample(duneos_pointer_t *ptr, int max_ptr, int *n_ptr,
                        uint8_t phase, const duneos_touch_state_t *t, uint32_t time_ms)
{
    if (!ptr || max_ptr <= 0) return 0;
    ptr[0].phase   = phase;
    ptr[0].x       = t->x;
    ptr[0].y       = t->y;
    ptr[0].time_ms = time_ms;
    *n_ptr = 1;
    return 1;
}

/* Emits `count` copies of a drag intent, as many as the batch allows; the rest
 * are dropped, never carried over to arrive later as steps nobody asked for. */
static int emit_steps(duneos_intent_t *out, int n, int max_out, uint8_t kind,
                      int32_t count)
{
    for (int32_t i = 0; i < count && n < max_out; i++)
        n = emit(out, n, kind, 0, 1);
    return n;
}

/* A contact that moved: lock an axis once it leaves the slop, then step. */
static int touch_moved(const input_topology_t *topo, duneos_input_state_t *st,
                       uint32_t now_ms, duneos_intent_t *out, int max_out)
{
    duneos_touch_state_t *t = &st->touch;
    if (t->w <= 0 || t->h <= 0) return 0;

    int32_t dx = t->x - t->down_x;
    int32_t dy = t->y - t->down_y;
    int32_t smaller = touch_short(t);
    int32_t slop = smaller / INPUT_TOUCH_SLOP_DIV;
    int n = 0;
    (void)topo;

    if (t->axis == 0) {
        if (iabs(dx) > slop || iabs(dy) > slop)
            t->axis = (iabs(dy) >= iabs(dx)) ? 1 : 2;
        else if (!t->hold_sent && now_ms - t->down_ms >= INPUT_TOUCH_HOLD_MS) {
            t->hold_sent = true;
            return st->touch_gestures_off ? 0 : emit(out, 0, INPUT_INTENT_MENU, 0, 0);
        }
    }

    if (t->axis == 1 && !st->touch_gestures_off) {
        int32_t steps = dy / (smaller / INPUT_TOUCH_VSTEP_DIV);
        int32_t delta = steps - t->v_steps;
        t->v_steps = steps;
        n = emit_steps(out, n, max_out,
                       delta < 0 ? INPUT_INTENT_NEXT : INPUT_INTENT_PREV, iabs(delta));
    } else if (t->axis == 2) {
        if (t->edge_start) {
            int32_t travel = smaller * INPUT_TOUCH_EDGE_TRAVEL_PCT / 100;
            if (!t->back_sent && dx >= travel) {
                t->back_sent = true;
                n = emit(out, n, INPUT_INTENT_BACK, 0, 0);
            }
        } else if (!st->touch_gestures_off) {
            int32_t steps = dx / (smaller / INPUT_TOUCH_HSTEP_DIV);
            int32_t delta = steps - t->h_steps;
            t->h_steps = steps;
            n = emit_steps(out, n, max_out,
                           delta < 0 ? INPUT_INTENT_ALT_NEXT : INPUT_INTENT_ALT_PREV,
                           iabs(delta));
        }
    }
    return n;
}

static int touch_released(duneos_input_state_t *st, uint32_t now_ms,
                          duneos_intent_t *out)
{
    duneos_touch_state_t *t = &st->touch;
    if (t->axis != 0 || t->hold_sent || st->touch_gestures_off || t->w <= 0)
        return 0;
    return emit(out, 0, (now_ms - t->down_ms >= INPUT_TOUCH_HOLD_MS)
                            ? INPUT_INTENT_MENU : INPUT_INTENT_VALIDATE, 0, 0);
}

static int translate_touch(const input_topology_t *topo, duneos_input_state_t *st,
                           const input_event_t *ev, duneos_intent_t *out, int max_out,
                           duneos_pointer_t *ptr, int max_ptr, int *n_ptr)
{
    duneos_touch_state_t *t = &st->touch;

    if (ev->type == INPUT_EV_ABS) {
        if (ev->code == ABS_X && ev->value != t->x) { t->x = ev->value; t->moved = true; }
        if (ev->code == ABS_Y && ev->value != t->y) { t->y = ev->value; t->moved = true; }
        return 0;
    }

    if (ev->type == INPUT_EV_KEY) {
        if (ev->value == INPUT_VAL_PRESS) {
            if (t->open) {
                t->open = false;
                touch_sample(ptr, max_ptr, n_ptr, DUNEOS_POINTER_CANCEL, t, ev->time_ms);
            }
            t->pend_down = true;
            t->pend_up = false;
        } else if (ev->value == INPUT_VAL_RELEASE) {
            t->pend_up = true;
        }
        return 0;
    }

    if (ev->type != INPUT_EV_SYN) return 0;

    if (t->pend_down) {
        t->pend_down = false;
        t->open = true;
        t->moved = false;
        t->down_x = t->x;
        t->down_y = t->y;
        t->down_ms = ev->time_ms;
        t->axis = 0;
        t->v_steps = t->h_steps = 0;
        t->hold_sent = t->back_sent = false;
        t->edge_start = t->w > 0 &&
            (t->x - t->x_min) < (touch_short(t) * INPUT_TOUCH_EDGE_BAND_PCT + 99) / 100;
        touch_sample(ptr, max_ptr, n_ptr, DUNEOS_POINTER_DOWN, t, ev->time_ms);
        return 0;
    }
    if (t->pend_up) {
        t->pend_up = false;
        if (!t->open) return 0;
        t->open = false;
        touch_sample(ptr, max_ptr, n_ptr, DUNEOS_POINTER_UP, t, ev->time_ms);
        return touch_released(st, ev->time_ms, out);
    }
    if (t->open && t->moved) {
        t->moved = false;
        touch_sample(ptr, max_ptr, n_ptr, DUNEOS_POINTER_MOVE, t, ev->time_ms);
        return touch_moved(topo, st, ev->time_ms, out, max_out);
    }
    return 0;
}

#endif /* DUNEOS_INPUT_NO_TOUCH */

#ifndef DUNEOS_INPUT_NO_TOUCH
static bool is_touch_event(const input_event_t *ev)
{
    return ev->type == INPUT_EV_ABS || ev->type == INPUT_EV_SYN ||
           (ev->type == INPUT_EV_KEY && ev->code == BTN_TOUCH);
}

int duneos_input_translate_ptr(const input_topology_t *topo,
                               duneos_input_state_t *st,
                               const input_event_t *ev,
                               duneos_intent_t *out, int max_out,
                               duneos_pointer_t *ptr, int max_ptr, int *n_ptr)
{
    if (n_ptr) *n_ptr = 0;
    if (!topo || !st || !ev || !out) return 0;

    max_out = clamp_out(topo, max_out);
    if (max_out <= 0) return 0;

    if (is_touch_event(ev)) {
        int dummy = 0;
        if (!(topo->flags & INPUT_TOPO_TOUCH)) return 0;
        return translate_touch(topo, st, ev, out, max_out, ptr, max_ptr,
                               n_ptr ? n_ptr : &dummy);
    }

    switch (ev->type) {
    case INPUT_EV_KEY: return translate_key(topo, st, ev, out, max_out);
    case INPUT_EV_REL: return translate_rel(topo, st, ev, out, max_out);
    default:           return 0;
    }
}

int duneos_input_translate(const input_topology_t *topo,
                           duneos_input_state_t *st,
                           const input_event_t *ev,
                           duneos_intent_t *out, int max_out)
{
    return duneos_input_translate_ptr(topo, st, ev, out, max_out, 0, 0, 0);
}
#else
int duneos_input_translate(const input_topology_t *topo,
                           duneos_input_state_t *st,
                           const input_event_t *ev,
                           duneos_intent_t *out, int max_out)
{
    if (!topo || !st || !ev || !out) return 0;

    max_out = clamp_out(topo, max_out);
    if (max_out <= 0) return 0;

    switch (ev->type) {
    case INPUT_EV_KEY: return translate_key(topo, st, ev, out, max_out);
    case INPUT_EV_REL: return translate_rel(topo, st, ev, out, max_out);
    default:           return 0;
    }
}

int duneos_input_translate_ptr(const input_topology_t *topo,
                               duneos_input_state_t *st,
                               const input_event_t *ev,
                               duneos_intent_t *out, int max_out,
                               duneos_pointer_t *ptr, int max_ptr, int *n_ptr)
{
    (void)ptr;
    (void)max_ptr;
    if (n_ptr) *n_ptr = 0;
    return duneos_input_translate(topo, st, ev, out, max_out);
}
#endif
