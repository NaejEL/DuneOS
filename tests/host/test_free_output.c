/*
 * MAIN-FIX-02 E1 — the shipped apps/system/bin/free/free.c with six-digit values
 * in every field. Built with -fsanitize=address: a write() that reads past the
 * stack buffer the line was formatted into is an ASan report, and every write
 * must be exactly one complete line.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <stdlib.h>

#include "duneos/ambient.h"
#include "duneos/meminfo.h"
#include "tassert.h"

#define write t_write
#define open  t_open
#define read  t_read
#define close t_close
#define app_main free_app_main

static ssize_t t_write(int fd, const void *buf, size_t n);
static int     t_open(const char *path, int flags, ...);
static ssize_t t_read(int fd, void *buf, size_t n);
static int     t_close(int fd);

/* free reads its arguments (LINUX-01): no case here reaches a usage error. */
void duneos_exit(int code)
{
    fprintf(stderr, "free exited with %d\n", code);
    exit(code ? code : 1);
}

#include "../../apps/system/bin/free/free.c"
#include "../../apps/system/bin/free/free_netmem.c"

#undef write
#undef open
#undef read
#undef close

#define MAX_WRITES 32
static char   s_chunk[MAX_WRITES][512];
static size_t s_len[MAX_WRITES];
static int    s_writes;

static duneos_meminfo_t     s_mi;
static duneos_exec_split_t  s_es;
static int                  s_meminfo_rc;
static int                  s_have_stack;

static ssize_t t_write(int fd, const void *buf, size_t n)
{
    (void)fd;
    if (s_writes < MAX_WRITES && n < sizeof(s_chunk[0])) {
        memcpy(s_chunk[s_writes], buf, n);
        s_chunk[s_writes][n] = '\0';
        s_len[s_writes] = n;
    }
    s_writes++;
    return (ssize_t)n;
}

static int t_open(const char *path, int flags, ...)
{
    (void)flags;
    if (s_have_stack && strcmp(path, AMBIENT_STACK_PATH) == 0) return 77;
    errno = ENOENT;
    return -1;
}

static ssize_t t_read(int fd, void *buf, size_t n)
{
    (void)fd;
    ambient_stack_t st = { .total = 4096, .peak = 3000 };
    if (n < sizeof(st)) return -1;
    memcpy(buf, &st, sizeof(st));
    return (ssize_t)sizeof(st);
}

static int t_close(int fd) { (void)fd; return 0; }

int duneos_meminfo(duneos_meminfo_t *out)
{
    if (s_meminfo_rc) return s_meminfo_rc;
    *out = s_mi;
    return 0;
}

int duneos_meminfo_exec_split(duneos_exec_split_t *out)
{
    *out = s_es;
    return 0;
}

int esp_get_free_heap_size(void) { return 123456; }

static void reset(void)
{
    memset(&s_mi, 0, sizeof(s_mi));
    memset(&s_es, 0, sizeof(s_es));
    s_writes = 0;
    s_meminfo_rc = 0;
    s_have_stack = 0;
}

static void fill_six_digits(void)
{
    s_mi.internal_total       = 900001;
    s_mi.internal_free        = 300002;
    s_mi.internal_largest     = 200003;
    s_mi.internal_min_free    = 100004;
    s_mi.exec_free            = 400005;
    s_mi.exec_largest         = 400006;
    s_mi.dma_free             = 500007;
    s_mi.dma_largest          = 500008;
    s_mi.exec_pool_size       = 600100;
    s_mi.exec_pool_used       = 500200;
    s_mi.arena_size           = 700001;
    s_mi.arena_free           = 150002;
    s_mi.arena_largest        = 150003;
    s_mi.internal_entry_free  = 700005;
    s_mi.internal_kernel_free = 500006;
    s_es.iram_size            = 100300;
    s_es.iram_used            = 100100;
}

static void check_writes(const char *const *want, int n)
{
    CHECK_INT(s_writes, n);
    for (int i = 0; i < n && i < s_writes && i < MAX_WRITES; i++) {
        CHECK_STR(s_chunk[i], want[i]);
        CHECK_INT(s_len[i], strlen(want[i]));
    }
}

static void test_every_line_is_complete_with_six_digit_values(void)
{
    static const char *const want[] = {
        "boot stack  peak   3000  of   4096  (1096 free)\r\n",
        "INTERNAL  total 900001  used 599999  free 300002\r\n",
        "          largest 200003  low-water 100004\r\n",
        "EXEC      free 400005  largest 400006\r\n",
        "DMA       free 500007  largest 500008\r\n",
        "exec pool 500200 / 600100 used  (iram-only 100100 / 100300, dram 400100 / 499800)\r\n",
        "--- consumed by ---\r\n"
        "IDF/startup   199996\r\n"
        "DuneOS kernel 199999  (incl 499800 exec pool in 8-bit RAM)\r\n"
        "services      200004  (apps + WiFi)\r\n",
        "arena     free 150002  largest 150003  (size 700001)\r\n",
    };
    reset();
    fill_six_digits();
    s_have_stack = 1;
    free_app_main();
    check_writes(want, (int)(sizeof(want) / sizeof(want[0])));
}

static void test_psram_line(void)
{
    reset();
    fill_six_digits();
    s_mi.psram_total   = 999999;
    s_mi.psram_free    = 888888;
    s_mi.psram_largest = 777777;
    free_app_main();
    CHECK_INT(s_writes, 8);
    CHECK_STR(s_chunk[4], "PSRAM     total 999999  free 888888  largest 777777\r\n");
}

static void test_no_meminfo_falls_back_to_the_heap_line(void)
{
    static const char *const want[] = { "free heap: 123456 bytes\r\n" };
    reset();
    s_meminfo_rc = -1;
    free_app_main();
    check_writes(want, 1);
}

int main(void)
{
    test_every_line_is_complete_with_six_digit_values();
    test_psram_line();
    test_no_meminfo_falls_back_to_the_heap_line();
    return t_report("test_free_output");
}
