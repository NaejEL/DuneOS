#pragma once
#include <stdbool.h>

#include "duneos/vfs_backend.h"

/* The platform's: gives its memory to the heap (dheap_regions_add). Its start calls it before the first osal_mem_alloc();
 * false: the pieces do not fit the table, and the start must stop there. */
bool duneos_posix_heap_start(void);

/* The platform's answer to duneos_platform_console_backend(): /dev/console, written to
 * duneos_sys_console_write() and always at its end when read. */
extern const duneos_vfs_backend_t duneos_posix_console;

/* Before duneos_boot_run(): fds 0, 1 and 2 on /dev/console, so that no file the kernel or an app opens later
 * takes one of them. */
void duneos_posix_stdio_open(void);
