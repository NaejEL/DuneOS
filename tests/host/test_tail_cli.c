#include "tassert.h"
#include "tail_cli.h"

#include <string.h>

static char g_out[8192];
static size_t g_outn;

static void sink(void *ctx, const char *s, size_t n)
{
    (void)ctx;
    memcpy(g_out + g_outn, s, n);
    g_outn += n;
    g_out[g_outn] = 0;
}

static const char *g_grow;
static int g_polls;

static long grow_read(void *ctx, char *buf, size_t len)
{
    (void)ctx;
    if (!g_grow) return 0;
    size_t n = strlen(g_grow);
    if (n > len) n = len;
    memcpy(buf, g_grow, n);
    g_grow = NULL;
    return (long)n;
}

static int grow_stop(void *ctx)
{
    (void)ctx;
    return ++g_polls >= 2;
}

static void grow_idle(void *ctx) { (void)ctx; }

static tail_ring_t g_ring;

static void run_stream(const char *text, long lines)
{
    g_outn = 0;
    g_out[0] = 0;
    tail_ring_init(&g_ring, lines);
    tail_ring_feed(&g_ring, text, strlen(text));
    tail_ring_emit(&g_ring, sink, NULL);
}

static const char *g_text;

static long rd(void *ctx, uint64_t off, char *buf, size_t len)
{
    (void)ctx;
    memcpy(buf, g_text + off, len);
    return (long)len;
}

static int64_t start(const char *text, long lines)
{
    g_text = text;
    tail_src_t src = { rd, NULL };
    return tail_start(&src, strlen(text), lines);
}

int main(void)
{
    tail_args_t a;
    const char *bad = NULL;

    char *p0[] = { "tail" };
    CHECK_INT(tail_parse(1, p0, &a, &bad), 0);
    CHECK_INT(a.lines, 10);
    CHECK(a.path == NULL && !a.follow);

    char *p1[] = { "tail", "-n", "3", "-f", "log" };
    CHECK_INT(tail_parse(5, p1, &a, &bad), 0);
    CHECK_INT(a.lines, 3);
    CHECK(a.follow);
    CHECK_STR(a.path, "log");

    char *p2[] = { "tail", "-n5", "-" };
    CHECK_INT(tail_parse(3, p2, &a, &bad), 0);
    CHECK_INT(a.lines, 5);
    CHECK(a.path == NULL);

    char *p3[] = { "tail", "-n", "x" };
    CHECK_INT(tail_parse(3, p3, &a, &bad), 1);
    CHECK_STR(bad, "x");

    char *p4[] = { "tail", "-q" };
    CHECK_INT(tail_parse(2, p4, &a, &bad), 'q');

    char *p5[] = { "tail", "-n", "0", "f" };
    CHECK_INT(tail_parse(4, p5, &a, &bad), 0);
    CHECK_INT(a.lines, 0);

    CHECK_INT(start("a\nb\nc\n", 1), 4);
    CHECK_INT(start("a\nb\nc\n", 2), 2);
    CHECK_INT(start("a\nb\nc\n", 3), 0);
    CHECK_INT(start("a\nb\nc\n", 99), 0);
    CHECK_INT(start("a\nb\nc", 1), 4);
    CHECK_INT(start("a\nb\nc\n", 0), 6);
    CHECK_INT(start("", 3), 0);

    static char big[40001];
    for (int i = 0; i < 4000; i++) memcpy(big + i * 10, "123456789\n", 10);
    CHECK_INT(start(big, 100), 39000);
    CHECK_INT(start(big, 4000), 0);

    /* standard input: no FILE reads the stream, the last lines come out */
    char *s0[] = { "tail" };
    CHECK_INT(tail_parse(1, s0, &a, &bad), 0);
    CHECK(a.path == NULL);
    CHECK(tail_stream_refusal(&a, 1) == NULL);
    run_stream("1\n2\n3\n4\n", 2);
    CHECK_STR(g_out, "3\n4\n");
    run_stream("1\n2\npartial", 2);
    CHECK_STR(g_out, "2\npartial\n");
    run_stream("1\n2\n", 0);
    CHECK_INT(g_outn, 0);

    /* -n 1000 on standard input: refused with a message, never capped */
    char *s1[] = { "tail", "-n", "1000" };
    CHECK_INT(tail_parse(3, s1, &a, &bad), 0);
    CHECK_INT(a.lines, 1000);
    const char *why = tail_stream_refusal(&a, 1);
    CHECK(why != NULL && strstr(why, "not supported") != NULL);
    CHECK(tail_stream_refusal(&a, 0) != NULL);
    CHECK_INT(TAIL_EXIT_FAIL, 1);

    /* a pseudo file of size 0 keeps the last lines in the ring too */
    char *s2[] = { "tail", "-n", "32", "/proc/x" };
    CHECK_INT(tail_parse(4, s2, &a, &bad), 0);
    CHECK(tail_stream_refusal(&a, 0) == NULL);

    /* an empty regular file is never refused, a size-0 file with text still is */
    char *s4[] = { "tail", "-n", "1000", "/tmp/empty" };
    CHECK_INT(tail_parse(4, s4, &a, &bad), 0);
    CHECK(tail_empty_file_refusal(&a, 0) == NULL);
    CHECK(tail_empty_file_refusal(&a, -5) == NULL);
    CHECK(tail_empty_file_refusal(&a, 10) != NULL);
    CHECK(tail_empty_file_refusal(&a, 10) == tail_stream_refusal(&a, 0));
    CHECK(tail_parse(4, s2, &a, &bad) == 0 && tail_empty_file_refusal(&a, 10) == NULL);

    /* -f on standard input is refused */
    char *s3[] = { "tail", "-f" };
    CHECK_INT(tail_parse(2, s3, &a, &bad), 0);
    why = tail_stream_refusal(&a, 1);
    CHECK(why != NULL && strstr(why, "-f") != NULL);

    /* -f copies what the file grows by and prints no banner */
    g_outn = 0;
    g_out[0] = 0;
    g_grow = "new line\n";
    g_polls = 0;
    tail_follow_io_t io = { grow_read, sink, grow_stop, grow_idle, NULL };
    tail_follow(&io);
    CHECK_STR(g_out, "new line\n");

    return t_report("test_tail_cli");
}
