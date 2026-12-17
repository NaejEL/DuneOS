#pragma once

#include <stdint.h>
#include <sys/stat.h>

/* Private to src/vfs/: the FatFS-to-POSIX translations of the FAT backend, kept
 * apart from the volume so the host suite runs them (tests/host/test_vfs_fat_map.c). */

/* -errno of a FRESULT, as esp_vfs_fat reported it. 0 for FR_OK. */
int duneos_fat_errno(int fresult);

/* The FA_* mode of an open(2) flags word. O_APPEND is the slot's business: FA_OPEN_APPEND
 * jumps to the end once, O_APPEND before every write. */
unsigned duneos_fat_open_mode(int oflags);

/* A file or directory as stat reports it: everything permitted, the FAT date and
 * time read as local time (mktime), no access or change time. */
void duneos_fat_fill_stat(struct stat *st, uint64_t size, unsigned attrib,
                          unsigned fdate, unsigned ftime);

/* An open file: the size, no time. */
void duneos_fat_fill_stat_open(struct stat *st, uint64_t size);

/* The drive root, which f_stat cannot describe. */
void duneos_fat_fill_stat_root(struct stat *st);

/* The cluster size FORMAT asks f_mkfs for: `requested`, at least one sector and at
 * most 128 sectors. */
uint32_t duneos_fat_alloc_unit(uint32_t sector_size, uint32_t requested);
