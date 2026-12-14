#ifndef PNG_OUT_H
#define PNG_OUT_H

#include <stdint.h>

/* Writes an 8-bit RGB PNG with stored (uncompressed) deflate blocks: no zlib. */
int png_write_rgb(const char *path, int w, int h, const uint8_t *rgb);

#endif
