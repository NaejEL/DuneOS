#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/hal_flash.h"
#include "duneos/vfs_backend.h"

/*
 * The native LittleFS backend (ADR 062, S4): the third_party/littlefs core over a
 * flash partition (hal_flash.h). ESP-IDF-free, so the host suite mounts real
 * images through it, with a file behind the HAL (tests/host/test_vfs_lfs.c).
 *
 * The geometry and the file attribute are exactly what the esp_littlefs component
 * ran with before S4, because the /data partition it wrote must mount unchanged:
 * 4096-byte blocks, 128-byte programs, a 512-byte cache, a 128-byte lookahead, 512
 * block cycles, name_max/file_max/attr_max left to the superblock (255, 2^31-1, 1022
 * on every image in the field), and a time_t modification time in attribute 't'.
 * Nothing here sets a disk version: a mount never writes, and the first write leaves
 * the superblock at the core's own version (2.1) whatever it found.
 *
 * The read size is not an on-flash property: the core uses it only to align and size
 * reads, and it is not in the superblock. It equals the cache (512), so a directory
 * scan costs a quarter of the flash reads it cost at 128, with the same buffers.
 */

#define DUNEOS_LFS_BLOCK_SIZE   4096u
#define DUNEOS_LFS_READ_SIZE    512u
#define DUNEOS_LFS_PROG_SIZE    128u
#define DUNEOS_LFS_CACHE_SIZE   512u
#define DUNEOS_LFS_LOOKAHEAD    128u
#define DUNEOS_LFS_BLOCK_CYCLES 512
#define DUNEOS_LFS_ATTR_MTIME   't'
#define DUNEOS_LFS_FILES_MAX    24

typedef struct duneos_lfs duneos_lfs_t;

/*
 * Mounts the medium. An unreadable one is formatted first when
 * `format_if_failed` is set. 0 or -errno; the LittleFS error of a failed mount is
 * the errno of its own kind (-EBADMSG for a corrupt superblock). The instance is
 * never freed: the mount table keeps pointing at it (duneos_lfs_destroy is for
 * tests).
 */
int  duneos_lfs_mount(const duneos_hal_flash_t *flash, bool format_if_failed,
                      duneos_lfs_t **out);
void duneos_lfs_unmount(duneos_lfs_t *fs);
void duneos_lfs_destroy(duneos_lfs_t *fs);

/* Bytes of the medium and bytes in use. -ENODEV when it is not mounted. */
int  duneos_lfs_info(duneos_lfs_t *fs, uint64_t *total, uint64_t *used);

/* The disk version in the superblock (0x0002000N), as the host suite checks it. */
int  duneos_lfs_disk_version(duneos_lfs_t *fs, uint32_t *version);

/* The mount-table entry: `ctx` is the duneos_lfs_t. */
extern const duneos_vfs_backend_t duneos_lfs_backend;

/* Called after each flash program or erase that completed. The supervisor sets it to its
 * progress mark, so a task inside a kernel section on this file system is seen to make
 * progress for the liveness bound. NULL (and nothing happens) until then and on the host. */
extern void (*duneos_lfs_progress_hook)(void);
