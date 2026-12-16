#ifndef TONE_UI_H
#define TONE_UI_H

#include <stdio.h>

#include "duneos/input.h"

/* gfx_text draws the built-in 8x8 font (gfx.h). */
#define TONE_FONT_W 8

/* +1 raises the pitch, -1 lowers it, 0 leaves it. On a keyboard "up" is
 * PREV, so it is the reverse of a rotary, where a clockwise turn is NEXT. */
static inline int tone_pitch_step(const input_topology_t *topo, uint8_t kind)
{
    int kb = duneos_input_has_keyboard(topo);
    switch (kind) {
    case INPUT_INTENT_NEXT:
    case INPUT_INTENT_ALT_NEXT:
        return kb && kind == INPUT_INTENT_NEXT ? -1 : 1;
    case INPUT_INTENT_PREV:
    case INPUT_INTENT_ALT_PREV:
        return kb && kind == INPUT_INTENT_PREV ? 1 : -1;
    default:
        return 0;
    }
}

/* Two hint lines, each at most `cols` characters (cols < 64). */
static inline void tone_hint_lines(const input_topology_t *topo, int cols,
                                   char l1[64], char l2[64])
{
    const char *ok = duneos_input_intent_label(topo, INPUT_INTENT_VALIDATE);
    const char *bk = duneos_input_intent_label(topo, INPUT_INTENT_BACK);
    const char *nav = duneos_input_has_keyboard(topo)
        ? "Up/Down" : duneos_input_intent_label(topo, INPUT_INTENT_NEXT);
    int n = cols < 63 ? cols + 1 : 64;
    snprintf(l1, (size_t)n, "%s pitch", nav ? nav : "-");
    snprintf(l2, (size_t)n, "%s play  %s exit", ok ? ok : "-", bk ? bk : "-");
}

#endif
