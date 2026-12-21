#include "duneos/hal_exec_ram.h"

#include <errno.h>
#include <stdint.h>

#include "heap_memory_layout.h"
#include "soc/soc.h"

extern int _iram_end;

/* Reserved from the heap, not allocated from it: TLSF keeps a control block at a region's start
 * and rounds one allocation down to its bucket, which together cost the pool about 3 KB. */
SOC_RESERVE_MEMORY_REGION((intptr_t)&_iram_end, SOC_DIRAM_IRAM_LOW, duneos_exec_ram);

int hal_exec_ram_range(void **base, size_t *size)
{
    uintptr_t lo = ((uintptr_t)&_iram_end + 15u) & ~(uintptr_t)15u;
    if (lo >= (uintptr_t)SOC_DIRAM_IRAM_LOW) return -ENOTSUP;
    if (base) *base = (void *)lo;
    if (size) *size = (size_t)((uintptr_t)SOC_DIRAM_IRAM_LOW - lo);
    return 0;
}
