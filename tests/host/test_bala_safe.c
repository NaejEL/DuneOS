/*
 * test_bala_safe.c — bala_safe (apps/system/bala_safe/bala_safe_core.c): with no base it
 * probes once and writes nothing; with one it zeroes the motors and logs it. The base
 * protocol is the shipped libm5bala over a fake SMBus.
 */
#include "bala_safe_core.h"
#include "duneos/m5bala.h"
#include "tassert.h"

#include <errno.h>
#include <stdint.h>
#include <string.h>

static struct {
    int reads, writes, nonzero_writes;
    int read_rc;
    int fail_writes;
    uint8_t reply[4];
} g;

static char s_logs[4][96];
static int s_nlogs;

int smbus_write_i2c_block(int fd, uint8_t addr, uint8_t command, const uint8_t *buf, uint8_t len)
{
    (void)fd; (void)addr; (void)command;
    g.writes++;
    for (int i = 0; i < len; i++)
        if (buf[i]) g.nonzero_writes++;
    return g.writes <= g.fail_writes ? -EIO : 0;
}

int smbus_read_i2c_block(int fd, uint8_t addr, uint8_t command, uint8_t *buf, uint8_t len)
{
    (void)fd; (void)addr; (void)command;
    g.reads++;
    if (g.read_rc < 0) return g.read_rc;
    memcpy(buf, g.reply, len);
    return len;
}

int smbus_read_byte_data(int fd, uint8_t addr, uint8_t command)
{
    (void)fd; (void)addr; (void)command;
    return -ENOTSUP;
}

int smbus_write_byte_data(int fd, uint8_t addr, uint8_t command, uint8_t value)
{
    (void)fd; (void)addr; (void)command; (void)value;
    return -ENOTSUP;
}

static void log_line(const char *line)
{
    if (s_nlogs < 4) strncpy(s_logs[s_nlogs++], line, sizeof(s_logs[0]) - 1);
}

static void reset(void)
{
    memset(&g, 0, sizeof(g));
    memset(s_logs, 0, sizeof(s_logs));
    s_nlogs = 0;
}

static void test_no_base_is_probed_again_then_zero_is_tried_and_stays_silent(void)
{
    reset();
    g.read_rc = -ENXIO;
    g.fail_writes = 99;
    CHECK_INT(bala_safe_run_fd(5, log_line), 0);
    CHECK_INT(g.reads, BALA_SAFE_PROBES);
    CHECK_INT(g.nonzero_writes, 0);
    CHECK_INT(s_nlogs, 0);
}

static void test_a_probe_that_fails_still_lets_the_zero_through(void)
{
    reset();
    g.read_rc = -EIO;
    CHECK_INT(bala_safe_run_fd(5, log_line), 0);
    CHECK_INT(g.reads, BALA_SAFE_PROBES);
    CHECK_INT(g.writes, 1);
    CHECK_INT(g.nonzero_writes, 0);
    CHECK_STR(s_logs[0], "bala_safe: base zeroed");
}

static void test_a_base_is_zeroed_and_logged(void)
{
    reset();
    CHECK_INT(bala_safe_run_fd(5, log_line), 0);
    CHECK_INT(g.writes, 1);
    CHECK_INT(g.nonzero_writes, 0);
    CHECK_INT(s_nlogs, 1);
    CHECK_STR(s_logs[0], "bala_safe: base zeroed");
}

static void test_a_base_answering_garbage_is_still_zeroed(void)
{
    reset();
    memset(g.reply, 0xFF, 4);
    CHECK_INT(bala_safe_run_fd(5, log_line), 0);
    CHECK_INT(g.writes, 1);
    CHECK_STR(s_logs[0], "bala_safe: base zeroed");
}

static void test_a_flaky_write_is_retried(void)
{
    reset();
    g.fail_writes = 2;
    CHECK_INT(bala_safe_run_fd(5, log_line), 0);
    CHECK_INT(g.writes, 3);
    CHECK_INT(g.nonzero_writes, 0);
    CHECK_STR(s_logs[0], "bala_safe: base zeroed");
}

static void test_a_base_that_cannot_be_zeroed_is_reported(void)
{
    reset();
    g.fail_writes = 99;
    CHECK_INT(bala_safe_run_fd(5, log_line), 1);
    CHECK_INT(g.writes, 3);
    CHECK_INT(s_nlogs, 1);
    CHECK(strstr(s_logs[0], "did not stop") != NULL);
}

static int s_blank_calls, s_blank_rc, s_writes_at_blank, s_reads_at_blank;

static int fake_blank(void)
{
    s_blank_calls++;
    s_writes_at_blank = g.writes;
    s_reads_at_blank = g.reads;
    return s_blank_rc;
}

static void reset_blank(int rc)
{
    reset();
    s_blank_calls = s_writes_at_blank = s_reads_at_blank = 0;
    s_blank_rc = rc;
}

static void test_the_strip_is_blanked_after_the_base_is_zeroed(void)
{
    reset_blank(0);
    CHECK_INT(bala_safe_run_blank(5, log_line, fake_blank), 0);
    CHECK_INT(s_blank_calls, 1);
    CHECK_INT(s_writes_at_blank, 1);
    CHECK_INT(s_nlogs, 1);
    CHECK_STR(s_logs[0], "bala_safe: base zeroed");
}

static void test_the_strip_is_blanked_with_no_base_or_no_bus(void)
{
    reset_blank(0);
    g.read_rc = -ENXIO;
    CHECK_INT(bala_safe_run_blank(5, log_line, fake_blank), 0);
    CHECK_INT(s_blank_calls, 1);
    CHECK_INT(s_reads_at_blank, BALA_SAFE_PROBES);
    CHECK_INT(g.nonzero_writes, 0);

    reset_blank(0);
    CHECK_INT(bala_safe_run_blank(-1, log_line, fake_blank), 0);
    CHECK_INT(s_blank_calls, 1);
    CHECK_INT(g.reads + g.writes, 0);
}

static void test_a_missing_or_busy_strip_is_ignored_and_logged_once(void)
{
    reset_blank(-EBUSY);
    CHECK_INT(bala_safe_run_blank(5, log_line, fake_blank), 0);
    CHECK_INT(s_blank_calls, 1);
    CHECK_INT(s_nlogs, 2);
    CHECK_STR(s_logs[1], "bala_safe: ledstrip not blanked");

    reset_blank(-ENOENT);
    g.fail_writes = 99;
    CHECK_INT(bala_safe_run_blank(5, log_line, fake_blank), 1);
    CHECK_INT(s_blank_calls, 1);
}

static void test_a_board_without_bars_behaves_as_before(void)
{
    reset();
    CHECK_INT(bala_safe_run_blank(5, log_line, NULL), 0);
    CHECK_INT(g.writes, 1);
    CHECK_INT(s_nlogs, 1);
    reset();
    g.read_rc = -ENXIO;
    g.fail_writes = 99;
    CHECK_INT(bala_safe_run_blank(5, log_line, NULL), 0);
    CHECK_INT(g.nonzero_writes, 0);
    CHECK_INT(s_nlogs, 0);
}

int main(void)
{
    test_the_strip_is_blanked_after_the_base_is_zeroed();
    test_the_strip_is_blanked_with_no_base_or_no_bus();
    test_a_missing_or_busy_strip_is_ignored_and_logged_once();
    test_a_board_without_bars_behaves_as_before();
    test_no_base_is_probed_again_then_zero_is_tried_and_stays_silent();
    test_a_probe_that_fails_still_lets_the_zero_through();
    test_a_base_is_zeroed_and_logged();
    test_a_base_answering_garbage_is_still_zeroed();
    test_a_flaky_write_is_retried();
    test_a_base_that_cannot_be_zeroed_is_reported();
    return t_report("test_bala_safe");
}
