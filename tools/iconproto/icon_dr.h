#ifndef ICON_DR_H
#define ICON_DR_H

/* The .dr raster header and pixel order, written byte by byte so the host tool
 * and the device bin produce the same file whatever their endianness
 * (sdk/image/include/duneos/image.h is the format's definition). */

#include <stddef.h>
#include <stdint.h>

#define ICON_DR_MAGIC       0xD12Eu
#define ICON_DR_HEADER_SIZE 8
#define ICON_DR_FMT_RGB565    0u
#define ICON_DR_FMT_RGB565_A4 1u   /* rows of pixels each followed by 4-bit alpha */

static inline void icon_dr_header_fmt(uint8_t *h, int w, int hgt, unsigned format)
{
    h[0] = (uint8_t)(ICON_DR_MAGIC & 0xffu);
    h[1] = (uint8_t)(ICON_DR_MAGIC >> 8);
    h[2] = (uint8_t)(w & 0xff);
    h[3] = (uint8_t)((w >> 8) & 0xff);
    h[4] = (uint8_t)(hgt & 0xff);
    h[5] = (uint8_t)((hgt >> 8) & 0xff);
    h[6] = (uint8_t)(format & 0xffu);
    h[7] = (uint8_t)(format >> 8);
}

static inline void icon_dr_header(uint8_t *h, int w, int hgt)
{
    icon_dr_header_fmt(h, w, hgt, ICON_DR_FMT_RGB565);
}

static inline size_t icon_dr_size(int w, int hgt)
{
    return ICON_DR_HEADER_SIZE + (size_t)w * (size_t)hgt * 2u;
}

/* A format 1 image: the header, then each row as `w` pixels and (w + 1) / 2 alpha
 * bytes. */
static inline size_t icon_dr_row_bytes_a4(int w)
{
    return (size_t)w * 2u + ((size_t)w + 1u) / 2u;
}

static inline size_t icon_dr_size_a4(int w, int hgt)
{
    return ICON_DR_HEADER_SIZE + icon_dr_row_bytes_a4(w) * (size_t)hgt;
}

static inline void icon_dr_pixels(uint8_t *out, const uint16_t *px, int count)
{
    int i;
    for (i = 0; i < count; i++) {
        out[2 * i]     = (uint8_t)(px[i] & 0xffu);
        out[2 * i + 1] = (uint8_t)(px[i] >> 8);
    }
}

/* One row of a format 1 image into `out` (icon_dr_row_bytes_a4(w) bytes). */
static inline void icon_dr_row_a4(uint8_t *out, const uint16_t *px,
                                  const uint8_t *alpha_row, int w)
{
    icon_dr_pixels(out, px, w);
    {
        int i, n = (w + 1) / 2;
        for (i = 0; i < n; i++) out[(size_t)w * 2u + (size_t)i] = alpha_row[i];
    }
}

#endif
