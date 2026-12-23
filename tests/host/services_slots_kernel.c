/* The kernel side of test_services_slots: rows written with the kernel's own header and
 * row writer, in a file of its own so the bin under test keeps its own view of the type. */
#include <stdio.h>

#include "duneos/slot_row.h"

int    k_apps;
size_t k_row_size(void) { return sizeof(duneos_slot_info_t); }

int duneos_supervisor_list_slots(duneos_slot_info_t *out, int count)
{
    int n = 0;
    for (int i = 0; i < k_apps; i++) {
        char name[32];
        snprintf(name, sizeof(name), "app%d", i);
        const duneos_slot_src_t src = {
            .name = name, .active = i % 2 == 0,
            .restart_policy = (duneos_restart_policy_t)(i % 3), .restart_count = 1000u + (uint32_t)i,
        };
        n = duneos_slot_row_put(out, count, n, &src);
    }
    return n;
}
