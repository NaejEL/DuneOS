#pragma once

/*
 * Pure half of `test_idle`: argument parsing and the chunking of the wait, so the
 * host suite runs the shipped code (tests/host/test_idle_cli.c).
 */

#include <stdint.h>

#define IDLE_DEFAULT_MS  30000u
#define IDLE_MAX_MS      3600000u
#define IDLE_CHUNK_MS    1000u
/* DUNEOS_CHILD_PER_PARENT: a parent holds at most this many live children. */
#define IDLE_MAX_CHILDREN 6u

typedef enum { IDLE_SLEEP = 0, IDLE_RECV, IDLE_SELECT, IDLE_SOCK, IDLE_SPAWN } idle_mode_t;

typedef struct {
    uint32_t    ms;
    idle_mode_t mode;
    uint32_t    children;   /* IDLE_SPAWN only */
} idle_opts_t;

/* argv[0] is the command name. Forms: [ms] [sleep|recv|select], `sock <ms>`,
 * `spawn <n> <ms>` (n in 1..IDLE_MAX_CHILDREN). Returns 0, or -EINVAL for a bad
 * duration, count or mode, or an extra argument. */
int idle_parse(int argc, char **argv, idle_opts_t *out);

/* The next blocking call's timeout: at most IDLE_CHUNK_MS, never more than what is left. */
uint32_t idle_next_chunk(uint32_t remaining_ms);

extern const char IDLE_USAGE[];
