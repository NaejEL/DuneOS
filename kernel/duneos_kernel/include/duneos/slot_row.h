#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/supervisor.h"

/* One slot as the list sees it. Kernel-only. */
typedef struct {
    const char             *name;
    bool                    active;
    duneos_restart_policy_t restart_policy;
    uint32_t                restart_count;
} duneos_slot_src_t;

/* Writes row `n` of a caller-owned array of `count` rows and returns the next index; a full
 * array is left alone. Fills every byte of the 76 B row the app declared, padding included,
 * and never a byte past it. */
static inline int duneos_slot_row_put(duneos_slot_info_t *out, int count, int n,
                                      const duneos_slot_src_t *src)
{
    if (n >= count) return n;
    duneos_slot_info_t *row = &out[n];
    for (size_t i = 0; i < sizeof(*row); i++) ((unsigned char *)row)[i] = 0;
    row->active         = src->active;
    row->restart_policy = src->restart_policy;
    row->restart_count  = src->restart_count;
    size_t k = 0;
    for (; k + 1 < sizeof(row->name) && src->name[k]; k++) row->name[k] = src->name[k];
    row->name[k] = '\0';
    return n + 1;
}
