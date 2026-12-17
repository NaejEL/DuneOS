/*
 * libui — the pixel caches are compiled out on a board without /dev/fb0
 * (TEMBED-UI-02, <duneos/ui_cache_cfg.h>). Built with the include path of a board
 * that has no DUNEOS_DISPLAY_DEV (nofb0/_board.h): the cache calls the launcher
 * makes must answer "no cache" without a definition behind them.
 */

#include <stdlib.h>

#include "duneos/ui_icon_cache.h"
#include "duneos/ui_wallpaper.h"

#include "tassert.h"

#ifndef UI_NO_PIXEL_CACHES
#error "a board without DUNEOS_DISPLAY_DEV must compile the pixel caches out"
#endif

int main(void)
{
    int sizes[3] = { 64, 40, 32 };
    CHECK_INT(ui_icon_cache_bytes(sizes, 3, 4), 0);
    CHECK(ui_icon_cache_new(sizes, 3, 4) == NULL);
    CHECK(ui_icon_cache_get(NULL, "theme", 0, 64, "/x.dr") == NULL);
    CHECK_INT(ui_icon_cache_opens(NULL), 0);
    CHECK(ui_icon_cache_alpha(NULL) == NULL);
    ui_icon_cache_reset(NULL);
    CHECK_INT(ui_wallpaper_cache(NULL), -ENOMEM);
    CHECK_INT(ui_wallpaper_cache_bytes(), 0);
    return t_report("test_ui_cache_cfg");
}
