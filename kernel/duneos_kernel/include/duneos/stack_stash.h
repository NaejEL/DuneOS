#pragma once

#include <stddef.h>

/*
 * SUP-03: the task stack a restarting service keeps across its relaunch.
 *
 * Freeing the stack and asking for it again after the new image has loaded is
 * not safe: the image's data pool is carved from the span the old instance left
 * and the remainder can be exactly stack-sized, which an aligned request cannot
 * be served from (the allocator needs room for the alignment gap). The request
 * then silently lands in the kernel heap. Holding the block through the relaunch
 * takes it out of the race.
 *
 * Pure: no ESP-IDF, no FreeRTOS, so tests/host/test_stack_stash.c compiles the
 * shipped source. Locking belongs to the caller.
 */

typedef struct {
    void  *ptr;
    size_t size;
} duneos_stack_stash_t;

/* Keeps `ptr`. Returns the block it displaced (NULL if none): the caller frees it. */
void *duneos_stack_stash_put(duneos_stack_stash_t *s, void *ptr, size_t size);

/* The kept block when it is exactly `size` bytes, else NULL (and it stays kept). */
void *duneos_stack_stash_take(duneos_stack_stash_t *s, size_t size);

/* The kept block whatever its size, or NULL: the caller frees it. */
void *duneos_stack_stash_drain(duneos_stack_stash_t *s);
