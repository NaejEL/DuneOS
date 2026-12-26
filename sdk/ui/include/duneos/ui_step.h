#pragma once

/* Where a selection goes from `at` when it moves by one, +1 or -1, among `n` places: it stops at both ends. On a board
 * whose one button only says "next" (DUNEOS_INPUT_ONE_WAY), the first place comes after the last, or nobody could
 * go back up. */
#if defined(__has_include)
#  if __has_include(<_board.h>)
#    include <_board.h>
#  endif
#endif

static inline int ui_step(int at, int by, int n)
{
    int to = at + by;
#ifdef DUNEOS_INPUT_ONE_WAY
    if (to >= n && n > 0) return 0;
#endif
    return to < 0 || to >= n ? at : to;
}
