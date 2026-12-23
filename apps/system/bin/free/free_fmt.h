#pragma once

/*
 * free's pure half: its flags, the /proc/meminfo reader and procps's table, so the host
 * suite runs the shipped code (tests/host/test_free_fmt.c).
 *
 * Mem sums every RAM the board has (internal plus external when there is any), as Linux
 * counts all RAM. `available` is `free`, not a guess at what could be reclaimed; `shared`
 * and `buff/cache` are 0 because the kernel has neither. Swap is all zeros. The regions
 * a no-PSRAM board runs out of one at a time (largest block, code RAM, DMA, arena, exec
 * pool) are the DuneOS keys of /proc/meminfo, which `cat` shows.
 */

#include <stddef.h>
#include <stdint.h>

#define FREE_EXIT_OK     0
#define FREE_EXIT_USAGE  1

#define FREE_USAGE "usage: free [-b|-k|-m|-h]"

typedef struct {
    uint64_t total, free;   /* bytes */
} free_mem_t;

/* The text of /proc/meminfo: MemTotal and MemFree, plus ExtTotal and ExtFree when the
 * file has them (all in kB). Returns 0, or -1 when MemTotal or MemFree is missing. */
int free_parse_meminfo(const char *text, free_mem_t *mem);

typedef void (*free_say_fn)(const char *line, int is_error, void *ctx);

/* argv[0] is "free". Prints the three lines. FREE_EXIT_USAGE for an unknown flag or an
 * operand. */
int free_run(int argc, char **argv, const free_mem_t *mem, free_say_fn say, void *ctx);
