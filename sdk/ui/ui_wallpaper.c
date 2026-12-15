/*
 * libui — the launcher wallpaper. See <duneos/ui_wallpaper.h>.
 */

#include "duneos/ui_wallpaper.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "duneos/gfx.h"
#include "duneos/libdune.h"

#define WALLPAPER_PREF  "wallpaper"
/* The .dr header of <duneos/image.h>, restated so that an app showing no image
 * of its own (Settings) links this file without libimage. */
#define DR_HEADER_BYTES 8
#define DR_MAGIC        0xD12Eu
#define DR_FMT_RGB565   0u

static bool s_resolved;
static char s_name[UI_WALLPAPER_NAME_MAX];

bool ui_wallpaper_name_valid(const char *name)
{
    if (!name) return false;
    size_t n = strlen(name);
    if (n < 4 || n >= UI_WALLPAPER_NAME_MAX) return false;
    if (strchr(name, '/') || strstr(name, "..")) return false;
    const char *ext = name + n - 3;
    return ext[0] == '.' && (ext[1] | 0x20) == 'd' && (ext[2] | 0x20) == 'r';
}

const char *ui_wallpaper_name(void)
{
    if (!s_resolved) {
        if (duneos_pref_get(WALLPAPER_PREF, s_name, sizeof s_name) != 0 ||
            !ui_wallpaper_name_valid(s_name))
            s_name[0] = '\0';
        s_resolved = true;
    }
    return s_name;
}

int ui_wallpaper_path(char *out, int outsz)
{
    const char *name = ui_wallpaper_name();
    if (!name[0]) return -ENOENT;
    int n = snprintf(out, (size_t)outsz, UI_WALLPAPER_DIR "%s", name);
    return (n < 0 || n >= outsz) ? -ENOENT : 0;
}

int ui_wallpaper_save(const char *name)
{
    if (!name) name = "";
    if (name[0] && !ui_wallpaper_name_valid(name)) return -EINVAL;
    int rc = duneos_pref_set(WALLPAPER_PREF, name);
    if (rc == 0) {
        memcpy(s_name, name, strlen(name) + 1);
        s_resolved = true;
    }
    return rc;
}

static bool read_full(int fd, void *buf, size_t n)
{
    uint8_t *p = buf;
    while (n) {
        ssize_t r = read(fd, p, n);
        if (r <= 0) return false;
        p += r;
        n -= (size_t)r;
    }
    return true;
}

static int imax(int a, int b) { return a > b ? a : b; }
static int imin(int a, int b) { return a < b ? a : b; }

static void fill(gfx_ctx_t *g, int x, int y, int w, int h, uint16_t bg)
{
    if (w > 0 && h > 0) gfx_rect(g, x, y, w, h, bg);
}

/* The only frame that holds a row buffer: it never calls gfx_rect, whose
 * stream path holds a second one (LEG-37: stack depth under the launcher's). */
__attribute__((noinline))
static int stream_rows(gfx_ctx_t *g, int fd, int ix, int iy, int iw,
                       int x0, int x1, int y0, int y1)
{
    uint16_t row[GFX_MAX_ROW_PX];
    size_t rb = (size_t)(x1 - x0) * 2;
    for (int y = y0; y < y1; y++) {
        off_t at = DR_HEADER_BYTES + ((off_t)(y - iy) * iw + (x0 - ix)) * 2;
        if (lseek(fd, at, SEEK_SET) < 0 || !read_full(fd, row, rb)) return -EIO;
        gfx_blit(g, x0, y, x1 - x0, 1, row);
    }
    return 0;
}

__attribute__((noinline))
int ui_wallpaper_blit(gfx_ctx_t *g, const char *path, int sw, int sh,
                      int rx, int ry, int rw, int rh, uint16_t bg)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) { gfx_rect(g, rx, ry, rw, rh, bg); return -ENOENT; }

    uint16_t hdr[DR_HEADER_BYTES / 2];
    if (!read_full(fd, hdr, sizeof hdr) || hdr[0] != DR_MAGIC ||
        hdr[3] != DR_FMT_RGB565 || !hdr[1] || !hdr[2] ||
        hdr[1] > GFX_MAX_ROW_PX) {
        close(fd);
        gfx_rect(g, rx, ry, rw, rh, bg);
        return -EINVAL;
    }

    int iw = hdr[1], ih = hdr[2];
    int ix = (sw - iw) / 2, iy = (sh - ih) / 2;
    int x0 = imax(rx, ix), x1 = imin(rx + rw, ix + iw);
    int y0 = imax(ry, iy), y1 = imin(ry + rh, iy + ih);
    if (x0 >= x1 || y0 >= y1) {
        close(fd);
        gfx_rect(g, rx, ry, rw, rh, bg);
        return 0;
    }

    fill(g, rx, ry, rw, y0 - ry, bg);
    fill(g, rx, y1, rw, ry + rh - y1, bg);
    fill(g, rx, y0, x0 - rx, y1 - y0, bg);
    fill(g, x1, y0, rx + rw - x1, y1 - y0, bg);

    int rc = stream_rows(g, fd, ix, iy, iw, x0, x1, y0, y1);
    close(fd);
    if (rc != 0) gfx_rect(g, rx, ry, rw, rh, bg);
    return rc;
}

int ui_wallpaper_draw(ui_t *ui, int x, int y, int w, int h)
{
    gfx_ctx_t *g = ui_gfx(ui);
    uint16_t bg = ui_theme(ui)->bg;
    char path[sizeof UI_WALLPAPER_DIR + UI_WALLPAPER_NAME_MAX];
    if (ui_wallpaper_path(path, sizeof path) != 0) {
        gfx_rect(g, x, y, w, h, bg);
        return -ENOENT;
    }
    return ui_wallpaper_blit(g, path, ui_screen_w(ui), ui_screen_h(ui),
                             x, y, w, h, bg);
}
