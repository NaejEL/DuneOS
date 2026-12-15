#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/*
 * The bounded buffer between a foreground child's stdout and whoever drains it
 * — its parent, or the next stage of a streaming pipeline (SHELL-SPAWN-01,
 * ADR 059): one writer task, one reader task, each
 * call made under the lock the owner holds. Pure, so tests/host/test_stdout_relay.c
 * compiles the shipped source.
 */

#define DUNEOS_STDOUT_RELAY_CAP 512

typedef struct {
    uint16_t head;
    uint16_t len;
    char     buf[DUNEOS_STDOUT_RELAY_CAP];
} duneos_stdout_relay_t;

void duneos_stdout_relay_init(duneos_stdout_relay_t *r);

/* Bytes accepted (<= len), or -EAGAIN when the relay is full and a reader is
 * alive: nothing is lost, the caller retries once the reader has drained.
 * With no reader the bytes are dropped and the full length is reported. */
ssize_t duneos_stdout_relay_push(duneos_stdout_relay_t *r, const char *data,
                                 size_t len, bool reader_alive);

/* Copies up to `max` bytes out, in order; returns how many. */
size_t duneos_stdout_relay_pop(duneos_stdout_relay_t *r, char *out, size_t max);

/* A pipe reader's read: bytes out (> 0), 0 at end of stream (nothing buffered and
 * `writer_done`), -EAGAIN when nothing is buffered and the writer still runs. */
ssize_t duneos_stdout_relay_pull(duneos_stdout_relay_t *r, char *out, size_t max,
                                 bool writer_done);
