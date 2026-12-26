/*
 * kernel/duneos_kernel/src/drivers/pinmux.c — the pin-group arbitration (ADR 082),
 * compiled from the shipped source against a fake HAL, a fake klog and a fake
 * critical section. The board's group table is tests/host/stubs_pinmux/board_config.h.
 */

#include <errno.h>
#include <pthread.h>
#include <time.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "duneos/hal_gpio.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "pinmux.h"
#include "tassert.h"

#define MAX_REL 16

static int  g_released[MAX_REL];
static int  g_released_pull[MAX_REL];
static int  g_nrel;
static int  g_revoked[MAX_REL];
static int  g_nrevoked;
static int  g_in_call;
static int  g_deinit_during_call;
static char g_log[8][160];
static int  g_nlog;

int duneos_hal_gpio_release(int gpio_num, duneos_gpio_pull_t pull)
{
    if (g_nrel < MAX_REL) {
        g_released[g_nrel]      = gpio_num;
        g_released_pull[g_nrel] = (int)pull;
        g_nrel++;
    }
    return 0;
}

int duneos_hal_gpio_revoke(int gpio_num)
{
    if (g_nrevoked < MAX_REL) g_revoked[g_nrevoked++] = gpio_num;
    return 0;
}

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    (void)level; (void)tag;
    if (g_nlog >= 8) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_log[g_nlog++], sizeof(g_log[0]), fmt, ap);
    va_end(ap);
}

static pthread_mutex_t g_crit = PTHREAD_MUTEX_INITIALIZER;
void osal_critical_enter(osal_spinlock_t *lock) { (void)lock; pthread_mutex_lock(&g_crit); }
void osal_critical_exit(osal_spinlock_t *lock)  { (void)lock; pthread_mutex_unlock(&g_crit); }

void osal_delay_ms(uint32_t ms)
{
    struct timespec ts = { 0, (long)ms * 1000000L };
    nanosleep(&ts, NULL);
}

static int s_uart_init, s_uart_deinit, s_i2c_init, s_i2c_deinit, s_aux_init;
static int s_fail_uart_init;
static volatile int g_hold_init, g_in_init, g_hold_deinit, g_in_deinit;

/* The task the code under test sees as "current": one per fake task id. */
static char g_ids[8];
static __thread const void *t_task;

osal_task_t osal_task_current(void) { return (osal_task_t)(t_task ? t_task : &g_ids[0]); }

static void as_task(int n) { t_task = &g_ids[n]; }
static int  pinmux_reap_id(int n) { return pinmux_task_reap(&g_ids[n]); }

static int uart_init(void)
{
    s_uart_init++;
    if (g_hold_init) {
        g_in_init = 1;
        while (g_hold_init) osal_delay_ms(1);
    }
    if (s_fail_uart_init) { errno = EIO; return -1; }
    return 0;
}

static void uart_deinit(void)
{
    s_uart_deinit++;
    if (g_in_call) g_deinit_during_call++;
    if (g_hold_deinit && !g_in_deinit) {
        g_in_deinit = 1;
        while (g_hold_deinit) osal_delay_ms(1);
    }
}

static int i2c_init(void) { s_i2c_init++; return 0; }

static void i2c_deinit(void)
{
    s_i2c_deinit++;
    if (g_in_call) g_deinit_during_call++;
}

static int  aux_init(void)   { s_aux_init++; return 0; }
static void aux_deinit(void) { }

static const int8_t k_uart_pins[] = { 2, 1 };
static const int8_t k_aux_pins[]  = { 7 };

static const pinmux_fn_t k_uart = {
    .node = "uart1", .group = 0, .observable = false,
    .npins = 2, .pins = k_uart_pins, .hw_init = uart_init, .hw_deinit = uart_deinit,
};
static const pinmux_fn_t k_i2c = {
    .node = "i2c-0", .group = 0, .observable = true,
    .npins = 2, .pins = k_uart_pins, .hw_init = i2c_init, .hw_deinit = i2c_deinit,
};
static const pinmux_fn_t k_aux = {
    .node = "aux0", .group = 1, .observable = false,
    .npins = 1, .pins = k_aux_pins, .hw_init = aux_init, .hw_deinit = aux_deinit,
};

static void reset_world(void)
{
    s_uart_init = s_uart_deinit = s_i2c_init = s_i2c_deinit = s_aux_init = 0;
    s_fail_uart_init = 0;
    g_hold_init = g_in_init = g_hold_deinit = g_in_deinit = 0;
    t_task = NULL;
    g_nrel = g_nrevoked = g_nlog = g_in_call = g_deinit_during_call = 0;
}

static void test_no_init_before_first_open_and_first_open_inits_once(void)
{
    reset_world();
    CHECK_INT(s_uart_init + s_i2c_init, 0);
    CHECK_INT(pinmux_open(&k_uart), 0);
    CHECK_INT(s_uart_init, 1);
    pinmux_close(&k_uart);
}

static void test_second_owner_shares_and_one_close_keeps_it_up(void)
{
    reset_world();
    CHECK_INT(pinmux_open(&k_uart), 0);
    CHECK_INT(pinmux_open(&k_uart), 0);
    CHECK_INT(s_uart_init, 1);
    pinmux_close(&k_uart);
    CHECK_INT(s_uart_deinit, 0);
    CHECK(pinmux_enter(&k_uart));
    pinmux_leave(&k_uart);
    pinmux_close(&k_uart);
    CHECK_INT(s_uart_deinit, 1);
}

static void test_last_close_deinits_once_and_releases_every_pin_idle_pulled(void)
{
    reset_world();
    pinmux_open(&k_uart);
    pinmux_close(&k_uart);
    CHECK_INT(s_uart_deinit, 1);
    CHECK_INT(g_nrel, 2);
    CHECK_INT(g_released[0], 2);
    CHECK_INT(g_released[1], 1);
    CHECK_INT(g_released_pull[0], DUNEOS_GPIO_PULL_UP);
    CHECK_INT(g_released_pull[1], DUNEOS_GPIO_PULL_UP);
    CHECK_INT(g_nrevoked, 2);
    CHECK_INT(g_revoked[0], 2);
    CHECK_INT(g_revoked[1], 1);
    pinmux_close(&k_uart);
    CHECK_INT(s_uart_deinit, 1);
}

static void test_other_function_is_refused_with_one_log_then_opens_after_release(void)
{
    reset_world();
    CHECK_INT(pinmux_open(&k_uart), 0);
    CHECK_INT(pinmux_open(&k_i2c), -EBUSY);
    CHECK_INT(g_nlog, 1);
    CHECK(strstr(g_log[0], "grove") != NULL);
    CHECK(strstr(g_log[0], "i2c-0") != NULL);
    CHECK(strstr(g_log[0], "uart1") != NULL);
    CHECK_INT(s_i2c_init, 0);
    CHECK_INT(s_uart_deinit, 0);
    CHECK_INT(g_nrel, 0);
    pinmux_close(&k_uart);
    CHECK_INT(pinmux_open(&k_i2c), 0);
    CHECK_INT(s_i2c_init, 1);
    pinmux_close(&k_i2c);
}

static void test_a_group_does_not_block_another_group(void)
{
    reset_world();
    pinmux_open(&k_uart);
    CHECK_INT(pinmux_open(&k_aux), 0);
    CHECK_INT(g_nlog, 0);
    pinmux_close(&k_aux);
    pinmux_close(&k_uart);
}

static void test_closing_every_fd_of_a_killed_owner_releases_the_group(void)
{
    reset_world();
    for (int i = 0; i < 3; i++) CHECK_INT(pinmux_open(&k_uart), 0);
    for (int i = 0; i < 3; i++) pinmux_close(&k_uart);
    CHECK_INT(s_uart_deinit, 1);
    CHECK_INT(pinmux_open(&k_i2c), 0);
    pinmux_close(&k_i2c);
}

static void test_failed_init_leaves_the_group_free_and_returns_its_error(void)
{
    reset_world();
    s_fail_uart_init = 1;
    CHECK_INT(pinmux_open(&k_uart), -EIO);
    CHECK_INT(s_uart_deinit, 0);
    CHECK_INT(pinmux_open(&k_i2c), 0);
    pinmux_close(&k_i2c);
    s_fail_uart_init = 0;
    CHECK_INT(pinmux_open(&k_uart), 0);
    pinmux_close(&k_uart);
}

static void test_reinit_while_held_keeps_the_hold_and_the_count(void)
{
    reset_world();
    pinmux_open(&k_i2c);
    pinmux_open(&k_i2c);
    CHECK_INT(pinmux_reinit(&k_i2c), 0);
    CHECK_INT(s_i2c_deinit, 1);
    CHECK_INT(s_i2c_init, 2);
    CHECK_INT(pinmux_open(&k_uart), -EBUSY);
    pinmux_close(&k_i2c);
    CHECK_INT(s_i2c_deinit, 1);
    pinmux_close(&k_i2c);
    CHECK_INT(s_i2c_deinit, 2);
    CHECK_INT(pinmux_reinit(&k_i2c), -EBADF);
}

static void test_release_during_a_call_waits_for_the_call(void)
{
    reset_world();
    pinmux_open(&k_uart);
    CHECK(pinmux_enter(&k_uart));
    g_in_call = 1;
    pinmux_close(&k_uart);
    CHECK_INT(s_uart_deinit, 0);
    CHECK(!pinmux_enter(&k_uart));
    g_in_call = 0;
    pinmux_leave(&k_uart);
    CHECK_INT(s_uart_deinit, 1);
    CHECK_INT(g_deinit_during_call, 0);
    CHECK_INT(g_nrel, 2);
    CHECK_INT(pinmux_open(&k_i2c), 0);
    pinmux_close(&k_i2c);
}

static void test_a_reopen_during_a_call_cancels_the_pending_release(void)
{
    reset_world();
    pinmux_open(&k_uart);
    CHECK(pinmux_enter(&k_uart));
    pinmux_close(&k_uart);
    CHECK_INT(pinmux_open(&k_uart), 0);
    pinmux_leave(&k_uart);
    CHECK_INT(s_uart_deinit, 0);
    CHECK_INT(s_uart_init, 1);
    pinmux_close(&k_uart);
    CHECK_INT(s_uart_deinit, 1);
}

static void test_observer_beside_i2c_in_either_order(void)
{
    reset_world();
    CHECK_INT(pinmux_group_of_pin(2), 0);
    CHECK_INT(pinmux_group_of_pin(1), 0);
    CHECK_INT(pinmux_group_of_pin(7), 1);
    CHECK_INT(pinmux_group_of_pin(9), -1);

    CHECK_INT(pinmux_open(&k_i2c), 0);
    CHECK_INT(pinmux_observe_begin(0, "logic0"), 0);
    pinmux_observe_end(0);
    pinmux_close(&k_i2c);

    CHECK_INT(pinmux_observe_begin(0, "logic0"), 0);
    CHECK_INT(pinmux_open(&k_i2c), 0);
    pinmux_close(&k_i2c);
    pinmux_observe_end(0);
    CHECK_INT(g_nlog, 0);
}

static void test_observer_and_uart_refuse_each_other(void)
{
    reset_world();
    pinmux_open(&k_uart);
    CHECK_INT(pinmux_observe_begin(0, "logic0"), -EBUSY);
    CHECK_INT(g_nlog, 1);
    CHECK(strstr(g_log[0], "uart1") != NULL);
    CHECK(strstr(g_log[0], "logic0") != NULL);
    pinmux_close(&k_uart);

    g_nlog = 0;
    s_uart_init = 0;
    CHECK_INT(pinmux_observe_begin(0, "logic0"), 0);
    CHECK_INT(pinmux_open(&k_uart), -EBUSY);
    CHECK_INT(g_nlog, 1);
    CHECK(strstr(g_log[0], "logic0") != NULL);
    CHECK(strstr(g_log[0], "grove") != NULL);
    CHECK_INT(s_uart_init, 0);
    pinmux_observe_end(0);
}

static void test_observer_close_releases_the_group_when_it_was_the_only_holder(void)
{
    reset_world();
    CHECK_INT(pinmux_observe_begin(0, "logic0"), 0);
    CHECK_INT(pinmux_observe_begin(0, "logic0"), 0);
    pinmux_observe_end(0);
    CHECK_INT(g_nrel, 0);
    CHECK_INT(pinmux_open(&k_uart), -EBUSY);
    pinmux_observe_end(0);
    CHECK_INT(g_nrel, 2);
    CHECK_INT(g_released_pull[0], DUNEOS_GPIO_PULL_UP);
    CHECK_INT(pinmux_open(&k_uart), 0);
    pinmux_close(&k_uart);
}

static void test_observer_leaving_a_held_group_touches_no_pin(void)
{
    reset_world();
    pinmux_open(&k_i2c);
    pinmux_observe_begin(0, "logic0");
    pinmux_observe_end(0);
    CHECK_INT(g_nrel, 0);
    pinmux_close(&k_i2c);
}

static void *open_uart_thread(void *arg)
{
    *(int *)arg = pinmux_open(&k_uart);
    return NULL;
}

static void test_a_call_whose_task_is_reaped_releases_the_group(void)
{
    reset_world();
    as_task(1);
    CHECK_INT(pinmux_open(&k_uart), 0);
    CHECK(pinmux_enter(&k_uart));
    pinmux_close(&k_uart);
    as_task(2);
    CHECK_INT(s_uart_deinit, 0);
    CHECK_INT(pinmux_reap_id(2), 0);
    CHECK_INT(s_uart_deinit, 0);
    CHECK_INT(pinmux_reap_id(1), 1);
    CHECK_INT(s_uart_deinit, 1);
    CHECK_INT(g_nrel, 2);

    CHECK_INT(pinmux_open(&k_i2c), 0);
    CHECK(pinmux_enter(&k_i2c));
    pinmux_leave(&k_i2c);
    pinmux_close(&k_i2c);
    CHECK_INT(s_i2c_deinit, 1);
}

static void test_a_late_leave_from_an_old_function_leaves_the_new_holder_alone(void)
{
    reset_world();
    as_task(1);
    CHECK_INT(pinmux_open(&k_uart), 0);
    CHECK(pinmux_enter(&k_uart));
    pinmux_close(&k_uart);
    pinmux_reap_id(1);
    CHECK_INT(pinmux_open(&k_i2c), 0);
    CHECK(pinmux_enter(&k_i2c));

    pinmux_leave(&k_uart);
    CHECK_INT(s_i2c_deinit, 0);
    CHECK_INT(s_uart_deinit, 1);
    CHECK(pinmux_enter(&k_i2c));
    pinmux_leave(&k_i2c);
    pinmux_leave(&k_i2c);
    pinmux_close(&k_i2c);
    CHECK_INT(s_i2c_deinit, 1);
}

typedef struct { int rc; } open_i2c_arg_t;

static void *open_i2c_thread(void *arg)
{
    as_task(5);
    ((open_i2c_arg_t *)arg)->rc = pinmux_open(&k_i2c);
    return NULL;
}

static void test_a_live_call_longer_than_a_quarter_second_is_never_deinitialised(void)
{
    reset_world();
    CHECK_INT(pinmux_open(&k_uart), 0);
    CHECK(pinmux_enter(&k_uart));
    g_in_call = 1;
    pinmux_close(&k_uart);

    open_i2c_arg_t a = { -1 };
    pthread_t t;
    pthread_create(&t, NULL, open_i2c_thread, &a);
    osal_delay_ms(400);
    CHECK_INT(s_uart_deinit, 0);
    CHECK_INT(s_i2c_init, 0);
    CHECK_INT(g_deinit_during_call, 0);

    g_in_call = 0;
    pinmux_leave(&k_uart);
    pthread_join(t, NULL);
    CHECK_INT(a.rc, 0);
    CHECK_INT(s_uart_deinit, 1);
    CHECK_INT(g_deinit_during_call, 0);
    CHECK_INT(s_i2c_init, 1);
    pinmux_close(&k_i2c);
}

static void test_observer_sees_a_group_released_by_a_reap(void)
{
    reset_world();
    as_task(1);
    pinmux_open(&k_uart);
    CHECK(pinmux_enter(&k_uart));
    pinmux_close(&k_uart);
    as_task(2);
    CHECK_INT(pinmux_observe_begin(0, "logic0"), -EBUSY);
    pinmux_reap_id(1);
    CHECK_INT(pinmux_observe_begin(0, "logic0"), 0);
    pinmux_observe_end(0);
}

static void *open_uart_as_task_thread(void *arg)
{
    as_task(3);
    *(int *)arg = pinmux_open(&k_uart);
    return NULL;
}

static void test_a_task_reaped_inside_hw_init_leaves_the_group_free(void)
{
    reset_world();
    g_hold_init = 1;
    int rc = -1;
    pthread_t t;
    pthread_create(&t, NULL, open_uart_as_task_thread, &rc);
    while (!g_in_init) osal_delay_ms(1);

    CHECK_INT(pinmux_reap_id(3), 1);
    CHECK_INT(s_uart_deinit, 1);
    CHECK_INT(g_nrel, 2);
    CHECK_INT(pinmux_open(&k_i2c), 0);
    pinmux_close(&k_i2c);

    g_hold_init = 0;
    pthread_join(t, NULL);
    pinmux_close(&k_uart);
}

static void *close_uart_as_task_thread(void *arg)
{
    (void)arg;
    as_task(3);
    pinmux_close(&k_uart);
    return NULL;
}

static void test_a_task_reaped_inside_a_release_leaves_the_group_free(void)
{
    reset_world();
    CHECK_INT(pinmux_open(&k_uart), 0);
    g_hold_deinit = 1;
    pthread_t t;
    pthread_create(&t, NULL, close_uart_as_task_thread, NULL);
    while (!g_in_deinit) osal_delay_ms(1);

    CHECK_INT(pinmux_reap_id(3), 1);
    CHECK_INT(pinmux_open(&k_i2c), 0);
    pinmux_close(&k_i2c);

    g_hold_deinit = 0;
    pthread_join(t, NULL);
}

static void *enter_as_task_thread(void *arg)
{
    as_task(3);
    *(int *)arg = pinmux_enter(&k_uart);
    return NULL;
}

static void test_a_full_call_table_makes_the_next_call_wait_for_a_slot(void)
{
    reset_world();
    CHECK_INT(pinmux_open(&k_uart), 0);
    for (int i = 1; i <= 2; i++) { as_task(i); CHECK(pinmux_enter(&k_uart)); }

    int ok = -1;
    pthread_t t;
    pthread_create(&t, NULL, enter_as_task_thread, &ok);
    osal_delay_ms(50);
    CHECK_INT(ok, -1);
    CHECK_INT(pinmux_reap_id(1), 1);
    pthread_join(t, NULL);
    CHECK_INT(ok, 1);

    pinmux_reap_id(2);
    pinmux_reap_id(3);
    pinmux_close(&k_uart);
    CHECK_INT(s_uart_deinit, 1);
}

static void test_refusal_during_another_init_names_the_function_being_initialised(void)
{
    reset_world();
    g_hold_init = 1;
    int rc = -1;
    pthread_t t;
    pthread_create(&t, NULL, open_uart_thread, &rc);
    while (!g_in_init) osal_delay_ms(1);

    CHECK_INT(pinmux_open(&k_i2c), -EBUSY);
    CHECK_INT(g_nlog, 1);
    CHECK(strstr(g_log[0], "held by uart1") != NULL);
    CHECK_INT(pinmux_observe_begin(0, "logic0"), -EBUSY);
    CHECK(strstr(g_log[1], "held by uart1") != NULL);

    g_hold_init = 0;
    pthread_join(t, NULL);
    CHECK_INT(rc, 0);
    pinmux_close(&k_uart);
}

static void test_concurrent_open_of_the_same_function_shares_its_init(void)
{
    reset_world();
    g_hold_init = 1;
    int rc1 = -1, rc2 = -1;
    pthread_t t1, t2;
    pthread_create(&t1, NULL, open_uart_thread, &rc1);
    while (!g_in_init) osal_delay_ms(1);
    pthread_create(&t2, NULL, open_uart_thread, &rc2);
    osal_delay_ms(20);
    g_hold_init = 0;
    pthread_join(t1, NULL);
    pthread_join(t2, NULL);

    CHECK_INT(rc1, 0);
    CHECK_INT(rc2, 0);
    CHECK_INT(s_uart_init, 1);
    CHECK_INT(g_nlog, 0);
    pinmux_close(&k_uart);
    CHECK_INT(s_uart_deinit, 0);
    pinmux_close(&k_uart);
    CHECK_INT(s_uart_deinit, 1);
}

static void test_releasing_i2c_under_an_observer_keeps_the_observer_pull(void)
{
    reset_world();
    CHECK_INT(pinmux_open(&k_i2c), 0);
    CHECK_INT(pinmux_observe_begin(0, "logic0"), 0);
    pinmux_close(&k_i2c);
    CHECK_INT(s_i2c_deinit, 1);
    CHECK_INT(g_nrel, 0);
    pinmux_observe_end(0);
    CHECK_INT(g_nrel, 2);
    CHECK_INT(g_released_pull[0], DUNEOS_GPIO_PULL_UP);
}

static void *reinit_as_task_thread(void *arg)
{
    as_task(4);
    *(int *)arg = pinmux_reinit(&k_i2c);
    return NULL;
}

static void *enter_i2c_as_task_thread(void *arg)
{
    as_task(2);
    *(int *)arg = pinmux_enter(&k_i2c);
    return NULL;
}

static void test_reinit_waits_for_a_live_call_of_another_task(void)
{
    reset_world();
    as_task(0);
    CHECK_INT(pinmux_open(&k_i2c), 0);
    as_task(1);
    CHECK(pinmux_enter(&k_i2c));
    g_in_call = 1;

    int rc = -99, entered = -1;
    pthread_t t, e;
    pthread_create(&t, NULL, reinit_as_task_thread, &rc);
    osal_delay_ms(100);
    pthread_create(&e, NULL, enter_i2c_as_task_thread, &entered);
    osal_delay_ms(100);
    CHECK_INT(s_i2c_deinit, 0);
    CHECK_INT(g_deinit_during_call, 0);
    CHECK_INT(rc, -99);
    CHECK_INT(entered, -1);

    g_in_call = 0;
    pinmux_leave(&k_i2c);
    pthread_join(t, NULL);
    pthread_join(e, NULL);
    CHECK_INT(rc, 0);
    CHECK_INT(s_i2c_deinit, 1);
    CHECK_INT(s_i2c_init, 2);
    CHECK_INT(g_deinit_during_call, 0);
    CHECK_INT(entered, 1);

    as_task(2);
    pinmux_leave(&k_i2c);
    as_task(0);
    pinmux_close(&k_i2c);
    CHECK_INT(s_i2c_deinit, 2);
}

static void test_a_reinit_task_reaped_while_another_call_is_live_leaves_the_hal_alone(void)
{
    reset_world();
    as_task(0);
    CHECK_INT(pinmux_open(&k_i2c), 0);
    as_task(1);
    CHECK(pinmux_enter(&k_i2c));
    g_in_call = 1;

    int rc = -99;
    pthread_t t;
    pthread_create(&t, NULL, reinit_as_task_thread, &rc);
    osal_delay_ms(100);

    CHECK_INT(pinmux_reap_id(4), 1);
    pthread_join(t, NULL);
    CHECK_INT(rc, -EINTR);
    CHECK_INT(s_i2c_deinit, 0);
    CHECK_INT(g_deinit_during_call, 0);

    as_task(2);
    CHECK(pinmux_enter(&k_i2c));
    pinmux_leave(&k_i2c);

    g_in_call = 0;
    as_task(1);
    pinmux_leave(&k_i2c);
    as_task(0);
    pinmux_close(&k_i2c);
    CHECK_INT(s_i2c_deinit, 1);
    CHECK_INT(g_deinit_during_call, 0);
}

int main(void)
{
    test_no_init_before_first_open_and_first_open_inits_once();
    test_second_owner_shares_and_one_close_keeps_it_up();
    test_last_close_deinits_once_and_releases_every_pin_idle_pulled();
    test_other_function_is_refused_with_one_log_then_opens_after_release();
    test_a_group_does_not_block_another_group();
    test_closing_every_fd_of_a_killed_owner_releases_the_group();
    test_failed_init_leaves_the_group_free_and_returns_its_error();
    test_reinit_while_held_keeps_the_hold_and_the_count();
    test_release_during_a_call_waits_for_the_call();
    test_a_reopen_during_a_call_cancels_the_pending_release();
    test_observer_beside_i2c_in_either_order();
    test_observer_and_uart_refuse_each_other();
    test_observer_close_releases_the_group_when_it_was_the_only_holder();
    test_observer_leaving_a_held_group_touches_no_pin();
    test_a_call_whose_task_is_reaped_releases_the_group();
    test_a_late_leave_from_an_old_function_leaves_the_new_holder_alone();
    test_a_live_call_longer_than_a_quarter_second_is_never_deinitialised();
    test_observer_sees_a_group_released_by_a_reap();
    test_a_task_reaped_inside_hw_init_leaves_the_group_free();
    test_a_task_reaped_inside_a_release_leaves_the_group_free();
    test_a_full_call_table_makes_the_next_call_wait_for_a_slot();
    test_refusal_during_another_init_names_the_function_being_initialised();
    test_concurrent_open_of_the_same_function_shares_its_init();
    test_releasing_i2c_under_an_observer_keeps_the_observer_pull();
    test_reinit_waits_for_a_live_call_of_another_task();
    test_a_reinit_task_reaped_while_another_call_is_live_leaves_the_hal_alone();
    return t_report("test_pinmux");
}
