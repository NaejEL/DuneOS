#ifndef ICON_DR_H
#define ICON_DR_H

/* The .dr raster header and pixel order, written byte by byte so the host tool
 * and the device bin produce the same file whatever their endianness
 * (sdk/image/include/duneos/image.h is the format's definition). */

#include <stddef.h>
#include <stdint.h>

#define ICON_DR_MAGIC       0xD12Eu
#define ICON_DR_HEADER_SIZE 8

static inline void icon_dr_header(uint8_t *h, int w, int hgt)
{
    h[0] = (uint8_t)(ICON_DR_MAGIC & 0xffu);
    h[1] = (uint8_t)(ICON_DR_MAGIC >> 8);
    h[2] = (uint8_t)(w & 0xff);
    h[3] = (uint8_t)((w >> 8) & 0xff);
    h[4] = (uint8_t)(hgt & 0xff);
    h[5] = (uint8_t)((hgt >> 8) & 0xff);
    h[6] = 0;
    h[7] = 0;
}

static inline size_t icon_dr_size(int w, int hgt)
{
    return ICON_DR_HEADER_SIZE + (size_t)w * (size_t)hgt * 2u;
}

static inline void icon_dr_pixels(uint8_t *out, const uint16_t *px, int count)
{
    int i;
    for (i = 0; i < count; i++) {
        out[2 * i]     = (uint8_t)(px[i] & 0xffu);
        out[2 * i + 1] = (uint8_t)(px[i] >> 8);
    }
}

#endif
