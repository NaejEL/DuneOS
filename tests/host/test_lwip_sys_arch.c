/* lwIP's operating system layer (src/drivers/net/lwip_sys_arch.c) on the pthread backend of the OSAL. */

#include "lwip/sys.h"

#include "tassert.h"

#define SOON_MS     20u
#define PATIENCE_MS 2000u
#define STACK       16384
#define PRIO        5

static int s_a, s_b, s_c;

static void test_semaphores(void)
{
    struct { char before; sys_sem_t sem; } embedded = { 0 };
    sys_sem_t *sem = &embedded.sem;
    CHECK(!sys_sem_valid(sem) && !sys_sem_valid((sys_sem_t *)NULL));
    CHECK(sys_sem_new(sem, 0) == ERR_OK && sys_sem_valid(sem));
    CHECK(sys_arch_sem_wait(sem, SOON_MS) == SYS_ARCH_TIMEOUT);
    sys_sem_signal(sem);
    sys_sem_signal(sem);
    CHECK(sys_arch_sem_wait(sem, 0) == 0);
    CHECK(sys_arch_sem_wait(sem, 1) == SYS_ARCH_TIMEOUT);
    sys_sem_free(sem);
    CHECK(!sys_sem_valid(sem));

    CHECK(sys_sem_new(sem, 1) == ERR_OK);
    CHECK(sys_arch_sem_wait(sem, 0) == 0);
    sys_sem_free(sem);
}

static void signal_later(void *arg)
{
    osal_delay_ms(SOON_MS);
    sys_sem_signal(arg);
    osal_task_delete(NULL);
}

static void test_a_wait_without_limit_ends_with_the_signal(void)
{
    sys_sem_t sem;
    CHECK(sys_sem_new(&sem, 0) == ERR_OK);
    const u32_t t0 = sys_now();
    CHECK(sys_thread_new("later", signal_later, &sem, STACK, PRIO) != NULL);
    CHECK(sys_arch_sem_wait(&sem, 0) == 0);
    CHECK(sys_now() - t0 >= SOON_MS - 1 && sys_now() - t0 < PATIENCE_MS);
    osal_delay_ms(SOON_MS);
}

static int s_end;

int lwip_netconn_is_err_msg(void *msg, err_t *err)
{
    *err = ERR_MEM;
    return msg == &s_end;
}

static void test_mailboxes(void)
{
    sys_mbox_t mbox;
    void *msg = &s_c;
    sys_mbox_set_invalid(&mbox);
    CHECK(!sys_mbox_valid(&mbox));
    CHECK(sys_mbox_new(&mbox, 2) == ERR_OK && sys_mbox_valid(&mbox));

    CHECK(sys_arch_mbox_tryfetch(&mbox, &msg) == SYS_MBOX_EMPTY && msg == NULL);
    CHECK(sys_arch_mbox_fetch(&mbox, &msg, SOON_MS) == SYS_ARCH_TIMEOUT && msg == NULL);

    CHECK(sys_mbox_trypost(&mbox, &s_a) == ERR_OK);
    sys_mbox_post(&mbox, &s_b);
    CHECK(sys_mbox_trypost(&mbox, &s_c) == ERR_MEM);
    CHECK(sys_mbox_trypost(&mbox, &s_end) == ERR_OK);       /* the end of a connection has its place */
    CHECK(sys_mbox_trypost(&mbox, &s_end) == ERR_MEM);
    CHECK(sys_arch_mbox_fetch(&mbox, &msg, 0) == 0 && msg == &s_a);
    CHECK(sys_mbox_trypost_fromisr(&mbox, NULL) != ERR_MEM);
    CHECK(sys_arch_mbox_tryfetch(&mbox, NULL) == 0);        /* dropped: &s_b */
    CHECK(sys_arch_mbox_tryfetch(&mbox, &msg) == 0 && msg == &s_end);
    msg = &s_c;
    CHECK(sys_arch_mbox_tryfetch(&mbox, &msg) == 0 && msg == NULL);

    sys_mbox_free(&mbox);
    CHECK(!sys_mbox_valid(&mbox));
    sys_mbox_free(&mbox);
}

/* What a socket call does: a message to the TCP/IP thread, and a wait on the caller's own semaphore. */
typedef struct { sys_sem_t *done; int n; } call_t;

static sys_mbox_t s_calls;

static void server(void *arg)
{
    (void)arg;
    void *msg;
    CHECK(!sys_thread_tcpip(LWIP_CORE_IS_TCPIP_INITIALIZED));
    CHECK(sys_thread_tcpip(LWIP_CORE_LOCK_QUERY_HOLDER));   /* before the thread is known, any may */
    CHECK(sys_thread_tcpip(LWIP_CORE_MARK_TCPIP_TASK));
    CHECK(sys_thread_tcpip(LWIP_CORE_LOCK_QUERY_HOLDER));
    for (;;) {
        (void)sys_arch_mbox_fetch(&s_calls, &msg, 0);
        call_t *c = msg;
        c->n++;
        sys_sem_signal(c->done);
        if (c->n < 0) break;
    }
    osal_task_delete(NULL);
}

enum { CALLERS = 4, CALLS = 200 };
static sys_sem_t *s_own[CALLERS];
static sys_sem_t  s_ended;

static void caller(void *arg)
{
    const int me = (int)(intptr_t)arg;
    call_t c = { .done = sys_thread_sem_get() };
    CHECK(c.done != NULL && c.done == sys_thread_sem_get() && c.done == sys_thread_sem_init());
    CHECK(!sys_thread_tcpip(LWIP_CORE_LOCK_QUERY_HOLDER));
    s_own[me] = c.done;
    for (int i = 0; i < CALLS; i++) {
        sys_mbox_post(&s_calls, &c);
        CHECK(sys_arch_sem_wait(c.done, 0) == 0 && c.n == i + 1);
    }
    CHECK(sys_arch_sem_wait(c.done, 1) == SYS_ARCH_TIMEOUT);   /* nothing left behind */
    sys_mbox_post(&s_calls, &c);
    CHECK(sys_arch_sem_wait(c.done, 0) == 0);
    sys_sem_signal(&s_ended);
    osal_delay_ms(SOON_MS);
    osal_task_delete(NULL);
}

static void test_calls_from_several_threads(void)
{
    CHECK(sys_mbox_new(&s_calls, CALLERS) == ERR_OK && sys_sem_new(&s_ended, 0) == ERR_OK);
    CHECK(sys_thread_new("tcpip", server, NULL, STACK, PRIO) != NULL);
    while (!sys_thread_tcpip(LWIP_CORE_IS_TCPIP_INITIALIZED)) osal_delay_ms(1);
    for (int i = 0; i < CALLERS; i++) {
        CHECK(sys_thread_new("caller", caller, (void *)(intptr_t)i, STACK, PRIO) != NULL);
        CHECK(sys_arch_sem_wait(&s_ended, PATIENCE_MS) == 0);
    }
    for (int i = 1; i < CALLERS; i++) CHECK(s_own[i] != sys_thread_sem_get());
    call_t last = { .done = sys_thread_sem_get(), .n = -2 };
    sys_mbox_post(&s_calls, &last);
    CHECK(sys_arch_sem_wait(last.done, 0) == 0);
    osal_delay_ms(2 * SOON_MS);
}

static int s_count;

static void protected_adds(void *arg)
{
    for (int i = 0; i < CALLS; i++) {
        const sys_prot_t level = sys_arch_protect();
        s_count++;
        sys_arch_unprotect(level);
    }
    sys_sem_signal(arg);
    osal_task_delete(NULL);
}

static void test_protection_and_mutex(void)
{
    sys_sem_t done[CALLERS];
    for (int i = 0; i < CALLERS; i++) {
        CHECK(sys_sem_new(&done[i], 0) == ERR_OK);
        CHECK(sys_thread_new("adds", protected_adds, &done[i], STACK, PRIO) != NULL);
    }
    for (int i = 0; i < CALLERS; i++) CHECK(sys_arch_sem_wait(&done[i], PATIENCE_MS) == 0);
    CHECK(s_count == CALLERS * CALLS);

    sys_mutex_t m;
    CHECK(sys_mutex_new(&m) == ERR_OK && sys_mutex_valid(&m));
    sys_mutex_lock(&m);
    CHECK(osal_mutex_trylock(m) != 0);
    sys_mutex_unlock(&m);
    CHECK(osal_mutex_trylock(m) == 0);
    sys_mutex_unlock(&m);
    sys_mutex_free(&m);
    CHECK(!sys_mutex_valid(&m));
}

int main(void)
{
    sys_init();
    sys_init();
    test_semaphores();
    test_a_wait_without_limit_ends_with_the_signal();
    test_mailboxes();
    test_calls_from_several_threads();
    test_protection_and_mutex();
    osal_delay_ms(SOON_MS);
    return t_report("lwip_sys_arch");
}
