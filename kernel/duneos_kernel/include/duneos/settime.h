#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <sys/time.h>

typedef bool (*duneos_settime_ptr_ok_fn)(const void *p, size_t len);
typedef int  (*duneos_settime_set_fn)(const struct timeval *tv);

/* The checks behind the exported settimeofday(): 0 on success, -1 with errno
 * EFAULT (pointer refused) or EINVAL (NULL tv, tv_usec outside 0..999999,
 * negative tv_sec). tz is ignored, as ESP-IDF does. */
int duneos_settime_apply(const struct timeval *tv, const void *tz,
                         duneos_settime_ptr_ok_fn ptr_ok,
                         duneos_settime_set_fn set);
