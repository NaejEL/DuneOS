#pragma once
/* The directory types <dirent.h> takes from the system. The kernel's VFS reads `dd_vfs_idx`. */
#include <stdint.h>
#include <sys/cdefs.h>
#include <sys/types.h>

struct dirent {
    ino_t   d_ino;
    uint8_t d_type;
    char    d_name[256];
};

typedef struct {
    uint16_t dd_vfs_idx;
    uint16_t dd_rsv;
} DIR;

#if __BSD_VISIBLE
#define MAXNAMLEN  255
#define DT_UNKNOWN 0
#define DT_REG     1
#define DT_DIR     2
#define DT_CHR     4
#define DT_BLK     6
#define DT_FIFO    8
#define DT_LNK     10
#define DT_SOCK    12
#endif
