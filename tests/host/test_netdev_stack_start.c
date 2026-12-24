/*
 * One lwIP start for every link (NET-CORE-02a): netdev_stack_start() from netdev.c as shipped,
 * over a fake hal_lwip_start that counts the TCP/IP thread starts it is asked for. The WiFi
 * driver and the Ethernet driver both call this one entry, in either order and at once. The
 * registry keeps its state in statics, so every "fresh state" case runs in a forked child.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

#include "duneos/hal_lwip.h"
#include "duneos/klog.h"
#include "duneos/net_stack.h"
#include "duneos/netdev.h"
#include "duneos/osal.h"
#include "lwip/lwip_sim.h"
#include "tassert.h"

bool duneos_supervisor_stop_pending(void) { return false; }
bool duneos_supervisor_signal_point(void) { return false; }
void duneos_supervisor_io_enter(void) {}
void duneos_supervisor_io_leave(void) {}

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    (void)level; (void)tag; (void)fmt;
}

static int g_starts;
static int g_fail_next;

int hal_lwip_start(void)
{
    __atomic_fetch_add(&g_starts, 1, __ATOMIC_SEQ_CST);
    usleep(2000);
    if (g_fail_next > 0) {
        g_fail_next--;
        return -ETIMEDOUT;
    }
    return 0;
}

static int starts(void)
{
    return __atomic_load_n(&g_starts, __ATOMIC_SEQ_CST);
}

static pthread_barrier_t g_gate;
static int               g_rc[2];

static void *racer(void *arg)
{
    const int i = (int)(intptr_t)arg;
    pthread_barrier_wait(&g_gate);
    g_rc[i] = netdev_stack_start();
    return NULL;
}

/* The child of one fresh-state case: 0 when exactly one start happened for two callers. */
static int concurrent_child(void)
{
    pthread_t t[2];
    pthread_barrier_init(&g_gate, NULL, 2);
    for (intptr_t i = 0; i < 2; i++) pthread_create(&t[i], NULL, racer, (void *)i);
    for (int i = 0; i < 2; i++) pthread_join(t[i], NULL);
    return (starts() == 1 && g_rc[0] == 0 && g_rc[1] == 0 && duneos_net_stack_up()) ? 0 : 1;
}

static int sequential_child(void)
{
    const int wifi = netdev_stack_start();
    const int eth  = netdev_stack_start();
    return (starts() == 1 && wifi == 0 && eth == 0 && duneos_net_stack_up()) ? 0 : 1;
}

static int in_fresh_process(int (*body)(void))
{
    pid_t p = fork();
    if (p == 0) _exit(body());
    int st = 0;
    waitpid(p, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : 99;
}

static void test_wifi_then_ethernet_and_back_start_once(void)
{
    CHECK_INT(in_fresh_process(sequential_child), 0);
}

static void test_two_threads_at_once_start_once_on_fresh_state(void)
{
    int bad = 0;
    for (int n = 0; n < 100; n++) bad += in_fresh_process(concurrent_child) != 0;
    CHECK_INT(bad, 0);
}

static void test_a_failed_start_leaves_the_stack_down_and_is_retried(void)
{
    g_starts    = 0;
    g_fail_next = 1;
    CHECK_INT(netdev_stack_start(), -ETIMEDOUT);
    CHECK(!duneos_net_stack_up());
    CHECK_INT(starts(), 1);

    CHECK_INT(netdev_stack_start(), 0);
    CHECK(duneos_net_stack_up());
    CHECK_INT(starts(), 2);

    CHECK_INT(netdev_stack_start(), 0);
    CHECK_INT(starts(), 2);
}

int main(void)
{
    test_wifi_then_ethernet_and_back_start_once();
    test_two_threads_at_once_start_once_on_fresh_state();
    test_a_failed_start_leaves_the_stack_down_and_is_retried();
    return t_report("test_netdev_stack_start");
}
