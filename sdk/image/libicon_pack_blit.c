/*
 * libicon_pack_blit — draws an icon of a pack, or of a file, to the display.
 *
 * Apart from libicon_pack.c so an app that only reads packs (iconcache) links no
 * drawing. The launcher lists both, with libimage.c.
 */

#include <string.h>

#include "duneos/icon_pack.h"
#include "duneos/image.h"

int icon_pack_blit(gfx_ctx_t *gfx, int x, int y, const char *ref, uint16_t under)
{
    uint32_t off;
    int fd, rc;

    if (!ref) {
        icon_pack_end();
        return -2;
    }
    fd = icon_pack_ref_open(ref, &off);
    if (fd < 0) return -1;
    if (strchr(ref, '#')) icon_pack_uncount();
    rc = duneos_image_blit_dr_fd(gfx, x, y, fd, under);
    icon_pack_ref_done(fd);
    return rc;
}
