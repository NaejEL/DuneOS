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

static void test_no_base_probes_once_and_writes_nothing(void)
{
    reset();
    g.read_rc = -ENXIO;
    CHECK_INT(bala_safe_run_fd(5, log_line), 0);
    CHECK_INT(g.reads, 1);
    CHECK_INT(g.writes, 0);
    CHECK_INT(s_nlogs, 0);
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

int main(void)
{
    test_no_base_probes_once_and_writes_nothing();
    test_a_base_is_zeroed_and_logged();
    test_a_base_answering_garbage_is_still_zeroed();
    test_a_flaky_write_is_retried();
    test_a_base_that_cannot_be_zeroed_is_reported();
    return t_report("test_bala_safe");
}
