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

/*
 * LINUX-01: a child's fd 1 and fd 2 are drained apart (two relays), so the
 * console order of what it wrote would be lost. The order log keeps it: one
 * entry per run of consecutive bytes written to the same stream, in write
 * order, so a drain that follows it reaches the console exactly as the child
 * wrote it. Same locking contract as the relays: every call under the owner's
 * lock.
 */

#define DUNEOS_STDIO_ORDER_RUNS 16

typedef enum { DUNEOS_STDIO_OUT = 0, DUNEOS_STDIO_ERR = 1 } duneos_stdio_stream_t;

typedef struct {
    uint16_t run[DUNEOS_STDIO_ORDER_RUNS];   /* bit 15: stream; bits 0-14: byte count */
    uint8_t  head;
    uint8_t  cnt;
} duneos_stdio_order_t;

void duneos_stdio_order_init(duneos_stdio_order_t *o);

/* Like duneos_stdout_relay_push, and the push is logged in `o`. -EAGAIN also when
 * the log has no entry left for a new run (nothing is lost, the caller retries). */
ssize_t duneos_stdio_push(duneos_stdio_order_t *o, duneos_stdout_relay_t *relay,
                          duneos_stdio_stream_t stream, const char *data, size_t len,
                          bool reader_alive);

/* The next up to `max` bytes in write order, from `out_relay` or `err_relay`;
 * *stream tells which. 0 when nothing is buffered. */
size_t duneos_stdio_pop(duneos_stdio_order_t *o, duneos_stdout_relay_t *out_relay,
                        duneos_stdout_relay_t *err_relay, char *out, size_t max,
                        duneos_stdio_stream_t *stream);

typedef struct {
    void (*lock)(void *ctx);
    void (*unlock)(void *ctx);
    void (*emit)(duneos_stdio_stream_t stream, const char *data, size_t len, void *ctx);
    void *ctx;
} duneos_stdio_drain_ops_t;

/* Empties both relays in write order, 64 bytes at a time: each pop under
 * ops->lock, each emit outside it. The shipped drain of a foreground child. */
void duneos_stdio_drain(duneos_stdio_order_t *o, duneos_stdout_relay_t *out_relay,
                        duneos_stdout_relay_t *err_relay, const duneos_stdio_drain_ops_t *ops);
