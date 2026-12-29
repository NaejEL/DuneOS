#include "duneos/nor_table.h"

#include <errno.h>
#include <string.h>

#define ENTRY         32u
#define MAGIC         0x50AAu
#define MAGIC_MD5     0xEBEBu
#define TYPE_DATA     1u
#define FLAG_ENCRYPTED 1u
#define FLAG_READ_ONLY 2u

static uint32_t le32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static bool fits(const duneos_nor_part_t *p, uint32_t table_at, uint32_t chip_bytes, const duneos_nor_table_t *t)
{
    if (p->size == 0 || p->at % DUNEOS_NOR_SECTOR || p->size % DUNEOS_NOR_SECTOR) return false;
    if (p->at < table_at + DUNEOS_NOR_SECTOR || p->at >= chip_bytes || p->size > chip_bytes - p->at) return false;
    for (unsigned i = 0; i < t->count; i++) {
        const duneos_nor_part_t *o = &t->part[i];
        if (p->at < o->at + o->size && o->at < p->at + p->size) return false;
    }
    return true;
}

int duneos_nor_table_parse(const uint8_t raw[DUNEOS_NOR_TABLE_BYTES], uint32_t table_at, uint32_t chip_bytes,
                           duneos_nor_md5_t md5, duneos_nor_table_t *out)
{
    memset(out, 0, sizeof *out);
    duneos_nor_table_t t = { 0 };
    for (uint32_t off = 0; off + ENTRY <= DUNEOS_NOR_TABLE_BYTES; off += ENTRY) {
        const uint8_t *e = raw + off;
        uint32_t magic = e[0] | (uint32_t)e[1] << 8;
        if (magic == MAGIC_MD5) {
            uint8_t sum[16];
            md5(raw, off, sum);
            if (t.count == 0 || memcmp(sum, e + 16, sizeof sum) != 0) return -EILSEQ;
            *out = t;
            return 0;
        }
        if (magic != MAGIC) return -EILSEQ;
        uint32_t flags = le32(e + 28);
        duneos_nor_part_t p = {
            .type = e[2], .subtype = e[3], .at = le32(e + 4), .size = le32(e + 8),
            /* Written in clear, an encrypted partition would be lost. */
            .read_only = (flags & (FLAG_READ_ONLY | FLAG_ENCRYPTED)) != 0,
        };
        memcpy(p.label, e + 12, 16);
        if (t.count == DUNEOS_NOR_PARTS_MAX || !fits(&p, table_at, chip_bytes, &t)) return -EINVAL;
        t.part[t.count++] = p;
    }
    return -EILSEQ;
}

const duneos_nor_part_t *duneos_nor_table_find(const duneos_nor_table_t *t, uint8_t type, const char *label)
{
    for (unsigned i = 0; i < t->count; i++)
        if (t->part[i].type == type && strcmp(t->part[i].label, label) == 0) return &t->part[i];
    return NULL;
}

void duneos_nor_writable_from(const duneos_nor_table_t *t, duneos_nor_writable_t *w)
{
    memset(w, 0, sizeof *w);
    for (unsigned i = 0; i < t->count; i++) {
        const duneos_nor_part_t *p = &t->part[i];
        if (p->type != TYPE_DATA || p->read_only) continue;
        w->from[w->count] = p->at;
        w->to[w->count++] = p->at + p->size;
    }
}
