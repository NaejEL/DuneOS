#pragma once

/* FatFs's own interface. Its DIR is not <dirent.h>'s, so it is FF_DIR here. */
#define DIR FF_DIR
#include "ff.h"
#undef DIR

#include <stddef.h>

#include "duneos/sd_slot.h"

/* The drive FatFs calls "<number>:" for this medium, or -1 when both are taken. */
int  duneos_fat_drive_take(duneos_sd_medium_t *medium);
void duneos_fat_drive_give(int drive);

/* Zeroed memory for a structure of FatFs with the sector buffer at `buf_at` on a cache line: the
 * card's DMA then needs no copy. In PSRAM where the board has one. */
void *duneos_fat_alloc(size_t size, size_t buf_at);
void  duneos_fat_free(void *ptr, size_t buf_at);
