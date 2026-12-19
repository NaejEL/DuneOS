#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <time.h>

#include "../harness/psx.h"

#define WAIT_MS   2000
#define WORKERS   4
#define ROUNDS    200
#define STACK     8192
/* Above the default, at the host libc's minimum, and within what a board without external RAM can lend. */
#define BIG_STACK 16384

static volatile int s_flag;

static void *return_arg(void *arg)
{
    return arg;
}

PSX_CASE(thr_create_join, "pthread_create,pthread_join,pthread_self,pthread_equal,pthread_attr_init,pthread_attr_destroy")
{
    pthread_attr_t attr;
    pthread_t t;
    PSX_CHECK(pthread_attr_init(&attr) == 0);
    PSX_CHECK(pthread_create(&t, &attr, return_arg, (void *)(intptr_t)42) == 0);
    void *out = NULL;
    PSX_CHECK(pthread_join(t, &out) == 0);
    PSX_CHECK((intptr_t)out == 42);
    PSX_CHECK(pthread_attr_destroy(&attr) == 0);
    pthread_t me = pthread_self();
    PSX_CHECK(pthread_equal(me, pthread_self()) != 0);
    PSX_CHECK(pthread_equal(me, t) == 0);
    return PSX_PASS;
}

static void *flag_setter(void *arg)
{
    (void)arg;
    __atomic_store_n(&s_flag, 1, __ATOMIC_RELEASE);
    return NULL;
}

PSX_CASE(thr_detach, "pthread_attr_setdetachstate,pthread_attr_getdetachstate,pthread_detach,pthread_create")
{
    pthread_attr_t attr;
    pthread_t t;
    int state = -1;
    s_flag = 0;
    PSX_REQUIRE(pthread_attr_init(&attr) == 0);
    PSX_CHECK(pthread_attr_getdetachstate(&attr, &state) == 0);
    PSX_CHECK(state == PTHREAD_CREATE_JOINABLE);
    PSX_CHECK(pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED) == 0);
    PSX_CHECK(pthread_attr_getdetachstate(&attr, &state) == 0);
    PSX_CHECK(state == PTHREAD_CREATE_DETACHED);
    PSX_CHECK(pthread_create(&t, &attr, flag_setter, NULL) == 0);
    PSX_CHECK(psx_wait_flag(&s_flag, 1, WAIT_MS));
    pthread_attr_destroy(&attr);

    s_flag = 0;
    PSX_CHECK(pthread_create(&t, NULL, flag_setter, NULL) == 0);
    PSX_CHECK(pthread_detach(t) == 0);
    PSX_CHECK(psx_wait_flag(&s_flag, 1, WAIT_MS));
    return PSX_PASS;
}

PSX_CASE(thr_stacksize, "pthread_attr_setstacksize,pthread_attr_getstacksize,pthread_create,pthread_join")
{
    pthread_attr_t attr;
    pthread_t t;
    size_t got = 0;
    PSX_REQUIRE(pthread_attr_init(&attr) == 0);
    PSX_CHECK(pthread_attr_setstacksize(&attr, BIG_STACK) == 0);
    PSX_CHECK(pthread_attr_getstacksize(&attr, &got) == 0);
    PSX_CHECK(got == BIG_STACK);
    PSX_CHECK(pthread_create(&t, &attr, return_arg, NULL) == 0);
    PSX_CHECK(pthread_join(t, NULL) == 0);
    pthread_attr_destroy(&attr);
    return PSX_PASS;
}

static void *exiter(void *arg)
{
    (void)arg;
    pthread_exit((void *)(intptr_t)7);
}

PSX_CASE(thr_exit, "pthread_exit,pthread_join,pthread_create")
{
    pthread_t t;
    void *out = NULL;
    PSX_REQUIRE(pthread_create(&t, NULL, exiter, NULL) == 0);
    PSX_CHECK(pthread_join(t, &out) == 0);
    PSX_CHECK((intptr_t)out == 7);
    return PSX_PASS;
}

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static long s_total;

static void *adder(void *arg)
{
    (void)arg;
    for (int i = 0; i < ROUNDS; i++) {
        pthread_mutex_lock(&s_lock);
        s_total++;
        pthread_mutex_unlock(&s_lock);
        if (i % 16 == 0) sched_yield();
    }
    return NULL;
}

PSX_CASE(thr_mutex, "pthread_mutex_init,pthread_mutex_destroy,pthread_mutex_lock,pthread_mutex_unlock,pthread_mutex_trylock,pthread_mutexattr_init,pthread_mutexattr_destroy,sched_yield")
{
    pthread_mutexattr_t ma;
    pthread_mutex_t m;
    PSX_CHECK(pthread_mutexattr_init(&ma) == 0);
    PSX_CHECK(pthread_mutex_init(&m, &ma) == 0);
    PSX_CHECK(pthread_mutexattr_destroy(&ma) == 0);
    PSX_CHECK(pthread_mutex_lock(&m) == 0);
    PSX_CHECK(pthread_mutex_trylock(&m) == EBUSY);
    PSX_CHECK(pthread_mutex_unlock(&m) == 0);
    PSX_CHECK(pthread_mutex_trylock(&m) == 0);
    PSX_CHECK(pthread_mutex_unlock(&m) == 0);
    PSX_CHECK(pthread_mutex_destroy(&m) == 0);

    pthread_t t[WORKERS];
    s_total = 0;
    for (int i = 0; i < WORKERS; i++)
        PSX_REQUIRE(pthread_create(&t[i], NULL, adder, NULL) == 0);
    for (int i = 0; i < WORKERS; i++) pthread_join(t[i], NULL);
    PSX_CHECK(s_total == (long)WORKERS * ROUNDS);
    PSX_CHECK(sched_yield() == 0);
    return PSX_PASS;
}

static struct timespec after_ms(clockid_t clk, long ms)
{
    struct timespec ts;
    clock_gettime(clk, &ts);
    ts.tv_sec += ms / 1000;
    ts.tv_nsec += (ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000L;
    }
    return ts;
}

PSX_CASE(thr_mutex_timedlock, "pthread_mutex_timedlock,pthread_mutex_lock,pthread_mutex_unlock")
{
    pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
    PSX_CHECK(pthread_mutex_lock(&m) == 0);
    struct timespec ts = after_ms(CLOCK_REALTIME, 60);
    long t0 = psx_now_ms();
    int rc = pthread_mutex_timedlock(&m, &ts);
    long took = psx_now_ms() - t0;
    PSX_CHECK(rc == ETIMEDOUT);
    PSX_CHECK(took >= 40 && took < 1500);
    PSX_CHECK(pthread_mutex_unlock(&m) == 0);
    ts = after_ms(CLOCK_REALTIME, 500);
    PSX_CHECK(pthread_mutex_timedlock(&m, &ts) == 0);
    PSX_CHECK(pthread_mutex_unlock(&m) == 0);
    return PSX_PASS;
}

static pthread_mutex_t s_cm = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  s_cc = PTHREAD_COND_INITIALIZER;
static volatile int s_ready;
static volatile int s_woken;

static void *waiter(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&s_cm);
    s_woken++;
    while (!s_ready) pthread_cond_wait(&s_cc, &s_cm);
    s_woken += 100;
    pthread_mutex_unlock(&s_cm);
    return NULL;
}

PSX_CASE(thr_cond_signal, "pthread_cond_init,pthread_cond_destroy,pthread_cond_wait,pthread_cond_signal,pthread_condattr_init,pthread_condattr_destroy")
{
    pthread_cond_t cv;
    pthread_condattr_t ca;
    PSX_CHECK(pthread_condattr_init(&ca) == 0);
    PSX_CHECK(pthread_cond_init(&cv, &ca) == 0);
    PSX_CHECK(pthread_condattr_destroy(&ca) == 0);
    PSX_CHECK(pthread_cond_destroy(&cv) == 0);

    pthread_t t;
    s_ready = 0;
    s_woken = 0;
    PSX_REQUIRE(pthread_create(&t, NULL, waiter, NULL) == 0);
    int started = 0;
    for (int i = 0; i < 400 && !started; i++) {
        pthread_mutex_lock(&s_cm);
        started = s_woken;
        pthread_mutex_unlock(&s_cm);
        if (!started) psx_sleep_ms(5);
    }
    PSX_CHECK(started == 1);
    pthread_mutex_lock(&s_cm);
    s_ready = 1;
    PSX_CHECK(pthread_cond_signal(&s_cc) == 0);
    pthread_mutex_unlock(&s_cm);
    PSX_CHECK(pthread_join(t, NULL) == 0);
    PSX_CHECK(s_woken == 101);
    return PSX_PASS;
}

PSX_CASE(thr_cond_broadcast, "pthread_cond_broadcast,pthread_cond_wait,pthread_create,pthread_join")
{
    pthread_t t[3];
    s_ready = 0;
    s_woken = 0;
    for (int i = 0; i < 3; i++)
        PSX_REQUIRE(pthread_create(&t[i], NULL, waiter, NULL) == 0);
    int started = 0;
    for (int i = 0; i < 400 && started < 3; i++) {
        pthread_mutex_lock(&s_cm);
        started = s_woken;
        pthread_mutex_unlock(&s_cm);
        if (started < 3) psx_sleep_ms(5);
    }
    PSX_CHECK(started == 3);
    pthread_mutex_lock(&s_cm);
    s_ready = 1;
    PSX_CHECK(pthread_cond_broadcast(&s_cc) == 0);
    pthread_mutex_unlock(&s_cm);
    for (int i = 0; i < 3; i++) pthread_join(t[i], NULL);
    PSX_CHECK(s_woken == 303);
    return PSX_PASS;
}

PSX_CASE(thr_cond_timedwait, "pthread_cond_timedwait,pthread_cond_init,pthread_cond_destroy")
{
    pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t cv;
    PSX_REQUIRE(pthread_cond_init(&cv, NULL) == 0);
    pthread_mutex_lock(&m);
    struct timespec ts = after_ms(CLOCK_REALTIME, 60);
    long t0 = psx_now_ms();
    int rc = pthread_cond_timedwait(&cv, &m, &ts);
    long took = psx_now_ms() - t0;
    pthread_mutex_unlock(&m);
    PSX_CHECK(rc == ETIMEDOUT);
    PSX_CHECK(took >= 40 && took < 1500);
    PSX_CHECK(pthread_cond_destroy(&cv) == 0);
    return PSX_PASS;
}

static pthread_once_t s_once = PTHREAD_ONCE_INIT;
static volatile int s_once_runs;

static void once_init(void)
{
    s_once_runs++;
}

static void *once_caller(void *arg)
{
    (void)arg;
    pthread_once(&s_once, once_init);
    return NULL;
}

PSX_CASE(thr_once, "pthread_once,pthread_create,pthread_join")
{
    pthread_t t[3];
    for (int i = 0; i < 3; i++)
        PSX_REQUIRE(pthread_create(&t[i], NULL, once_caller, NULL) == 0);
    PSX_CHECK(pthread_once(&s_once, once_init) == 0);
    for (int i = 0; i < 3; i++) pthread_join(t[i], NULL);
    PSX_CHECK(s_once_runs == 1);
    return PSX_PASS;
}

static pthread_key_t s_key;
static volatile int s_key_seen[2];

static void *key_user(void *arg)
{
    int idx = (int)(intptr_t)arg;
    if (pthread_getspecific(s_key) != NULL) return NULL;
    pthread_setspecific(s_key, (void *)(intptr_t)(100 + idx));
    psx_sleep_ms(20);
    s_key_seen[idx] = (int)(intptr_t)pthread_getspecific(s_key);
    return NULL;
}

PSX_CASE(thr_keys, "pthread_key_create,pthread_key_delete,pthread_getspecific,pthread_setspecific,pthread_create,pthread_join")
{
    pthread_t t[2];
    PSX_REQUIRE(pthread_key_create(&s_key, NULL) == 0);
    PSX_CHECK(pthread_getspecific(s_key) == NULL);
    PSX_CHECK(pthread_setspecific(s_key, (void *)(intptr_t)5) == 0);
    s_key_seen[0] = s_key_seen[1] = 0;
    for (int i = 0; i < 2; i++)
        PSX_REQUIRE(pthread_create(&t[i], NULL, key_user, (void *)(intptr_t)i) == 0);
    for (int i = 0; i < 2; i++) pthread_join(t[i], NULL);
    PSX_CHECK(s_key_seen[0] == 100 && s_key_seen[1] == 101);
    PSX_CHECK((intptr_t)pthread_getspecific(s_key) == 5);
    PSX_CHECK(pthread_key_delete(s_key) == 0);
    return PSX_PASS;
}

static volatile int s_stop;

static void *cancellable(void *arg)
{
    (void)arg;
    s_flag = 1;
    while (!s_stop) {
        pthread_testcancel();
        psx_sleep_ms(5);
    }
    return NULL;
}

PSX_CASE(thr_cancel, "pthread_cancel,pthread_testcancel,pthread_setcancelstate,pthread_setcanceltype,pthread_create,pthread_join")
{
    pthread_t t;
    int old = -1;
    PSX_CHECK(pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &old) == 0);
    PSX_CHECK(old == PTHREAD_CANCEL_ENABLE);
    PSX_CHECK(pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, &old) == 0);
    PSX_CHECK(old == PTHREAD_CANCEL_DISABLE);
    PSX_CHECK(pthread_setcanceltype(PTHREAD_CANCEL_DEFERRED, &old) == 0);
    PSX_CHECK(old == PTHREAD_CANCEL_DEFERRED);

    s_flag = 0;
    s_stop = 0;
    PSX_REQUIRE(pthread_create(&t, NULL, cancellable, NULL) == 0);
    PSX_REQUIRE(psx_wait_flag(&s_flag, 1, WAIT_MS));
    int rc = pthread_cancel(t);
    /* Whatever cancel answered, the thread is ended and joined before the case
     * returns: a thread left running outlives its app. */
    if (rc != 0) s_stop = 1;
    void *out = NULL;
    PSX_CHECK(pthread_join(t, &out) == 0);
    s_stop = 1;
    PSX_NOSYS(rc);
    PSX_CHECK(rc == 0);
    PSX_CHECK(out == PTHREAD_CANCELED);
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_thr_create_join, &psx_d_thr_detach,        &psx_d_thr_stacksize,
    &psx_d_thr_exit,        &psx_d_thr_mutex,         &psx_d_thr_mutex_timedlock,
    &psx_d_thr_cond_signal, &psx_d_thr_cond_broadcast, &psx_d_thr_cond_timedwait,
    &psx_d_thr_once,        &psx_d_thr_keys,          &psx_d_thr_cancel,
};

PSX_MAIN("posixts_threads", s_cases)
