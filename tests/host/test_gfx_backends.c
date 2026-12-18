/*
 * libgfx — an app built for a board compiles only that board's display backend
 * (sdk/display/gfx_backends.h). Built with the include path of a board whose
 * display is libdisp over SPI (nofb0/_board.h): the /dev/fb0 paths are dead code.
 */

#include "duneos/gfx.h"
#include "gfx_priv.h"
#include "gfx_backends.h"

#include "tassert.h"

#if GFX_HAS_FB0 != 0 || GFX_HAS_DISP != 1
#error "a board with DUNEOS_DISPLAY_SPI_DEV and no DUNEOS_DISPLAY_DEV keeps libdisp only"
#endif

int main(void)
{
    gfx_ctx_t c = { 0 };
    c.backend = GFX_BACKEND_FB0;
    CHECK(!IS_FB0(&c));
    CHECK(!IS_DISP(&c));
    c.backend = GFX_BACKEND_DISP;
    CHECK(IS_DISP(&c));
    return t_report("test_gfx_backends");
}
