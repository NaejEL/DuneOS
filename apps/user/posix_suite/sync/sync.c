#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdint.h>
#include <time.h>

#include "../harness/psx.h"

#define WAIT_MS 2000
#define ITEMS   50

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

PSX_CASE(sync_sem_counting, "sem_init,sem_destroy,sem_post,sem_wait,sem_trywait,sem_getvalue")
{
    sem_t s;
    int v = -1;
    PSX_REQUIRE(sem_init(&s, 0, 2) == 0);
    PSX_CHECK(sem_getvalue(&s, &v) == 0 && v == 2);
    PSX_CHECK(sem_wait(&s) == 0);
    PSX_CHECK(sem_trywait(&s) == 0);
    errno = 0;
    PSX_CHECK(sem_trywait(&s) == -1 && errno == EAGAIN);
    PSX_CHECK(sem_getvalue(&s, &v) == 0 && v == 0);
    PSX_CHECK(sem_post(&s) == 0);
    PSX_CHECK(sem_post(&s) == 0);
    PSX_CHECK(sem_getvalue(&s, &v) == 0 && v == 2);
    PSX_CHECK(sem_destroy(&s) == 0);
    return PSX_PASS;
}

PSX_CASE(sync_sem_timedwait, "sem_timedwait,sem_init,sem_destroy,sem_post")
{
    sem_t s;
    PSX_REQUIRE(sem_init(&s, 0, 0) == 0);
    struct timespec ts = after_ms(CLOCK_REALTIME, 60);
    long t0 = psx_now_ms();
    errno = 0;
    PSX_CHECK(sem_timedwait(&s, &ts) == -1 && errno == ETIMEDOUT);
    long took = psx_now_ms() - t0;
    PSX_CHECK(took >= 40 && took < 1500);
    PSX_CHECK(sem_post(&s) == 0);
    ts = after_ms(CLOCK_REALTIME, 500);
    PSX_CHECK(sem_timedwait(&s, &ts) == 0);
    PSX_CHECK(sem_destroy(&s) == 0);
    return PSX_PASS;
}

static sem_t s_items, s_slots;
static volatile long s_sum;

static void *consumer(void *arg)
{
    (void)arg;
    for (int i = 0; i < ITEMS; i++) {
        sem_wait(&s_items);
        s_sum += i + 1;
        sem_post(&s_slots);
    }
    return NULL;
}

PSX_CASE(sync_sem_threads, "sem_wait,sem_post,sem_init,sem_destroy,pthread_create,pthread_join")
{
    pthread_t t;
    s_sum = 0;
    PSX_REQUIRE(sem_init(&s_items, 0, 0) == 0);
    PSX_REQUIRE(sem_init(&s_slots, 0, 1) == 0);
    PSX_REQUIRE(pthread_create(&t, NULL, consumer, NULL) == 0);
    for (int i = 0; i < ITEMS; i++) {
        sem_wait(&s_slots);
        sem_post(&s_items);
    }
    PSX_CHECK(pthread_join(t, NULL) == 0);
    PSX_CHECK(s_sum == (long)ITEMS * (ITEMS + 1) / 2);
    sem_destroy(&s_items);
    sem_destroy(&s_slots);
    return PSX_PASS;
}

PSX_CASE(sync_rwlock_basic, "pthread_rwlock_init,pthread_rwlock_destroy,pthread_rwlock_rdlock,pthread_rwlock_wrlock,pthread_rwlock_unlock,pthread_rwlockattr_init,pthread_rwlockattr_destroy")
{
    pthread_rwlockattr_t ra;
    pthread_rwlock_t rw;
    PSX_CHECK(pthread_rwlockattr_init(&ra) == 0);
    PSX_CHECK(pthread_rwlock_init(&rw, &ra) == 0);
    PSX_CHECK(pthread_rwlockattr_destroy(&ra) == 0);
    PSX_CHECK(pthread_rwlock_rdlock(&rw) == 0);
    PSX_CHECK(pthread_rwlock_rdlock(&rw) == 0);
    PSX_CHECK(pthread_rwlock_unlock(&rw) == 0);
    PSX_CHECK(pthread_rwlock_unlock(&rw) == 0);
    PSX_CHECK(pthread_rwlock_wrlock(&rw) == 0);
    PSX_CHECK(pthread_rwlock_unlock(&rw) == 0);
    PSX_CHECK(pthread_rwlock_destroy(&rw) == 0);
    return PSX_PASS;
}

PSX_CASE(sync_rwlock_try, "pthread_rwlock_tryrdlock,pthread_rwlock_trywrlock,pthread_rwlock_rdlock,pthread_rwlock_wrlock,pthread_rwlock_unlock,pthread_rwlock_init,pthread_rwlock_destroy")
{
    pthread_rwlock_t rw;
    PSX_REQUIRE(pthread_rwlock_init(&rw, NULL) == 0);
    PSX_CHECK(pthread_rwlock_rdlock(&rw) == 0);
    PSX_CHECK(pthread_rwlock_tryrdlock(&rw) == 0);
    PSX_CHECK(pthread_rwlock_trywrlock(&rw) == EBUSY);
    PSX_CHECK(pthread_rwlock_unlock(&rw) == 0);
    PSX_CHECK(pthread_rwlock_unlock(&rw) == 0);
    PSX_CHECK(pthread_rwlock_wrlock(&rw) == 0);
    PSX_CHECK(pthread_rwlock_tryrdlock(&rw) == EBUSY);
    PSX_CHECK(pthread_rwlock_trywrlock(&rw) == EBUSY);
    PSX_CHECK(pthread_rwlock_unlock(&rw) == 0);
    PSX_CHECK(pthread_rwlock_trywrlock(&rw) == 0);
    PSX_CHECK(pthread_rwlock_unlock(&rw) == 0);
    PSX_CHECK(pthread_rwlock_destroy(&rw) == 0);
    return PSX_PASS;
}

static pthread_rwlock_t s_rw = PTHREAD_RWLOCK_INITIALIZER;
static volatile int s_held;
static volatile int s_release;

static void *write_holder(void *arg)
{
    (void)arg;
    pthread_rwlock_wrlock(&s_rw);
    __atomic_store_n(&s_held, 1, __ATOMIC_RELEASE);
    psx_wait_flag(&s_release, 1, WAIT_MS * 2);
    pthread_rwlock_unlock(&s_rw);
    return NULL;
}

PSX_CASE(sync_rwlock_timed, "pthread_rwlock_timedrdlock,pthread_rwlock_timedwrlock,pthread_rwlock_unlock,pthread_create,pthread_join")
{
    pthread_t t;
    s_held = 0;
    s_release = 0;
    PSX_REQUIRE(pthread_create(&t, NULL, write_holder, NULL) == 0);
    PSX_REQUIRE(psx_wait_flag(&s_held, 1, WAIT_MS));
    struct timespec ts = after_ms(CLOCK_REALTIME, 60);
    PSX_CHECK(pthread_rwlock_timedrdlock(&s_rw, &ts) == ETIMEDOUT);
    ts = after_ms(CLOCK_REALTIME, 60);
    PSX_CHECK(pthread_rwlock_timedwrlock(&s_rw, &ts) == ETIMEDOUT);
    __atomic_store_n(&s_release, 1, __ATOMIC_RELEASE);
    PSX_CHECK(pthread_join(t, NULL) == 0);
    ts = after_ms(CLOCK_REALTIME, 500);
    PSX_CHECK(pthread_rwlock_timedrdlock(&s_rw, &ts) == 0);
    PSX_CHECK(pthread_rwlock_unlock(&s_rw) == 0);
    ts = after_ms(CLOCK_REALTIME, 500);
    PSX_CHECK(pthread_rwlock_timedwrlock(&s_rw, &ts) == 0);
    PSX_CHECK(pthread_rwlock_unlock(&s_rw) == 0);
    return PSX_PASS;
}

PSX_CASE(sync_condattr_clock, "pthread_condattr_setclock,pthread_condattr_getclock,pthread_condattr_init,pthread_condattr_destroy,pthread_cond_init,pthread_cond_timedwait,pthread_cond_destroy")
{
    pthread_condattr_t ca;
    pthread_cond_t cv;
    pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
    clockid_t clk = CLOCK_REALTIME;
    PSX_REQUIRE(pthread_condattr_init(&ca) == 0);
    PSX_CHECK(pthread_condattr_getclock(&ca, &clk) == 0);
    PSX_CHECK(clk == CLOCK_REALTIME);
    PSX_CHECK(pthread_condattr_setclock(&ca, CLOCK_MONOTONIC) == 0);
    PSX_CHECK(pthread_condattr_getclock(&ca, &clk) == 0);
    PSX_CHECK(clk == CLOCK_MONOTONIC);
    PSX_CHECK(pthread_cond_init(&cv, &ca) == 0);
    pthread_mutex_lock(&m);
    struct timespec ts = after_ms(CLOCK_MONOTONIC, 60);
    long t0 = psx_now_ms();
    int rc = pthread_cond_timedwait(&cv, &m, &ts);
    long took = psx_now_ms() - t0;
    pthread_mutex_unlock(&m);
    PSX_CHECK(rc == ETIMEDOUT);
    PSX_CHECK(took >= 40 && took < 1500);
    PSX_CHECK(pthread_cond_destroy(&cv) == 0);
    PSX_CHECK(pthread_condattr_destroy(&ca) == 0);
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_sync_sem_counting, &psx_d_sync_sem_timedwait, &psx_d_sync_sem_threads,
    &psx_d_sync_rwlock_basic, &psx_d_sync_rwlock_try,   &psx_d_sync_rwlock_timed,
    &psx_d_sync_condattr_clock,
};

PSX_MAIN("posixts_sync", s_cases)
