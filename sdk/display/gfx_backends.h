#pragma once

/*
 * libgfx — which display backends a build compiles. A board has one: /dev/fb0
 * on a PSRAM board (DUNEOS_DISPLAY_DEV), libdisp over its SPI node otherwise
 * (DUNEOS_DISPLAY_SPI_DEV), and the other is dead code in every app. A target
 * build sees the board through the generated _board.h; a host build, or an app
 * whose _board.h names no display, keeps both, the open probing them in turn.
 */

#define GFX_HAS_FB0  1
#define GFX_HAS_DISP 1

#if defined(__has_include)
#  if __has_include(<_board.h>)
#    include <_board.h>
#    if defined(DUNEOS_DISPLAY_DEV) && !defined(DUNEOS_DISPLAY_SPI_DEV)
#      undef  GFX_HAS_DISP
#      define GFX_HAS_DISP 0
#    elif defined(DUNEOS_DISPLAY_SPI_DEV) && !defined(DUNEOS_DISPLAY_DEV)
#      undef  GFX_HAS_FB0
#      define GFX_HAS_FB0 0
#    endif
#  endif
#endif

#define IS_FB0(c)  (GFX_HAS_FB0 && (c)->backend == GFX_BACKEND_FB0)
#define IS_DISP(c) (GFX_HAS_DISP && (c)->backend == GFX_BACKEND_DISP)
