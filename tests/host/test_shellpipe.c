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

static osal_task_t s_routed_task;
static char        s_routed[32];
static size_t      s_routed_len;

static void router(void *task, const char *data, size_t len)
{
    s_routed_task = task;
    memcpy(s_routed + s_routed_len, data, len);
    s_routed_len += len;
}

static ssize_t reader(void *task, void *buf, size_t len)
{
    if (task != TASK_B) return -EBADF;
    memcpy(buf, "in", len < 2 ? len : 2);
    return (ssize_t)(len < 2 ? len : 2);
}

static void test_child_router_gets_other_tasks(void)
{
    reset();
    s_routed_len = 0;
    s_self = TASK_A;
    duneos_shellpipe_set_child_router(router);
    duneos_shellpipe_set_sink(sink, &s_calls);
    CHECK_INT(put(TASK_B, "child"), 5);
    CHECK_INT(s_routed_len, 5);
    CHECK(s_routed_task == TASK_B);
    CHECK_INT(s_calls, 0);
    /* The sink's owner never reaches the router. */
    CHECK_INT(put(TASK_A, "own"), 3);
    CHECK_INT(s_routed_len, 5);
    CHECK_INT(s_calls, 1);
    duneos_shellpipe_set_child_router(NULL);
    CHECK_INT(put(TASK_B, "lost"), 4);
    CHECK_INT(s_routed_len, 5);
}

static void test_child_reader(void)
{
    char buf[8];
    reset();
    s_self = TASK_B;
    duneos_shellpipe_set_child_reader(NULL);
    CHECK_INT(shellpipe_read(NULL, buf, sizeof(buf)), 0);
    duneos_shellpipe_set_child_reader(reader);
    CHECK_INT(shellpipe_read(NULL, buf, sizeof(buf)), 2);
    CHECK(memcmp(buf, "in", 2) == 0);
    s_self = TASK_A;
    CHECK_INT(shellpipe_read(NULL, buf, sizeof(buf)), -1);
    CHECK_INT(errno, EBADF);
    duneos_shellpipe_set_child_reader(NULL);
}

static void test_stderr_fd_goes_to_its_own_router(void)
{
    duneos_devfd_t out = { 0 }, err = { 0 };
    reset();
    s_routed_len = 0;
    s_self = TASK_B;
    duneos_shellpipe_set_child_router(router);
    shellpipe_open(&err, 0);
    shellpipe_open(&out, 0);
    CHECK_INT(shellpipe_ioctl(&err, DUNEOS_SHELLPIPE_IOC_STDERR, NULL), 0);
    CHECK_INT(shellpipe_ioctl(&out, DUNEOS_SHELLPIPE_IOC_PROBE, NULL), 0);

    /* With no stderr router the bytes are accepted and dropped. */
    duneos_shellpipe_set_err_router(NULL);
    CHECK_INT(shellpipe_write(&err, "lost", 4), 4);
    CHECK_INT(s_routed_len, 0);

    duneos_shellpipe_set_err_router(router);
    CHECK_INT(shellpipe_write(&err, "diag", 4), 4);
    CHECK_INT(s_routed_len, 4);
    CHECK(s_routed_task == TASK_B);

    /* The same node opened plainly still reaches the stdout router, not the stderr one. */
    s_routed_len = 0;
    duneos_shellpipe_set_err_router(NULL);
    CHECK_INT(shellpipe_write(&out, "std", 3), 3);
    CHECK_INT(s_routed_len, 3);
    duneos_shellpipe_set_child_router(NULL);
}

int main(void)
{
    test_stderr_fd_goes_to_its_own_router();
    test_child_router_gets_other_tasks();
    test_child_reader();
    test_owner_reaches_sink();
    test_other_task_dropped_with_full_length();
    test_no_sink_drops_everything();
    test_clear_withdraws_owner();
    test_new_run_by_other_task_takes_ownership();
    test_zero_length_write();
    return t_report("test_shellpipe");
}
