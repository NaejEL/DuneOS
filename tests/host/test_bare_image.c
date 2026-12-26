/* SCHED-02: the pure units of the RP2350 bare image — the formatter, the lock-free text log
 * and the console command parser. */
#include <stdarg.h>
#include <stdint.h>
#include <string.h>

#include "bare_cmd.h"
#include "bare_fmt.h"
#include "bare_log.h"
#include "tassert.h"

static size_t fmt(char *out, size_t cap, const char *f, ...)
{
    va_list ap;
    va_start(ap, f);
    size_t n = bare_vformat(out, cap, f, ap);
    va_end(ap);
    return n;
}

static void test_format(void)
{
    char b[64];
    fmt(b, sizeof b, "%s %d %u %x|%08x|%c%%", "a", -5, 7u, 255u, 0xbeefu, 'z');
    CHECK_STR(b, "a -5 7 ff|0000beef|z%");
    fmt(b, sizeof b, "%llx", (unsigned long long)0x1122334455667788ull);
    CHECK_STR(b, "1122334455667788");
    fmt(b, sizeof b, "%5d|%s", 42, (const char *)0);
    CHECK_STR(b, "   42|(null)");
    char small[6];
    fmt(small, sizeof small, "%s", "abcdefghij");
    CHECK_INT(strlen(small), 5);
}

static void test_log_reads_what_was_written(void)
{
    bare_log_reset();
    bare_log_reader_t r = {0};
    char buf[32];
    uint32_t lost = 9;
    bare_log_write("hello ", 6);
    bare_log_write("world", 5);
    CHECK_INT(bare_log_read(&r, buf, sizeof buf, &lost), 11);
    CHECK(memcmp(buf, "hello world", 11) == 0);
    CHECK_INT(lost, 0);
    CHECK_INT(bare_log_read(&r, buf, sizeof buf, &lost), 0);
}

static void test_a_slow_reader_skips_to_what_is_left_and_counts_the_loss(void)
{
    bare_log_reset();
    bare_log_reader_t r = {0};
    char chunk[100];
    memset(chunk, 'x', sizeof chunk);
    for (int i = 0; i < 200; i++)
        bare_log_write(chunk, sizeof chunk);
    char buf[256];
    uint32_t lost = 0;
    size_t n = bare_log_read(&r, buf, sizeof buf, &lost);
    CHECK_INT(n, 256);
    CHECK_INT(lost, 200 * 100 - BARE_LOG_SIZE);
    CHECK_INT(bare_log_head(), 20000);
}

static void test_a_reader_can_rewind_to_the_oldest_byte(void)
{
    bare_log_reset();
    bare_log_write("abc", 3);
    bare_log_reader_t r = {.pos = 3};
    CHECK_INT(bare_log_rewind(&r), 0);
    char buf[8];
    uint32_t lost;
    CHECK_INT(bare_log_read(&r, buf, sizeof buf, &lost), 3);
}

static bare_cmd_t run_line(const char *s)
{
    bare_cmd_state_t st = {0};
    for (; *s; s++)
        bare_cmd_feed(&st, *s);
    return bare_cmd_feed(&st, '\r');
}

static void test_commands(void)
{
    CHECK_INT(run_line("log"), BARE_CMD_LOG);
    CHECK_INT(run_line("  bootsel  "), BARE_CMD_BOOTSEL);
    CHECK_INT(run_line("fault"), BARE_CMD_FAULT_BAD_ADDRESS);
    CHECK_INT(run_line("fault illegal"), BARE_CMD_FAULT_ILLEGAL);
    CHECK_INT(run_line("fault hang"), BARE_CMD_FAULT_HANG);
    CHECK_INT(run_line("help"), BARE_CMD_HELP);
    CHECK_INT(run_line("reboot now"), BARE_CMD_UNKNOWN);
    CHECK_INT(run_line(""), BARE_CMD_NONE);
    CHECK_INT(run_line("lox\b\bog"), BARE_CMD_LOG);
    char longline[200];
    memset(longline, 'a', sizeof longline - 1);
    longline[sizeof longline - 1] = '\0';
    CHECK_INT(run_line(longline), BARE_CMD_UNKNOWN);
}

int main(void)
{
    test_format();
    test_log_reads_what_was_written();
    test_a_slow_reader_skips_to_what_is_left_and_counts_the_loss();
    test_a_reader_can_rewind_to_the_oldest_byte();
    test_commands();
    return t_report("test_bare_image");
}
