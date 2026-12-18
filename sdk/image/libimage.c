/*
 * libimage — DuneOS SDK raster loader.
 *
 * Single-file userspace library. Apps link this in by listing it under
 * `sources:` in their duneos.yaml:
 *
 *   sources:
 *     - $SDK/image/libimage.c
 *
 * No kernel calls beyond POSIX (open/read/close) and malloc.
 */

#include "duneos/image.h"
#include "duneos/gfx_blend.h"

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct __attribute__((packed)) {
    uint16_t magic;
    uint16_t width;
    uint16_t height;
    uint16_t format;
} dr_header_t;

static bool header_ok(const dr_header_t *h)
{
    return h->magic == DUNEOS_IMAGE_MAGIC &&
           (h->format == DUNEOS_IMAGE_FMT_RGB565 || h->format == DUNEOS_IMAGE_FMT_RGB565_A4) &&
           h->width != 0 && h->height != 0;
}

/* read() can return short; loop until n bytes or EOF/error. */
static ssize_t read_full(int fd, void *buf, size_t n)
{
    size_t got = 0;
    uint8_t *p = buf;
    while (got < n) {
        ssize_t r = read(fd, p + got, n - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    return (ssize_t)got;
}

int duneos_image_load_dr(const char *path, duneos_image_t *out)
{
    if (!path || !out) return -2;
    memset(out, 0, sizeof(*out));

    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;

    dr_header_t hdr;
    ssize_t hn = read_full(fd, &hdr, sizeof(hdr));
    if (hn != (ssize_t)sizeof(hdr) || !header_ok(&hdr)) { close(fd); return -2; }

    size_t npix = (size_t)hdr.width * (size_t)hdr.height;
    /* Guard against an overflow-crafted file: 2*npix must fit in size_t.
     * For RGB565 a width or height of 65535 is already > display-realistic. */
    if (npix > (SIZE_MAX / 2)) { close(fd); return -2; }
    size_t nbytes = npix * 2;
    bool has_alpha = hdr.format == DUNEOS_IMAGE_FMT_RGB565_A4;
    size_t astride = GFX_ALPHA_STRIDE(hdr.width);
    size_t abytes = has_alpha ? astride * hdr.height : 0;

    uint16_t *pix = malloc(nbytes);
    uint8_t *alpha = has_alpha ? malloc(abytes) : NULL;
    if (!pix || (has_alpha && !alpha)) { free(pix); free(alpha); close(fd); return -3; }

    bool ok = true;
    if (!has_alpha) {
        ok = read_full(fd, pix, nbytes) == (ssize_t)nbytes;
    } else {
        for (uint16_t y = 0; ok && y < hdr.height; y++) {
            size_t rb = (size_t)hdr.width * 2;
            ok = read_full(fd, pix + (size_t)y * hdr.width, rb) == (ssize_t)rb &&
                 read_full(fd, alpha + (size_t)y * astride, astride) == (ssize_t)astride;
        }
    }
    close(fd);
    if (!ok) { free(pix); free(alpha); return -4; }

    out->width  = hdr.width;
    out->height = hdr.height;
    out->format = hdr.format;
    out->pixels = pix;
    out->alpha  = alpha;
    return 0;
}

void duneos_image_free(duneos_image_t *img)
{
    if (!img) return;
    free(img->pixels);
    free(img->alpha);
    memset(img, 0, sizeof(*img));
}

int duneos_image_info_dr(const char *path, uint16_t *w, uint16_t *h)
{
    if (!path) return -2;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    dr_header_t hdr;
    ssize_t hn = read_full(fd, &hdr, sizeof(hdr));
    close(fd);
    if (hn != (ssize_t)sizeof(hdr) || !header_ok(&hdr)) return -2;
    if (w) *w = hdr.width;
    if (h) *h = hdr.height;
    return 0;
}

#define DR_BLIT_MAX_W 480   /* widest supported row; row buffer is on the stack */

int duneos_image_blit_dr(gfx_ctx_t *gfx, int x, int y, const char *path)
{
    return duneos_image_blit_dr_over(gfx, x, y, path, GFX_BLACK);
}

/* The file in blocks of this size from offset 0 when the heap lends one: whole,
 * aligned sectors that the card reads in one multi-block command into a DMA-able
 * buffer. Without it a row-sized read at offset 8 + n*stride straddles sectors
 * and costs one single-sector command each (2.8 ms on the CardPuter). */
#define DR_READ_BLOCK 4096

typedef struct {
    int      fd;
    uint8_t *blk;           /* NULL: read straight from the file */
    size_t   len, pos;
} dr_src_t;

static int src_take(dr_src_t *s, void *dst, size_t n)
{
    if (!s->blk) return read_full(s->fd, dst, n) == (ssize_t)n ? 0 : -1;
    uint8_t *d = dst;
    while (n) {
        if (s->pos == s->len) {
            ssize_t r = read_full(s->fd, s->blk, DR_READ_BLOCK);
            if (r <= 0) return -1;
            s->len = (size_t)r;
            s->pos = 0;
        }
        size_t k = s->len - s->pos < n ? s->len - s->pos : n;
        memcpy(d, s->blk + s->pos, k);
        s->pos += k;
        d += k;
        n -= k;
    }
    return 0;
}

static int blit_rows(gfx_ctx_t *gfx, int x, int y, dr_src_t *src, uint16_t under)
{
    dr_header_t hdr;
    if (src_take(src, &hdr, sizeof(hdr)) != 0 || !header_ok(&hdr) ||
        hdr.width > DR_BLIT_MAX_W)
        return -2;

    /* As many whole rows as the buffer holds per blit: on a streamed panel each
     * blit is a window command plus a write, so an icon drawn a row at a time
     * cost one SPI round per row. A file row is the pixels, then (format 1) its
     * alpha bytes; the pixels are packed together once flattened. */
    bool has_alpha = hdr.format == DUNEOS_IMAGE_FMT_RGB565_A4;
    uint16_t buf[DR_BLIT_MAX_W];
    size_t rb = (size_t)hdr.width * 2;
    size_t stride = rb + (has_alpha ? GFX_ALPHA_STRIDE(hdr.width) : 0);
    if (stride > sizeof(buf)) return -2;
    uint16_t per = (uint16_t)(sizeof(buf) / stride);
    uint8_t *b = (uint8_t *)buf;
    for (uint16_t ry = 0; ry < hdr.height; ry += per) {
        uint16_t k = hdr.height - ry < per ? hdr.height - ry : per;
        if (src_take(src, buf, stride * k) != 0) return -4;
        if (has_alpha) {
            /* Pixels first, to their 2-byte-aligned packed place; the move never
             * reaches this row's alpha bytes or the next row. */
            for (uint16_t r = 0; r < k; r++) {
                memmove(b + r * rb, b + r * stride, rb);
                gfx_flatten_row(buf + r * hdr.width, b + r * stride + rb, hdr.width, under);
            }
        }
        gfx_blit(gfx, x, y + ry, hdr.width, k, buf);
    }
    return 0;
}

int duneos_image_blit_dr_over(gfx_ctx_t *gfx, int x, int y, const char *path,
                              uint16_t under)
{
    if (!gfx || !path) return -2;
    dr_src_t src = { .fd = open(path, O_RDONLY) };
    if (src.fd < 0) return -1;
    src.blk = malloc(DR_READ_BLOCK);
    int rc = blit_rows(gfx, x, y, &src, under);
    free(src.blk);
    close(src.fd);
    return rc;
}
