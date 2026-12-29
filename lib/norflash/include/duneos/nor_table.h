#pragma once

/*
 * The partition table of an ESP flash image, and the list of what may be written. Pure: no chip,
 * no SDK. The table is read once, at the first open; nothing here writes.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DUNEOS_NOR_SECTOR      4096u
#define DUNEOS_NOR_PAGE        256u
#define DUNEOS_NOR_PARTS_MAX   16u
#define DUNEOS_NOR_TABLE_BYTES 0xC00u

typedef struct {
    uint32_t at;
    uint32_t size;
    uint8_t  type;         /* 0 app, 1 data */
    uint8_t  subtype;
    bool     read_only;    /* the table's flag */
    char     label[17];
} duneos_nor_part_t;

typedef struct {
    duneos_nor_part_t part[DUNEOS_NOR_PARTS_MAX];
    unsigned          count;
} duneos_nor_table_t;

typedef void (*duneos_nor_md5_t)(const void *p, size_t n, uint8_t out[16]);

/* `raw` is the table's sector as it is in flash. -EILSEQ: no table there, or its MD5 is missing or
 * wrong; -EINVAL: an entry that is not on whole sectors, leaves the chip, or lies on another one or
 * on the table (`table_at`) and what is before it. `out` is then empty. */
int duneos_nor_table_parse(const uint8_t raw[DUNEOS_NOR_TABLE_BYTES], uint32_t table_at, uint32_t chip_bytes,
                           duneos_nor_md5_t md5, duneos_nor_table_t *out);

/* NULL when there is none. */
const duneos_nor_part_t *duneos_nor_table_find(const duneos_nor_table_t *t, uint8_t type, const char *label);

/* The running system's table (hal_flash.c), NULL when it was refused. */
const duneos_nor_table_t *duneos_hal_flash_table(void);

/* What may be programmed or erased: the data partitions of the table that are not read-only. */
typedef struct {
    uint32_t from[DUNEOS_NOR_PARTS_MAX];
    uint32_t to[DUNEOS_NOR_PARTS_MAX];     /* excluded */
    unsigned count;                        /* 0: nothing may be written */
} duneos_nor_writable_t;

void duneos_nor_writable_from(const duneos_nor_table_t *t, duneos_nor_writable_t *w);
