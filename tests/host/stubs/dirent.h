/*
 * Host stand-in for <dirent.h> as ESP-IDF's libc has it: DIR is a complete
 * struct whose two fields the VFS writes at the start of whatever opendir
 * returns. glibc's DIR is opaque, which would hide exactly that overwrite.
 */
#ifndef HOST_STUB_DIRENT_H
#define HOST_STUB_DIRENT_H

#include <sys/types.h>

typedef struct {
    int dd_vfs_idx;
    int dd_rsv;
} DIR;

struct dirent {
    ino_t         d_ino;
    unsigned char d_type;
    char          d_name[256];
};

#define DT_CHR 2
#define DT_DIR 4
#define DT_REG 8

#endif
