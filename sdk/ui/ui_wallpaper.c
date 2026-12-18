/*
 * libui — the launcher wallpaper. See <duneos/ui_wallpaper.h>.
 */

#include "duneos/ui_wallpaper.h"
#include "duneos/ui_cache_cfg.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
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

/* The decoded picture, one screen of pixels, kept where the picture sits on the
 * screen so a repaint copies rows from RAM. NULL when ui_wallpaper_cache() had no
 * memory: the draw then streams from the card, as it always did. */
#ifndef UI_NO_PIXEL_CACHES
enum { PX_STALE = 0, PX_READY, PX_FAILED };
static uint16_t *s_px;
static bool      s_cache_tried;
static int       s_px_state;
static int       s_px_err;
static int       s_cache_w, s_cache_h;
#endif
static unsigned  s_opens;
/* The streamed draw's .dr size, read once instead of on every repaint. */
static int       s_geo_w, s_geo_h;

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
#ifndef UI_NO_PIXEL_CACHES
        s_px_state = PX_STALE;
#endif
        s_geo_w = s_geo_h = 0;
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
    uint16_t row[GFX_ROW_PIECE_PX];
#ifdef GFX_ROW_FITS_PIECE
    size_t rb = (size_t)(x1 - x0) * 2;
    for (int y = y0; y < y1; y++) {
        off_t at = DR_HEADER_BYTES + ((off_t)(y - iy) * iw + (x0 - ix)) * 2;
        if (lseek(fd, at, SEEK_SET) < 0 || !read_full(fd, row, rb)) return -EIO;
        gfx_blit(g, x0, y, x1 - x0, 1, row);
    }
#else
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x += GFX_ROW_PIECE_PX) {
            int n = imin(x1 - x, GFX_ROW_PIECE_PX);
            off_t at = DR_HEADER_BYTES + ((off_t)(y - iy) * iw + (x - ix)) * 2;
            if (lseek(fd, at, SEEK_SET) < 0 || !read_full(fd, row, (size_t)n * 2)) return -EIO;
            gfx_blit(g, x, y, n, 1, row);
        }
    }
#endif
    return 0;
}

static bool header_ok(const uint16_t hdr[DR_HEADER_BYTES / 2])
{
    return hdr[0] == DR_MAGIC && hdr[3] == DR_FMT_RGB565 && hdr[1] && hdr[2];
}

/* `geo_w`/`geo_h` hold the picture's size once known (> 0): the header is then
 * not read again, so a draw costs one read per row it paints. */
__attribute__((noinline))
static int blit_stream(gfx_ctx_t *g, const char *path, int sw, int sh,
                       int rx, int ry, int rw, int rh, uint16_t bg,
                       int *geo_w, int *geo_h)
{
    s_opens++;
    int fd = open(path, O_RDONLY);
    if (fd < 0) { gfx_rect(g, rx, ry, rw, rh, bg); return -ENOENT; }

    if (*geo_w <= 0) {
        uint16_t hdr[DR_HEADER_BYTES / 2];
#ifdef GFX_ROW_FITS_PIECE
        if (!read_full(fd, hdr, sizeof hdr) || !header_ok(hdr) ||
            hdr[1] > GFX_ROW_PIECE_PX) {
#else
        if (!read_full(fd, hdr, sizeof hdr) || !header_ok(hdr)) {
#endif
            close(fd);
            gfx_rect(g, rx, ry, rw, rh, bg);
            return -EINVAL;
        }
        *geo_w = hdr[1];
        *geo_h = hdr[2];
    }

    int iw = *geo_w, ih = *geo_h;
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

int ui_wallpaper_blit(gfx_ctx_t *g, const char *path, int sw, int sh,
                      int rx, int ry, int rw, int rh, uint16_t bg)
{
    int geo_w = 0, geo_h = 0;
    return blit_stream(g, path, sw, sh, rx, ry, rw, rh, bg, &geo_w, &geo_h);
}

#ifndef UI_NO_PIXEL_CACHES
int ui_wallpaper_cache(ui_t *ui)
{
    if (s_cache_tried) return s_px ? 0 : -ENOMEM;
    s_cache_tried = true;
    int w = ui_screen_w(ui), h = ui_screen_h(ui);
    if (w <= 0 || h <= 0) return -EINVAL;
    s_px = malloc((size_t)w * (size_t)h * sizeof(uint16_t));
    if (!s_px) return -ENOMEM;
    s_cache_w = w;
    s_cache_h = h;
    s_px_state = PX_STALE;
    return 0;
}

size_t ui_wallpaper_cache_bytes(void)
{
    return s_px ? (size_t)s_cache_w * (size_t)s_cache_h * sizeof(uint16_t) : 0;
}

#endif

unsigned ui_wallpaper_opens(void) { return s_opens; }

#ifndef UI_NO_PIXEL_CACHES
static int decode(const char *path)
{
    s_opens++;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -ENOENT;
    uint16_t hdr[DR_HEADER_BYTES / 2];
    if (!read_full(fd, hdr, sizeof hdr) || !header_ok(hdr) ||
        hdr[1] > s_cache_w || hdr[2] > s_cache_h) {
        close(fd);
        return -EINVAL;
    }
    int iw = hdr[1], ih = hdr[2];
    int ix = (s_cache_w - iw) / 2, iy = (s_cache_h - ih) / 2;
    s_geo_w = iw;
    s_geo_h = ih;
    for (int r = 0; r < ih; r++) {
        uint16_t *dst = s_px + (size_t)(iy + r) * s_cache_w + ix;
        if (!read_full(fd, dst, (size_t)iw * sizeof(uint16_t))) {
            close(fd);
            return -EIO;
        }
    }
    close(fd);
    return 0;
}

static void restore(gfx_ctx_t *g, int rx, int ry, int rw, int rh, uint16_t bg)
{
    int iw = s_geo_w, ih = s_geo_h;
    int ix = (s_cache_w - iw) / 2, iy = (s_cache_h - ih) / 2;
    int x0 = imax(rx, ix), x1 = imin(rx + rw, ix + iw);
    int y0 = imax(ry, iy), y1 = imin(ry + rh, iy + ih);
    if (x0 >= x1 || y0 >= y1) { gfx_rect(g, rx, ry, rw, rh, bg); return; }

    fill(g, rx, ry, rw, y0 - ry, bg);
    fill(g, rx, y1, rw, ry + rh - y1, bg);
    fill(g, rx, y0, x0 - rx, y1 - y0, bg);
    fill(g, x1, y0, rx + rw - x1, y1 - y0, bg);
    for (int y = y0; y < y1; y++)
        gfx_blit(g, x0, y, x1 - x0, 1, s_px + (size_t)y * s_cache_w + x0);
}

#endif

int ui_wallpaper_draw(ui_t *ui, int x, int y, int w, int h)
{
    gfx_ctx_t *g = ui_gfx(ui);
    uint16_t bg = ui_theme(ui)->bg;
    char path[sizeof UI_WALLPAPER_DIR + UI_WALLPAPER_NAME_MAX];
    if (ui_wallpaper_path(path, sizeof path) != 0) {
        gfx_rect(g, x, y, w, h, bg);
        return -ENOENT;
    }
    int sw = ui_screen_w(ui), sh = ui_screen_h(ui);
#ifdef UI_NO_PIXEL_CACHES
    return blit_stream(g, path, sw, sh, x, y, w, h, bg, &s_geo_w, &s_geo_h);
#else
    if (!s_px || sw != s_cache_w || sh != s_cache_h)
        return blit_stream(g, path, sw, sh, x, y, w, h, bg, &s_geo_w, &s_geo_h);

    if (s_px_state == PX_STALE) {
        s_px_err = decode(path);
        s_px_state = s_px_err == 0 ? PX_READY : PX_FAILED;
    }
    if (s_px_state == PX_FAILED) {
        gfx_rect(g, x, y, w, h, bg);
        return s_px_err;
    }
    restore(g, x, y, w, h, bg);
    return 0;
#endif
}
