"""Input intent vocabulary, shared by bspgen (kernel map) and boardgen (app header).

One table, two generators. The vocabulary is closed: it is derived from what the
sdk/ui widgets dispatch on, and anything beyond it is a design change.
"""

from __future__ import annotations

# Order fixes the C enum values in <duneos/input_ioctl.h>. Append only.
INTENTS = (
    "NONE",
    "PREV",
    "NEXT",
    "ALT_PREV",
    "ALT_NEXT",
    "VALIDATE",
    "BACK",
    "TEXT",
    "ERASE",
    "MENU",
)

# Everything a widget can ask for. NONE is the absence of an intent.
VOCABULARY = frozenset(INTENTS) - {"NONE"}

# What a physical button injects so the unmigrated raw readers keep working.
# A button declares one `intent:`; this derives the legacy key code from it, so
# the board still has exactly one field describing the button.
#
# TEXT is absent on purpose: a single button cannot carry a character. A board
# reaches TEXT through the on-screen keyboard (see reachable_intents).
INTENT_TO_KEY = {
    "PREV":     "KEY_UP",
    "NEXT":     "KEY_DOWN",
    "ALT_PREV": "KEY_LEFT",
    "ALT_NEXT": "KEY_RIGHT",
    "VALIDATE": "KEY_ENTER",
    "BACK":     "KEY_ESC",
    "ERASE":    "KEY_BACKSPACE",
}

BUTTON_INTENTS = frozenset(INTENT_TO_KEY)

# MENU has no legacy key code, so no button can inject it on press: it is only
# ever a button's `intent_long:`. Every short intent is also a valid long one.
LONG_ONLY_INTENTS = frozenset({"MENU"})
LONG_INTENTS = BUTTON_INTENTS | LONG_ONLY_INTENTS

# What the keyboard map in sdk/input/libinput.c (keyboard_intent) can yield.
# MENU is not in it: a keyboard board keeps its letter shortcuts instead.
KEYBOARD_INTENTS = VOCABULARY - LONG_ONLY_INTENTS

# What the gestures of sdk/input/libinput.c yield: tap, swipe, swipe from the left edge, long press.
TOUCH_INTENTS = frozenset({"VALIDATE", "PREV", "NEXT", "ALT_PREV", "ALT_NEXT", "BACK", "MENU"})

# A rotary axis drives one pair. `alt` is the second axis ui_wave pans with.
#
# counts_per_step is in the unit the axis EMITS, which for a rotary is detents:
# the arch HAL watches +/-DETENT_COUNTS and clears, so one notch arrives as a
# single REL_WHEEL of +/-1. Items-per-detent is therefore 1 / counts_per_step —
# raising it slows navigation down. See the ROADMAP item on making DETENT_COUNTS
# board-declared; until then the raw-count half of the ratio is not expressible.
AXIS_INTENTS = {
    "primary": ("PREV", "NEXT"),
    "alt":     ("ALT_PREV", "ALT_NEXT"),
}

# Upper bound on intents the translation core emits from one read() batch, so a
# fast spin cannot flood a redraw loop. Mirrored by INPUT_INTENT_BATCH_MAX.
BATCH_CLAMP = 8

DEFAULT_LONG_MS = 600

# `pin: boot`: the boot ROM's key, which shares the flash's chip select on this chip. The kernel tells its presses
# apart and sends each as a key of its own.
BOOT_PIN = "boot"
BOOT_KEY_CPUS = frozenset({"rp2350"})
BOOT_DOUBLE_MS = 250


class InputTopologyError(Exception):
    """A board declares input in a way no generator can honour."""


def _all_buttons(board: dict) -> list[dict]:
    btns = board.get("buttons")
    return btns if isinstance(btns, list) else []


def gpio_buttons(board: dict) -> list[dict]:
    """The buttons on GPIOs."""
    return [b for b in _all_buttons(board) if b.get("pin") != BOOT_PIN]


def boot_key(board: dict) -> dict | None:
    """The `pin: boot` button: {"short", "long", "double"} intents ("NONE" when not declared) and `long_ms`."""
    found = [b for b in _all_buttons(board) if b.get("pin") == BOOT_PIN]
    if not found:
        return None
    if len(found) > 1 or board.get("cpu") not in BOOT_KEY_CPUS:
        raise InputTopologyError(f"'pin: {BOOT_PIN}' is one key, of {' or '.join(sorted(BOOT_KEY_CPUS))} only")
    b = found[0]
    unknown = set(b) - {"pin", "intent", "intent_long", "intent_double", "long_ms"}
    if unknown:
        raise InputTopologyError(f"the '{BOOT_PIN}' button takes no {', '.join(sorted(unknown))}")
    out = {"short": intent_of(b, 0), "long_ms": int(b.get("long_ms", DEFAULT_LONG_MS))}
    for key in ("long", "double"):
        intent = str(b.get(f"intent_{key}", "NONE")).upper()
        if intent != "NONE" and intent not in BUTTON_INTENTS:
            raise InputTopologyError(f"intent_{key} '{intent}' has no key code. Valid intents: "
                                     f"{', '.join(sorted(BUTTON_INTENTS))}")
        out[key] = intent
    if out["long_ms"] <= BOOT_DOUBLE_MS:
        raise InputTopologyError(f"long_ms must be over {BOOT_DOUBLE_MS}, the wait for a second press")
    return out


def intent_of(button: dict, index: int) -> str:
    """The declared `intent:` of one button, validated.

    Rejects the pre-cycle `code:` spelling by name: a board schema that accepts
    a stale field and silently emits nothing is the failure this replaces.
    """
    if "code" in button:
        raise InputTopologyError(
            f"buttons[{index}] declares 'code:' — that spelling was replaced by "
            f"'intent:' this cycle. One button, one field: write "
            f"'intent: VALIDATE' (not 'code: KEY_ENTER'); the key code a button "
            f"injects is derived from its intent. Valid intents: "
            f"{', '.join(sorted(BUTTON_INTENTS))}")
    intent = button.get("intent")
    if intent is None:
        raise InputTopologyError(
            f"buttons[{index}] declares no 'intent:'. Valid intents: "
            f"{', '.join(sorted(BUTTON_INTENTS))}")
    intent = str(intent).upper()
    if intent in LONG_ONLY_INTENTS:
        raise InputTopologyError(
            f"buttons[{index}] declares intent '{button['intent']}' — {intent} "
            f"is long-press only: it has no key code a button could inject on "
            f"press. Declare it as 'intent_long: {intent}' on a button whose "
            f"'intent:' is one of {', '.join(sorted(BUTTON_INTENTS))}")
    if intent not in BUTTON_INTENTS:
        raise InputTopologyError(
            f"buttons[{index}] declares intent '{button['intent']}', which no "
            f"button can express. Valid intents: "
            f"{', '.join(sorted(BUTTON_INTENTS))}")
    return intent


def _long_intent(button: dict, index: int) -> tuple[str, int]:
    long_intent = button.get("intent_long")
    if long_intent is None:
        if "long_ms" in button:
            raise InputTopologyError(
                f"buttons[{index}] declares 'long_ms:' with no 'intent_long:' — "
                f"a threshold with nothing to resolve to")
        return "NONE", 0
    long_intent = str(long_intent).upper()
    if long_intent not in LONG_INTENTS:
        raise InputTopologyError(
            f"buttons[{index}] declares intent_long '{button['intent_long']}', "
            f"which no button can express. Valid intents: "
            f"{', '.join(sorted(LONG_INTENTS))}")
    long_ms = int(button.get("long_ms", DEFAULT_LONG_MS))
    if long_ms <= 0:
        raise InputTopologyError(
            f"buttons[{index}] declares long_ms={long_ms}; a long-press "
            f"threshold must be positive")
    return long_intent, long_ms


def button_pull_ups(board: dict) -> list[bool]:
    """Whether btn_gpio enables each button's internal pull-up, in declaration order.

    `pull_up: false` is for an input-only pad with an external pull-up.
    """
    ups = []
    for i, b in enumerate(gpio_buttons(board)):
        v = b.get("pull_up", True)
        if not isinstance(v, bool):
            raise InputTopologyError(
                f"buttons[{i}].pull_up must be true or false, got {v!r}")
        ups.append(v)
    return ups


def has_source(board: dict) -> bool:
    """Whether the board declares anything that feeds /dev/input/event0."""
    return any(board.get(k) for k in ("keyboard_matrix", "keyboard", "buttons", "encoder", "pmic",
                                        "touch"))


def button_codes(board: dict) -> list[str]:
    """The key code each declared button injects, in declaration order."""
    return [INTENT_TO_KEY[intent_of(b, i)] for i, b in enumerate(gpio_buttons(board))]


# The power key of a `pmic:` chip, read as a button.
PMIC_KEY = {"code": "KEY_ESC", "intent": "BACK", "intent_long": "MENU", "long_ms": DEFAULT_LONG_MS}


def topology(board: dict) -> dict | None:
    """The board's input topology, or None when it declares no input source.

    None is an answer, not a failure: it is the explicit "no input source"
    verdict a board without a keyboard, a button or an encoder must get.
    """
    btns = gpio_buttons(board)
    enc = board.get("encoder")
    has_keyboard = bool(board.get("keyboard_matrix") or board.get("keyboard"))

    if not has_source(board):
        return None

    button_pull_ups(board)
    keys = []
    seen = {}
    for i, b in enumerate(btns):
        intent = intent_of(b, i)
        long_intent, long_ms = _long_intent(b, i)
        code = INTENT_TO_KEY[intent]
        if code in seen:
            raise InputTopologyError(
                f"buttons[{i}] and buttons[{seen[code]}] both declare intent "
                f"'{intent}'. Two buttons injecting one key code are "
                f"indistinguishable to every reader of /dev/input/event0")
        seen[code] = i
        keys.append({
            "code": code,
            "intent": intent,
            "intent_long": long_intent,
            "long_ms": long_ms,
        })

    boot = boot_key(board)
    for intent in (boot[k] for k in ("short", "long", "double")) if boot else ():
        if intent == "NONE":
            continue
        code = INTENT_TO_KEY[intent]
        if code in seen:
            raise InputTopologyError(f"two presses or buttons declare intent '{intent}'")
        seen[code] = BOOT_PIN
        keys.append({"code": code, "intent": intent, "intent_long": "NONE", "long_ms": 0})

    if board.get("pmic"):
        if PMIC_KEY["code"] in seen:
            raise InputTopologyError(
                f"buttons[{seen[PMIC_KEY['code']]}] declares intent 'BACK', which the "
                f"power key of 'pmic:' already is")
        keys.append(dict(PMIC_KEY))

    axes = []
    if isinstance(enc, dict):
        axis = str(enc.get("axis", "primary")).lower()
        if axis not in AXIS_INTENTS:
            raise InputTopologyError(
                f"encoder declares axis '{enc.get('axis')}'; valid axes: "
                f"{', '.join(sorted(AXIS_INTENTS))}")
        cps = int(enc.get("counts_per_step", 1))
        if cps < 1:
            raise InputTopologyError(
                f"encoder declares counts_per_step={cps}; one step cannot take "
                f"fewer than one count")
        neg, pos = AXIS_INTENTS[axis]
        # `reversed` swaps which way the knob drives the pair. It is a board
        # fact — the encoder's A/B wiring and the panel's orientation decide
        # whether a clockwise notch reads as +1 or -1, and no app can know. The
        # knob and a keyboard's arrows feed the same intents, so one polarity
        # cannot make both the wheel zoom and the arrow keys feel natural at
        # once (the two are opposite on a shared axis); this lets a board pick
        # the polarity it prefers without touching any SDK or app source.
        if enc.get("reversed"):
            neg, pos = pos, neg
        axes.append({
            "code": "REL_WHEEL",
            "intent_neg": neg,
            "intent_pos": pos,
            "counts_per_step": cps,
        })

    topo = {"has_keyboard": has_keyboard, "keys": keys, "axes": axes}
    if board.get("touch"):
        topo["has_touch"] = True
    return topo


def reachable_intents(topo: dict | None) -> frozenset[str]:
    """Every intent a board's declared topology can produce.

    A full keyboard reaches what its fixed map yields: everything but MENU.
    Buttons reach their short and long intents — which is why press duration is
    in v1: it is the only way a board short of buttons widens what it can say. A
    board that can navigate the on-screen keyboard reaches TEXT and ERASE
    through it, with no extra hardware.
    """
    if topo is None:
        return frozenset()

    reach = set(KEYBOARD_INTENTS) if topo.get("has_keyboard") else set()
    if topo.get("has_touch"):
        reach |= TOUCH_INTENTS
    for k in topo["keys"]:
        reach.add(k["intent"])
        if k["intent_long"] != "NONE":
            reach.add(k["intent_long"])
    for a in topo["axes"]:
        reach.add(a["intent_neg"])
        reach.add(a["intent_pos"])

    if {"PREV", "NEXT", "VALIDATE", "BACK"} <= reach:
        reach |= {"TEXT", "ERASE"}
    return frozenset(reach)


def unreachable_intents(topo: dict | None,
                        required: frozenset[str] | set[str] = VOCABULARY
                        ) -> list[str]:
    """Which of `required` the board cannot reach — empty when it reaches all."""
    return sorted(set(required) - reachable_intents(topo))
