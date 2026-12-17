#pragma once

#include <stddef.h>
#include <stdint.h>

/*
 * POSIX-04: the environment a parent hands a child at spawn. The kernel keeps
 * none for a running app; `environ` is app data. The hand-off is one block of
 * "NAME=value" strings, each ended by a NUL, at most DUNEOS_ENV_MAX bytes
 * (the size of the argument block). Pure, so a host test drives the shipped
 * source.
 */

#define DUNEOS_ENV_MAX 512u

/* The strings of `envp` (a NULL-terminated array) as one block in `out`
 * (`cap` >= DUNEOS_ENV_MAX). 0 and *len; -EINVAL for an entry with no '=' or
 * a NULL string inside the array; -E2BIG when the block would pass
 * DUNEOS_ENV_MAX. An empty or NULL array is a block of 0 bytes. */
int duneos_env_encode(char *const *envp, uint8_t *out, size_t cap, size_t *len);

/* The strings of a block, in order, into `out` (at most `max`): they point into
 * `blk`. 0 and *count; -EINVAL (with *count 0) when the block is not a run of
 * complete "NAME=value" strings (a truncated block decodes to no entries),
 * -E2BIG when it holds more than `max`. */
int duneos_env_decode(const uint8_t *blk, size_t len, const char **out, size_t max,
                      size_t *count);

/* Most entries a block of DUNEOS_ENV_MAX bytes can hold ("a=" and its NUL). */
#define DUNEOS_ENV_MAX_ENTRIES (DUNEOS_ENV_MAX / 3u)
