#include "duneos/fs_perm.h"
#include "duneos/abi.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <string.h>

#define DEV_PREFIX "/dev/"

static bool has_dotdot_component(const char *p)
{
    while (*p) {
        while (*p == '/') p++;
        const char *end = strchr(p, '/');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len == 2 && p[0] == '.' && p[1] == '.') return true;
        p += len;
    }
    return false;
}

static bool dev_exempt(const char *path)
{
    return path && strncmp(path, DEV_PREFIX, sizeof(DEV_PREFIX) - 1) == 0 &&
           !has_dotdot_component(path);
}

int duneos_fs_perm_check(uint32_t perms, duneos_fs_op_t op,
                         const char *path, int flags)
{
    if (perms & DUNEOS_PERM_FS_WRITE) return 0;

    switch (op) {
    case DUNEOS_FS_OP_OPEN:
        if (!(flags & (O_WRONLY | O_RDWR | O_CREAT | O_TRUNC | O_APPEND)))
            return 0;
        return dev_exempt(path) ? 0 : -EACCES;
    case DUNEOS_FS_OP_UNLINK:
    case DUNEOS_FS_OP_RENAME:
    case DUNEOS_FS_OP_MKDIR:
    case DUNEOS_FS_OP_RMDIR:
        return -EACCES;
    }
    return -EACCES;
}

const char *duneos_fs_op_name(duneos_fs_op_t op)
{
    switch (op) {
    case DUNEOS_FS_OP_OPEN:   return "open";
    case DUNEOS_FS_OP_UNLINK: return "unlink";
    case DUNEOS_FS_OP_RENAME: return "rename";
    case DUNEOS_FS_OP_MKDIR:  return "mkdir";
    case DUNEOS_FS_OP_RMDIR:  return "rmdir";
    }
    return "?";
}
