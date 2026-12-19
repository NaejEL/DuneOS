#pragma once

/*
 * Pure half of `test_idle`: argument parsing and the chunking of the wait, so the
 * host suite runs the shipped code (tests/host/test_idle_cli.c).
 */

#include <stdint.h>

#define IDLE_DEFAULT_MS  30000u
#define IDLE_MAX_MS      3600000u
#define IDLE_CHUNK_MS    1000u

typedef enum { IDLE_SLEEP = 0, IDLE_RECV, IDLE_SELECT } idle_mode_t;

typedef struct {
    uint32_t    ms;
    idle_mode_t mode;
} idle_opts_t;

/* argv[0] is the command name. Returns 0, or -EINVAL for a bad duration, a bad mode or
 * an extra argument. */
int idle_parse(int argc, char **argv, idle_opts_t *out);

/* The next blocking call's timeout: at most IDLE_CHUNK_MS, never more than what is left. */
uint32_t idle_next_chunk(uint32_t remaining_ms);

extern const char IDLE_USAGE[];
