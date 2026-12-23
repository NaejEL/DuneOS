#pragma once

#include <stdint.h>
#include <time.h>

#include "lfs.h"

/*
 * lfs_stat() and a time_t attribute through lfs_getattr(), in a single walk of the path,
 * in the unmodified third_party/littlefs core (lfs_stat_attr.c compiles lfs.c itself and
 * adds this one function, which needs the core's static helpers).
 *
 * Returns what lfs_stat() returns. On success `*mtime` is the attribute, 0 where it is
 * shorter than a time_t, and -1 where lfs_getattr() would have failed.
 */
int duneos_lfs_stat_mtime(lfs_t *lfs, const char *path, struct lfs_info *info,
                          uint8_t type, time_t *mtime);
