#pragma once
/*
 * duneos/slot_life.h — who owns an app slot (ADR 060). The supervisor keeps a grow-only list of them.
 *
 *   free --take--> taken --run--> running --end--> reaping --give_back--> free
 *                    '------------- give_back: the launch failed ---------^
 *
 * A slot is free again only once its stack, pool and mailbox are: from `end` on nobody finds the app,
 * and nobody else may take the slot either. The count of running apps drops with `give_back`, so who
 * waits for it finds the memory returned. `stopped` is the record `service NAME start` launches again
 * from: such a slot is never taken by another app. Every call under the supervisor's lock.
 */
#include <stdbool.h>

typedef struct {
    bool active;     /* taken or running: the app is found by name, pid and task */
    bool reaping;
    bool stopped;
    bool counted;    /* in the count of running apps */
} duneos_slot_life_t;

bool duneos_slot_is_free(const duneos_slot_life_t *s);

/* False, and nothing done, when the slot is not free. */
bool duneos_slot_take(duneos_slot_life_t *s);

/* The launch cannot fail any more on its own memory; the task is about to be created. */
void duneos_slot_run(duneos_slot_life_t *s, int *running);

void duneos_slot_end(duneos_slot_life_t *s);

/* After a reap, or from a launch that failed, once everything the slot points to is freed. */
void duneos_slot_give_back(duneos_slot_life_t *s, int *running);
