/*
 * The idle-RAM seam on a chip that has none (duneos/hal_heap_map.h): what every host suite that
 * compiles the boot core or vfs_tmp.c links.
 */
#include <errno.h>

#include "duneos/hal_heap_map.h"

void hal_heap_map_init(void) {}

int hal_heap_map_pool(void **base, size_t *size)
{
    (void)base; (void)size;
    return -ENOTSUP;
}

uint32_t hal_heap_map_added_caps(uintptr_t start)
{
    (void)start;
    return 0;
}

int hal_heap_map_report(char *buf, size_t cap)
{
    (void)buf; (void)cap;
    return 0;
}
