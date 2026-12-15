/*
 * SHELL-BG-01: /dev/shellpipe forwards to the sink only the writes of the task
 * that set it. The shipped drv_shellpipe.c is compiled here; the task identity
 * and the registry are stubs.
 */
#include <stdint.h>
#include <string.h>
#include <sys/types.h>

#include "duneos/osal.h"
#include "tassert.h"

static int s_a, s_b;
#define TASK_A ((osal_task_t)&s_a)
#define TASK_B ((osal_task_t)&s_b)
static osal_task_t s_self;

osal_task_t osal_task_current(void) { return s_self; }

#include "duneos/dev_driver.h"
int duneos_dev_register(const duneos_dev_driver_t *drv) { (void)drv; return 0; }
void _duneos_driver_record(int prio, void (*init)(void), const char *name)
{
    (void)prio; (void)init; (void)name;
}

#include "../../kernel/duneos_kernel/src/drivers/drv_shellpipe.c"

static char   s_got[64];
static size_t s_got_len;
static int    s_calls;

static void sink(const char *data, int len, void *ctx)
{
    CHECK(ctx == &s_calls);
    memcpy(s_got + s_got_len, data, (size_t)len);
    s_got_len += (size_t)len;
    s_calls++;
}

static void reset(void)
{
    duneos_shellpipe_set_sink(NULL, NULL);
    s_got_len = 0;
    s_calls = 0;
}

static ssize_t put(osal_task_t who, const char *text)
{
    s_self = who;
    return shellpipe_write(NULL, text, strlen(text));
}

static void test_owner_reaches_sink(void)
{
    reset();
    s_self = TASK_A;
    duneos_shellpipe_set_sink(sink, &s_calls);
    CHECK_INT(put(TASK_A, "hello"), 5);
    CHECK_INT(s_calls, 1);
    CHECK_INT(s_got_len, 5);
    CHECK(memcmp(s_got, "hello", 5) == 0);
}

static void test_other_task_dropped_with_full_length(void)
{
    reset();
    s_self = TASK_A;
    duneos_shellpipe_set_sink(sink, &s_calls);
    CHECK_INT(put(TASK_B, "leak"), 4);
    CHECK_INT(s_calls, 0);
    CHECK_INT(s_got_len, 0);
    CHECK_INT(put(TASK_A, "ok"), 2);
    CHECK_INT(s_calls, 1);
}

static void test_no_sink_drops_everything(void)
{
    reset();
    CHECK_INT(put(TASK_A, "abc"), 3);
    CHECK_INT(put(TASK_B, "defg"), 4);
    CHECK_INT(s_calls, 0);
}

static void test_clear_withdraws_owner(void)
{
    reset();
    s_self = TASK_A;
    duneos_shellpipe_set_sink(sink, &s_calls);
    duneos_shellpipe_set_sink(NULL, NULL);
    CHECK_INT(put(TASK_A, "late"), 4);
    CHECK_INT(s_calls, 0);
}

static void test_new_run_by_other_task_takes_ownership(void)
{
    reset();
    s_self = TASK_A;
    duneos_shellpipe_set_sink(sink, &s_calls);
    duneos_shellpipe_set_sink(NULL, NULL);
    s_self = TASK_B;
    duneos_shellpipe_set_sink(sink, &s_calls);
    CHECK_INT(put(TASK_A, "x"), 1);
    CHECK_INT(s_calls, 0);
    CHECK_INT(put(TASK_B, "y"), 1);
    CHECK_INT(s_calls, 1);
}

static void test_zero_length_write(void)
{
    reset();
    s_self = TASK_A;
    duneos_shellpipe_set_sink(sink, &s_calls);
    CHECK_INT(shellpipe_write(NULL, "", 0), 0);
    CHECK_INT(s_calls, 0);
}

int main(void)
{
    test_owner_reaches_sink();
    test_other_task_dropped_with_full_length();
    test_no_sink_drops_everything();
    test_clear_withdraws_owner();
    test_new_run_by_other_task_takes_ownership();
    test_zero_length_write();
    return t_report("test_shellpipe");
}
