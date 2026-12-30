#pragma once

/*
 * One heap in one piece of memory: 4 bytes in front of a block, one table of 0.1 to 0.3 KB, a bounded number of
 * steps for every call. No lock and no idea of what the memory is good for: dheap_regions.h has both.
 *
 * The heap's own record and every word it keeps between the blocks are read and written 32 bits at a time, so the
 * memory may be one that takes nothing else (the ESP32's instruction RAM). Links are offsets from the record: the
 * layout is the same on the PC, where the tests run this very source.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Every block address is a multiple of this. 4 is what ESP-IDF's heap gives on its chips; no load of theirs
 * wants more. Stacks, DMA and vector buffers ask for theirs. GCC for Arm counts on 8 (its MALLOC_ABI_ALIGNMENT). */
#ifndef DHEAP_GRAIN
#ifdef __arm__
#define DHEAP_GRAIN 8u
#else
#define DHEAP_GRAIN 4u
#endif
#endif

#define DHEAP_OVERHEAD 4u              /* the word in front of a block */
#define DHEAP_MIN      12u             /* the smallest block: a free one holds three words */
#define DHEAP_MAX_SIZE 0x07FFFFFCu     /* a region is at most 128 MB */

/* A block up to this size is cut from the high end of the free block it comes from, a larger one from the low end:
 * the small ones that stay for ever then lie next to each other and not between two large ones. */
#define DHEAP_SMALL    1024u

/* Free blocks looked at by one allocation, at most (dheap.c, find()). */
#define DHEAP_STEPS_FIT   4u           /* among those that may be too small: the best of them is kept */
#define DHEAP_STEPS_ANY   2u           /* among those that are all large enough */
#define DHEAP_STEPS_LAST  8u           /* when nothing larger is left */
#define DHEAP_STEPS_MAX   (DHEAP_STEPS_FIT + DHEAP_STEPS_ANY + DHEAP_STEPS_LAST)

typedef struct dheap dheap_t;

typedef enum {
    DHEAP_OK = 0,
    DHEAP_NOT_A_BLOCK,                 /* no mark in front of the address */
    DHEAP_FREED_TWICE,
    DHEAP_OVERRUN,                     /* what follows the block was written over */
} dheap_error_t;

/*
 * DHEAP_DEBUG (a build of the whole image): 4 more bytes per block, which keep the size asked and find a write of one
 * byte past it, and a pattern in free memory, which finds a write after free. The pattern covers a free block's first
 * and last 1 KB, so that a free block of megabytes costs no more.
 */
#ifdef DHEAP_DEBUG
/* The word at `where`, in free memory, was written. The caller of the heap holds its lock. */
void dheap_written_after_free(const void *where);
#endif

/* `later` is memory that will be joined at the end (dheap_join): the table is sized for it. NULL when too small. */
dheap_t *dheap_init(void *start, size_t size, size_t later);

/* Gives [end of the heap, new_end) to the heap. The two pieces are one from then on. */
bool dheap_join(dheap_t *h, uintptr_t new_end);

/* `align`: a power of two. NULL when no free block fits or `size` is 0. */
void *dheap_alloc(dheap_t *h, size_t size, size_t align);

/* Without the lock of the heap. False: there is no block of that size, or another core is in the middle of a call that
 * has the only one off its list. dheap_alloc() has the last word. */
bool dheap_may_fit(const dheap_t *h, size_t size);

/* Changes nothing when it returns anything but DHEAP_OK. */
dheap_error_t dheap_free(dheap_t *h, void *p);

/* Makes the block `size` long without moving it; false: it cannot, and nothing changed. */
bool dheap_resize(dheap_t *h, void *p, size_t size);

/* What stands in front of `p`. */
dheap_error_t dheap_inspect(const dheap_t *h, const void *p);

size_t dheap_block_size(const void *p);         /* at least what was asked; exactly that with DHEAP_DEBUG */
size_t dheap_free_bytes(const dheap_t *h);      /* the words in front of the free blocks included */
size_t dheap_min_free(const dheap_t *h);        /* its lowest value ever */
size_t dheap_capacity(const dheap_t *h);        /* free bytes of the empty heap */
size_t dheap_largest(const dheap_t *h);         /* the largest block dheap_alloc() would serve */
size_t dheap_table_bytes(const dheap_t *h);     /* what the heap keeps for itself */

/* Reads every block and every list: for tests, debugging and the end of an app's pool. */
bool dheap_check(const dheap_t *h);
/* Block by block, in address order; ends when `each` returns false. */
void dheap_walk(const dheap_t *h, bool (*each)(void *p, size_t size, bool used, void *arg), void *arg);

#ifdef DHEAP_COUNT_STEPS
extern unsigned dheap_steps;           /* free blocks looked at since it was last cleared (tests) */
#endif

#ifdef __cplusplus
}
#endif
