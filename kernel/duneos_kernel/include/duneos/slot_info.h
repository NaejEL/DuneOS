#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Snapshot of one supervisor slot, the row duneos_supervisor_list_slots() writes into an
 * array the APP owns. Its 76 B are frozen for ever: a row that grows overruns every buffer
 * built against the old layout. The one copy of the type: kernel, libdune and the shells all
 * include this header. New information goes in /proc or in a new export with its own row type.
 *
 * active=false is a service stopped by duneos_supervisor_stop_by_name(): it is not running,
 * and name/policy/restart_count are what it had when stopped. restart_policy holds a
 * duneos_restart_policy_t.
 */
typedef struct {
    char     name[64];          /* DUNEOS_APP_NAME_MAX */
    bool     active;
    int      restart_policy;
    uint32_t restart_count;
} duneos_slot_info_t;

_Static_assert(sizeof(duneos_slot_info_t) == 76 && offsetof(duneos_slot_info_t, name) == 0 &&
               offsetof(duneos_slot_info_t, active) == 64 &&
               offsetof(duneos_slot_info_t, restart_policy) == 68 &&
               offsetof(duneos_slot_info_t, restart_count) == 72,
               "duneos_slot_info_t is an ABI row: 76 B for ever");
