/*
 * The file-call ABI an app is built against (VFS-NATIVE-01 AC27). `struct dirent`,
 * `struct stat` and `fd_set` cross the API table as the libc lays them out, and the
 * native VFS builds them in its own backends (vfs_lfs.c, vfs_fat.c, vfs_dispatch.c)
 * where esp_vfs once did. A libc or toolchain change that moves a field fails the
 * kernel build here instead of an app reading a corrupt directory entry. Changing
 * any value below is an ABI break: bump DUNEOS_ABI_VERSION with it (abi.h). Nothing
 * here is code: the file compiles to nothing.
 */

#include <dirent.h>
#include <stddef.h>
#include <sys/select.h>
#include <sys/stat.h>

_Static_assert(sizeof(((struct dirent *)0)->d_name) == 256, "struct dirent.d_name size");
_Static_assert(offsetof(struct dirent, d_name) == 3, "struct dirent.d_name offset");
_Static_assert(sizeof(struct dirent) == 260, "struct dirent size");

_Static_assert(sizeof(struct stat) == 88, "struct stat size");
_Static_assert(offsetof(struct stat, st_mode) == 4, "struct stat.st_mode offset");
_Static_assert(offsetof(struct stat, st_size) == 16, "struct stat.st_size offset");
_Static_assert(offsetof(struct stat, st_mtime) == 40, "struct stat.st_mtime offset");

_Static_assert(sizeof(fd_set) == 8, "fd_set size (FD_SETSIZE 64 over 32-bit words)");
