#pragma once

/*
 * libui — whether the decoded-pixel caches (wallpaper, icons) are compiled in
 * (TEMBED-UI-02).
 *
 * They exist for a board whose display is /dev/fb0, the PSRAM boards: the
 * CardPuter's launcher pool cannot hold them, so there they would be dead code
 * and the sysbin has no room for it. A target build sees the board's facts through
 * the generated _board.h; a host build has none and keeps the caches, so the
 * suites test them. Whether an allocation succeeds is still decided at run time.
 */

#if defined(__has_include)
#  if __has_include(<_board.h>)
#    include <_board.h>
#    ifndef DUNEOS_DISPLAY_DEV
#      define UI_NO_PIXEL_CACHES 1
#    endif
#  endif
#endif
