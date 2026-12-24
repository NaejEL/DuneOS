#include "tail_cli.h"

#include <string.h>

static int parse_count(const char *s, long *out)
{
    if (!*s) return -1;
    long v = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9' || v > 100000000L) return -1;
        v = v * 10 + (*s - '0');
    }
    *out = v;
    return 0;
}

int tail_parse(int argc, char **argv, tail_args_t *a, const char **bad_arg)
{
    a->lines = 10;
    a->follow = 0;
    a->path = NULL;
    int i = 1;
    for (; i < argc; i++) {
        const char *s = argv[i];
        if (s[0] != '-' || !s[1]) break;
        if (strcmp(s, "--") == 0) { i++; break; }
        if (i == 1 && parse_count(s + 1, &a->lines) == 0) continue;
        for (const char *f = s + 1; *f; f++) {
            if (*f == 'f') {
                a->follow = 1;
            } else if (*f == 'n') {
                const char *num = f[1] ? f + 1 : (i + 1 < argc ? argv[++i] : "");
                if (parse_count(num, &a->lines) != 0) {
                    *bad_arg = num;
                    return 1;
                }
                break;
            } else {
                *bad_arg = NULL;
                return *f;
            }
        }
    }
    if (i < argc) a->path = strcmp(argv[i], "-") == 0 ? NULL : argv[i];
    return 0;
}

int64_t tail_start(const tail_src_t *src, uint64_t size, long lines)
{
    if (lines <= 0) return (int64_t)size;
    if (size == 0) return 0;

    char buf[256];
    uint64_t pos = size;
    long seen = 0;
    int first = 1;
    while (pos > 0) {
        size_t len = pos > sizeof buf ? sizeof buf : (size_t)pos;
        pos -= len;
        long got = src->read_at(src->ctx, pos, buf, len);
        if (got < 0) return got;
        if ((size_t)got != len) return -5;
        for (size_t k = len; k > 0; k--) {
            if (buf[k - 1] != '\n') { first = 0; continue; }
            /* a newline ending the file closes the last line instead of starting one */
            if (first) { first = 0; continue; }
            if (++seen == lines) return (int64_t)(pos + k);
        }
    }
    return 0;
}

const char *tail_stream_refusal(const tail_args_t *a, int is_stdin)
{
    if (is_stdin && a->follow) return "-f needs a FILE";
    if (a->lines > TAIL_PIPE_LINES)
        return is_stdin ? "-n above 32 is not supported on standard input"
                        : "-n above 32 is not supported on a file with no size";
    return NULL;
}

const char *tail_empty_file_refusal(const tail_args_t *a, long first_read)
{
    return first_read > 0 ? tail_stream_refusal(a, 0) : NULL;
}

void tail_ring_init(tail_ring_t *r, long lines)
{
    r->lines = lines;
    r->count = r->head = r->o = 0;
}

static void ring_push(tail_ring_t *r)
{
    if (r->lines <= 0) return;
    r->line[r->o] = '\0';
    memcpy(r->ring[r->head], r->line, (size_t)r->o + 1);
    r->head = (r->head + 1) % (int)r->lines;
    if (r->count < r->lines) r->count++;
    r->o = 0;
}

void tail_ring_feed(tail_ring_t *r, const char *buf, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        char c = buf[i];
        if (c == '\r') continue;
        if (c != '\n') {
            if (r->o < TAIL_LINEW - 1) r->line[r->o++] = c;
            continue;
        }
        ring_push(r);
        r->o = 0;
    }
}

void tail_ring_emit(tail_ring_t *r, void (*out)(void *ctx, const char *s, size_t n), void *ctx)
{
    if (r->o > 0) ring_push(r);
    r->o = 0;
    int start = r->count < r->lines ? 0 : r->head;
    for (int i = 0; i < r->count; i++) {
        const char *s = r->ring[(start + i) % (int)r->lines];
        out(ctx, s, strlen(s));
        out(ctx, "\n", 1);
    }
}

void tail_follow(const tail_follow_io_t *io)
{
    char buf[128];
    for (;;) {
        long n = io->read_data(io->ctx, buf, sizeof buf);
        if (n > 0) io->write_out(io->ctx, buf, (size_t)n);
        if (io->stop_requested(io->ctx)) break;
        if (n <= 0) io->idle(io->ctx);
    }
}
