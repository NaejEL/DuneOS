#pragma once

/*
 * DuneOS SDK — icon pack: every image of one theme, at every displayed size, in one
 * file.
 *
 *   /sd/share/icons/<theme>/icons.pack
 *
 * A carousel move used to open one .dr per slot (about 18 ms each on the card, and a
 * redraw spans three sizes); with a pack it opens one file and seeks inside it. The
 * pack holds the very bytes of the per-file images (<duneos/image.h>, format 1), so
 * the same streamed blit draws both. dbt writes it beside the per-file images, which
 * stay the fallback for an image the pack lacks (what iconcache renders on the
 * device).
 *
 * Layout, little endian, written byte by byte:
 *   header  ICON_PACK_HEADER_SIZE bytes
 *     u32 magic   u16 version   u16 entry_size   u16 count   u16 reserved (0)
 *     u32 total_len (of the whole file)   u32 check (FNV-1a of the first 16
 *     header bytes, then the entry table)
 *   table   count entries of ICON_PACK_ENTRY_SIZE bytes, sorted by name (strcmp),
 *     then by size
 *     char name[ICON_PACK_NAME_LEN] (NUL padded)   u16 size   u16 reserved (0)
 *     u32 offset of the image
 *   data    each image icon_pack_dr_len(size) bytes, at an offset that is a multiple
 *     of ICON_PACK_ALIGN (zero padding between): the card reads whole 512-byte
 *     sectors, and a block that starts mid-sector costs three commands, not one.
 *     A reader goes by the offsets and ignores what lies between images.
 *
 * This header is the one definition: the device reader includes it and
 * tools/dbt/icons.py reads its constants from it.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct gfx_ctx gfx_ctx_t;

#define ICON_PACK_MAGIC        0x4B504944u   /* "DIPK" */
#define ICON_PACK_VERSION      1
#define ICON_PACK_HEADER_SIZE  20
#define ICON_PACK_NAME_LEN     32
#define ICON_PACK_ENTRY_SIZE   40
#define ICON_PACK_FILE         "icons.pack"
#define ICON_PACK_ALIGN        512

typedef struct {
    uint16_t version, entry_size, count;
    uint32_t total_len, check;
} icon_pack_hdr_t;

/* A format 1 image of size x size: 8-byte header, then size rows of size RGB565
 * pixels and (size + 1) / 2 alpha bytes. */
static inline uint32_t icon_pack_dr_len(unsigned size)
{
    return 8u + (size * 2u + (size + 1u) / 2u) * size;
}

static inline uint32_t icon_pack_get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static inline uint16_t icon_pack_get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static inline void icon_pack_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static inline void icon_pack_put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
}

#define ICON_PACK_CHECK_INIT 2166136261u

static inline uint32_t icon_pack_check_add(uint32_t h, const uint8_t *p, size_t n)
{
    while (n--) h = (h ^ *p++) * 16777619u;
    return h;
}

static inline void icon_pack_hdr_put(uint8_t *b, const icon_pack_hdr_t *h)
{
    icon_pack_put32(b, ICON_PACK_MAGIC);
    icon_pack_put16(b + 4, h->version);
    icon_pack_put16(b + 6, h->entry_size);
    icon_pack_put16(b + 8, h->count);
    icon_pack_put16(b + 10, 0);
    icon_pack_put32(b + 12, h->total_len);
    icon_pack_put32(b + 16, h->check);
}

/* 0 when the bytes are a header of this version, else -1. Neither the length nor
 * the table are looked at. */
static inline int icon_pack_hdr_get(const uint8_t *b, icon_pack_hdr_t *h)
{
    if (icon_pack_get32(b) != ICON_PACK_MAGIC) return -1;
    h->version    = icon_pack_get16(b + 4);
    h->entry_size = icon_pack_get16(b + 6);
    h->count      = icon_pack_get16(b + 8);
    h->total_len  = icon_pack_get32(b + 12);
    h->check      = icon_pack_get32(b + 16);
    return h->version == ICON_PACK_VERSION && h->entry_size == ICON_PACK_ENTRY_SIZE ? 0 : -1;
}

#ifdef __cplusplus
extern "C" {
#endif

/* Opens nothing itself: `fd` is an open pack, whose header and table are read.
 * Light check: magic, version, entry size and a file exactly as long as the header
 * says (full = false); full also checks the table against its check, strictly
 * ascending (name, size) and every image inside the file. 0, or -EINVAL / -EIO. */
int icon_pack_check(int fd, bool full, icon_pack_hdr_t *h);

/* Offset of the image `name` at `size` in a checked pack: 0, or -ENOENT. A name is
 * looked up by binary search in the file: no table is kept in RAM. */
int icon_pack_find(int fd, const icon_pack_hdr_t *h, const char *name, int size,
                   uint32_t *off);

/* A reference stands for an icon inside a pack where a path stands for a file:
 * "<pack path>#<size>:<name>". The pack stays open while a draw resolves and draws
 * its icons, so a redraw opens it once; the caller ends the session (the carousel
 * does at the end of a draw, the launcher where it forgets its resolutions: a new
 * theme is another pack). */

/* True when the pack of the reference is whole (checked in full) and holds the icon. */
bool icon_pack_has(const char *ref);

/* Packs opened since the process started, for a frame log. */
unsigned icon_pack_opens(void);

/* The carousel counts one file open per drawn path, a pack reference included; the
 * pack file is what was opened, once. icon_pack_blit takes the draw back off the
 * count of icon_pack_opens(), so a caller adding both reads the real number. */
void icon_pack_uncount(void);

/* libicon_pack_blit.c, with libimage.c. The signature of
 * duneos_image_blit_dr_over(): `ref` is a file path or a reference. A NULL ref
 * ends the session. */
int icon_pack_blit(gfx_ctx_t *gfx, int x, int y, const char *ref, uint16_t under);

/* An fd positioned at the image of `ref` (a file path opens that file), or -errno.
 * Release it with icon_pack_ref_done(). */
int icon_pack_ref_open(const char *ref, uint32_t *off);
void icon_pack_ref_done(int fd);

void icon_pack_end(void);

#ifdef __cplusplus
}
#endif
