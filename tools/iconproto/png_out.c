#include "png_out.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t s_crc_table[256];

static void crc_init(void)
{
    uint32_t n, k;
    for (n = 0; n < 256; n++) {
        uint32_t c = n;
        for (k = 0; k < 8; k++) c = (c & 1u) ? 0xedb88320u ^ (c >> 1) : c >> 1;
        s_crc_table[n] = c;
    }
}

static uint32_t crc_update(uint32_t crc, const uint8_t *p, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) crc = s_crc_table[(crc ^ p[i]) & 0xffu] ^ (crc >> 8);
    return crc;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)v;
}

static int chunk(FILE *f, const char *type, const uint8_t *data, size_t n)
{
    uint8_t hdr[8], tail[4];
    uint32_t crc;
    put32(hdr, (uint32_t)n);
    memcpy(hdr + 4, type, 4);
    crc = crc_update(0xffffffffu, hdr + 4, 4);
    crc = crc_update(crc, data, n) ^ 0xffffffffu;
    put32(tail, crc);
    return fwrite(hdr, 1, 8, f) == 8 && (n == 0 || fwrite(data, 1, n, f) == n)
           && fwrite(tail, 1, 4, f) == 4 ? 0 : -1;
}

int png_write_rgb(const char *path, int w, int h, const uint8_t *rgb)
{
    size_t row = (size_t)w * 3 + 1, raw = row * (size_t)h, pos, out_n, off = 0;
    uint8_t *raw_buf, *z, ihdr[13];
    uint32_t a = 1, b = 0;
    FILE *f;
    int y, rc = -1;

    crc_init();
    raw_buf = (uint8_t *)malloc(raw);
    z = (uint8_t *)malloc(raw + raw / 65535 * 5 + 64);
    if (!raw_buf || !z) { free(raw_buf); free(z); return -1; }
    for (y = 0; y < h; y++) {
        raw_buf[(size_t)y * row] = 0;
        memcpy(raw_buf + (size_t)y * row + 1, rgb + (size_t)y * (size_t)w * 3, (size_t)w * 3);
    }
    for (pos = 0; pos < raw; pos++) {
        a = (a + raw_buf[pos]) % 65521u;
        b = (b + a) % 65521u;
    }
    z[off++] = 0x78; z[off++] = 0x01;
    for (pos = 0; pos < raw || pos == 0;) {
        size_t n = raw - pos > 65535 ? 65535 : raw - pos;
        z[off++] = (pos + n >= raw) ? 1 : 0;
        z[off++] = (uint8_t)(n & 0xff); z[off++] = (uint8_t)(n >> 8);
        z[off++] = (uint8_t)(~n & 0xff); z[off++] = (uint8_t)((~n >> 8) & 0xff);
        memcpy(z + off, raw_buf + pos, n);
        off += n;
        pos += n;
        if (n == 0) break;
    }
    put32(z + off, (b << 16) | a);
    out_n = off + 4;

    put32(ihdr, (uint32_t)w); put32(ihdr + 4, (uint32_t)h);
    ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    f = fopen(path, "wb");
    if (f) {
        static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a };
        if (fwrite(sig, 1, 8, f) == 8 && chunk(f, "IHDR", ihdr, 13) == 0
            && chunk(f, "IDAT", z, out_n) == 0 && chunk(f, "IEND", NULL, 0) == 0)
            rc = 0;
        if (fclose(f) != 0) rc = -1;
    }
    free(raw_buf);
    free(z);
    return rc;
}
