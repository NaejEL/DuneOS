#pragma once

/*
 * libui — the integer glyph scale of the launcher path.
 *
 * The 8 px font is the only text size. On a 135 or 170 px panel that is about
 * 2.5 mm high; on a 480 px one (4.3", the Guition) it is under 1 mm and
 * unreadable at arm's length. A screen therefore draws its text at an integer
 * scale of max(1, short side / UI_TEXT_SCALE_STEP_H): 1 on 135 and 170 px, 2 on 480.
 * The short side, not the height: a board is one physical size whichever way it is
 * held, so the 480x800 portrait Guition draws at the scale its 800x480 landscape did
 * (ui_short_side()).
 * The carousel's focused-icon cap grows with the same scale (ui_icon_sizes), so
 * both stay exactly today's on the small screens.
 *
 * A target build sees its board's size through the generated _board.h. On a
 * board whose short side is under twice the step the scale is 1 for certain: it is then a
 * constant and every scaled path compiles out of the app (UI_TEXT_SCALE_FIXED_ONE),
 * so a CardPuter or T-Embed app carries no byte of it. A host build has no
 * _board.h and keeps the run-time rule, so the suites test it.
 */

#define UI_TEXT_SCALE_STEP_H  240
#define UI_TEXT_SCALE_MAX     4      /* = GFX_TEXT_SCALE_MAX */

#if defined(__has_include)
#  if __has_include(<_board.h>)
#    include <_board.h>
#    if defined(DUNEOS_DISPLAY_HEIGHT) && defined(DUNEOS_DISPLAY_WIDTH) && \
        (DUNEOS_DISPLAY_HEIGHT < 2 * UI_TEXT_SCALE_STEP_H || \
         DUNEOS_DISPLAY_WIDTH < 2 * UI_TEXT_SCALE_STEP_H)
#      define UI_TEXT_SCALE_FIXED_ONE 1
#    endif
#  endif
#endif

static inline int ui_short_side(int w, int h)
{
    return w < h ? w : h;
}

#ifdef UI_TEXT_SCALE_FIXED_ONE
static inline int ui_text_scale(int short_side)
{
    (void)short_side;
    return 1;
}
#else
static inline int ui_text_scale(int short_side)
{
    int k = short_side / UI_TEXT_SCALE_STEP_H;
    return k < 1 ? 1 : (k > UI_TEXT_SCALE_MAX ? UI_TEXT_SCALE_MAX : k);
}
#endif
