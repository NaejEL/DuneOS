#pragma once

#include <stdbool.h>
#include <stddef.h>

/*
 * The app arena's heap, behind one spin lock (TLSF-ARENA).
 *
 * A launch (any task: init, a shell, a handoff) and the supervisor's reap both
 * allocate from and free to it, on either core. A spin lock, not a mutex: the
 * reap must never wait on a lock that a task killed mid-section held, and a
 * stop is never delivered inside a spin lock section (ADR 060).
 *
 * `heap` is the `multi_heap_handle_t` of the block, opaque here. Before
 * duneos_arena_init() every call answers "no arena" (NULL / false).
 */

void   duneos_arena_init(void *heap);
bool   duneos_arena_present(void);
void  *duneos_arena_malloc(size_t size);
void  *duneos_arena_aligned_alloc(size_t align, size_t size);
void   duneos_arena_free(void *ptr);
bool   duneos_arena_info(size_t *largest, size_t *total);
