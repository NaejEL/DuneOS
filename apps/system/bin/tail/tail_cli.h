#pragma once

/*
 * tail's pure half: its flags, and where in a regular file the last N lines begin, so the
 * host suite runs the shipped code (tests/host/test_tail_cli.c).
 */

#include <stddef.h>
#include <stdint.h>

#define TAIL_EXIT_OK     0
#define TAIL_EXIT_FAIL   1
#define TAIL_EXIT_USAGE  1

#define TAIL_USAGE "usage: tail [-n N | -N] [-f] [FILE]"

/* A pipe is read through a ring of this many lines; a regular file has no limit. */
#define TAIL_PIPE_LINES 32

typedef struct {
    long        lines;   /* -n, default 10 */
    int         follow;
    const char *path;    /* NULL or "-": standard input */
} tail_args_t;

/* argv[0] is "tail". A first option made of digits only, -N, is -n N. Returns 0, or the offending flag character (0x01 when -n has no
 * number), after which `*bad_arg` is the text to quote. */
int tail_parse(int argc, char **argv, tail_args_t *a, const char **bad_arg);

typedef struct {
    /* Reads up to `len` bytes at `off`; returns how many, or -errno. */
    long (*read_at)(void *ctx, uint64_t off, char *buf, size_t len);
    void *ctx;
} tail_src_t;

/* The offset at which the last `lines` lines of a `size`-byte file begin (a final line with
 * no newline counts). 0 for a short file, `size` for lines == 0. -errno on a read error. */
int64_t tail_start(const tail_src_t *src, uint64_t size, long lines);

/* The refusal for a request a stream cannot honour, or NULL: -f with no FILE, and a -n above
 * the line ring (never capped silently). `is_stdin` is 0 for a FILE whose size is 0. */
const char *tail_stream_refusal(const tail_args_t *a, int is_stdin);

/* The refusal for a file whose size is 0, given what its first read returned: a regular file
 * that is empty (`first_read` <= 0) has nothing to print whatever -n says, so it is never
 * refused; one that answers with text is a pseudo file bound by the line ring. */
const char *tail_empty_file_refusal(const tail_args_t *a, long first_read);

#define TAIL_LINEW 128

/* The last `lines` (at most TAIL_PIPE_LINES) lines of a stream that cannot seek: standard
 * input, or a /proc file whose size is 0. Longer lines are cut at TAIL_LINEW - 1. */
typedef struct {
    char line[TAIL_LINEW];
    char ring[TAIL_PIPE_LINES][TAIL_LINEW];
    long lines;
    int  count, head, o;
} tail_ring_t;

void tail_ring_init(tail_ring_t *r, long lines);
void tail_ring_feed(tail_ring_t *r, const char *buf, size_t n);
/* Closes a last line with no newline, then emits the kept lines, each ended by '\n'. */
void tail_ring_emit(tail_ring_t *r, void (*out)(void *ctx, const char *s, size_t n), void *ctx);

/* The -f loop: copies what the file grows by, and nothing else (no banner), until stopped. */
typedef struct {
    long (*read_data)(void *ctx, char *buf, size_t len);   /* bytes, 0 when none yet */
    void (*write_out)(void *ctx, const char *buf, size_t n);
    int  (*stop_requested)(void *ctx);
    void (*idle)(void *ctx);
    void *ctx;
} tail_follow_io_t;

void tail_follow(const tail_follow_io_t *io);
