#ifndef DUNEOS_UI_HINT_H
#define DUNEOS_UI_HINT_H

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "duneos/gfx.h"

/* Characters ui_statusbar() shows on a screen `screen_w` px wide: the bar pads
 * both sides and draws GFX_FONT_W px per glyph. Pass ui_theme(ui)->pad. */
static inline int ui_hint_cols(int screen_w, int pad)
{
    int cols = (screen_w - 2 * pad) / GFX_FONT_W;
    return cols > 0 ? cols : 0;
}

/* `full` when it fits `cols`, else `compact`. The caller words `compact` to
 * keep the actions and drop what the user can guess, so nothing is cut mid-word. */
static inline void ui_hint_fit(char *out, size_t cap, int cols,
                               const char *full, const char *compact)
{
    snprintf(out, cap, "%s", (int)strlen(full) <= cols ? full : compact);
}

#endif
