/*
 * test_posix_threads — board check for POSIX-03: cond vars, rwlocks, once, keys,
 * thread attributes, semaphores, clocks, and the stop matrix.
 *
 *   run test_posix_threads                     every check, ends with the count
 *   run -b test_posix_threads block <mode>     blocks on its own task for 30+ s
 *                                              in <mode>, then `kill` it:
 *                                              cond | sem | join | clock_nanosleep | sleep
 *   run test_posix_threads exit-main           pthread_exit(NULL) from app_main
 */

#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include <duneos/bin_args.h>

extern void duneos_exit(int code);
extern time_t timegm(struct tm *tm);
extern int  settimeofday(const struct timeval *tv, const void *tz);

#define USEC_PER_SEC    1000000LL
#define USEC_PER_MSEC   1000LL
#define NSEC_PER_USEC   1000L
#define ARGV_MAX        4
#define BLOCK_SECONDS   60
#define SPAWN_SLICE_US  10000
#define SPIN_LIMIT_MS   2000
#define ITEMS           1000
#define RING            8
#define BIG_STACK       8192
#define BIG_LOCAL       6144
#define HUGE_STACK      (1024 * 1024)
#define CLOCK_SHIFT_S   3600
#define LINE_MAX_CHARS  96
#define UNKNOWN_CLOCK   ((clockid_t)77)

static int s_checks;
static int s_failed;

static void check(const char *what, int ok)
{
    char line[LINE_MAX_CHARS];
    s_checks++;
    if (!ok) s_failed++;
    int n = snprintf(line, sizeof(line), "%s %s\r\n", ok ? "ok  " : "FAIL", what);
    write(STDOUT_FILENO, line, (size_t)n);
}

static int64_t now_us(clockid_t clk)
{
    struct timespec ts;
    clock_gettime(clk, &ts);
    return (int64_t)ts.tv_sec * USEC_PER_SEC + ts.tv_nsec / NSEC_PER_USEC;
}

static struct timespec at_us(int64_t us)
{
    struct timespec ts = { .tv_sec = (time_t)(us / USEC_PER_SEC),
                           .tv_nsec = (long)(us % USEC_PER_SEC) * NSEC_PER_USEC };
    return ts;
}

static void pause_us(long us)
{
    struct timespec ts = { .tv_sec = us / USEC_PER_SEC,
                           .tv_nsec = (us % USEC_PER_SEC) * NSEC_PER_USEC };
    nanosleep(&ts, NULL);
}

static int wait_flag(volatile int *flag, int want)
{
    for (int waited = 0; waited < SPIN_LIMIT_MS * 1000; waited += SPAWN_SLICE_US) {
        if (__atomic_load_n(flag, __ATOMIC_ACQUIRE) >= want) return 1;
        pause_us(SPAWN_SLICE_US);
    }
    return 0;
}

/* 1. producer and consumer over a cond var --------------------------------- */

static pthread_mutex_t s_q_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  s_q_not_empty = PTHREAD_COND_INITIALIZER;
static pthread_cond_t  s_q_not_full;
static int s_q[RING], s_q_head, s_q_count;
static long s_consumed_sum;
static int  s_consumed;

static void *consumer(void *arg)
{
    (void)arg;
    for (int i = 0; i < ITEMS; i++) {
        pthread_mutex_lock(&s_q_lock);
        while (s_q_count == 0) pthread_cond_wait(&s_q_not_empty, &s_q_lock);
        int v = s_q[s_q_head];
        s_q_head = (s_q_head + 1) % RING;
        s_q_count--;
        pthread_cond_signal(&s_q_not_full);
        pthread_mutex_unlock(&s_q_lock);
        s_consumed_sum += v;
        s_consumed++;
    }
    return NULL;
}

static void test_producer_consumer(void)
{
    pthread_t t;
    long sum = 0;
    pthread_cond_init(&s_q_not_full, NULL);
    int rc = pthread_create(&t, NULL, consumer, NULL);
    check("cond: consumer thread starts", rc == 0);
    if (rc) return;
    for (int i = 1; i <= ITEMS; i++) {
        pthread_mutex_lock(&s_q_lock);
        while (s_q_count == RING) pthread_cond_wait(&s_q_not_full, &s_q_lock);
        s_q[(s_q_head + s_q_count) % RING] = i;
        s_q_count++;
        sum += i;
        pthread_cond_signal(&s_q_not_empty);
        pthread_mutex_unlock(&s_q_lock);
    }
    pthread_join(t, NULL);
    check("cond: 1000 items, none lost", s_consumed == ITEMS && s_consumed_sum == sum);
    check("cond: destroy", pthread_cond_destroy(&s_q_not_full) == 0);
}

/* 2. a CLOCK_MONOTONIC cond ignores the wall clock ------------------------- */

static long s_clock_shifted_s;

static void *clock_mover(void *arg)
{
    (void)arg;
    pause_us(100 * USEC_PER_MSEC);
    struct timeval tv;
    gettimeofday(&tv, NULL);
    tv.tv_sec += CLOCK_SHIFT_S;
    if (settimeofday(&tv, NULL) == 0) s_clock_shifted_s = CLOCK_SHIFT_S;
    return NULL;
}

static void test_monotonic_cond(void)
{
    pthread_condattr_t attr;
    pthread_cond_t cond;
    pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    clockid_t got = 0;
    check("condattr: default clock is CLOCK_REALTIME",
          pthread_condattr_init(&attr) == 0 &&
          pthread_condattr_getclock(&attr, &got) == 0 && got == CLOCK_REALTIME);
    check("condattr: another clock is EINVAL",
          pthread_condattr_setclock(&attr, UNKNOWN_CLOCK) == EINVAL);
    check("condattr: CLOCK_MONOTONIC is kept",
          pthread_condattr_setclock(&attr, CLOCK_MONOTONIC) == 0 &&
          pthread_condattr_getclock(&attr, &got) == 0 && got == CLOCK_MONOTONIC);
    check("cond: init with the attribute", pthread_cond_init(&cond, &attr) == 0);
    pthread_condattr_destroy(&attr);

    pthread_t mover;
    s_clock_shifted_s = 0;
    pthread_create(&mover, NULL, clock_mover, NULL);
    int64_t start = now_us(CLOCK_MONOTONIC);
    struct timespec abs = at_us(start + 500 * USEC_PER_MSEC);
    pthread_mutex_lock(&lock);
    int rc = pthread_cond_timedwait(&cond, &lock, &abs);
    pthread_mutex_unlock(&lock);
    int64_t took_ms = (now_us(CLOCK_MONOTONIC) - start) / USEC_PER_MSEC;
    pthread_join(mover, NULL);
    if (s_clock_shifted_s) {
        struct timeval tv;
        gettimeofday(&tv, NULL);
        tv.tv_sec -= s_clock_shifted_s;
        settimeofday(&tv, NULL);
    }
    check("cond: the clock was moved during the wait", s_clock_shifted_s == CLOCK_SHIFT_S);
    check("cond: CLOCK_MONOTONIC timeout is ETIMEDOUT after 450-700 ms",
          rc == ETIMEDOUT && took_ms >= 450 && took_ms <= 700);
    pthread_cond_destroy(&cond);
}

/* 3. reader/writer lock ---------------------------------------------------- */

static pthread_rwlock_t s_rw = PTHREAD_RWLOCK_INITIALIZER;
static volatile int s_readers_in;
static volatile int s_readers_release;

static void *reader(void *arg)
{
    (void)arg;
    pthread_rwlock_rdlock(&s_rw);
    __atomic_add_fetch(&s_readers_in, 1, __ATOMIC_ACQ_REL);
    wait_flag(&s_readers_release, 1);
    pthread_rwlock_unlock(&s_rw);
    return NULL;
}

static void test_rwlock(void)
{
    pthread_t a, b;
    pthread_create(&a, NULL, reader, NULL);
    pthread_create(&b, NULL, reader, NULL);
    check("rwlock: two readers hold the lock together", wait_flag(&s_readers_in, 2));
    check("rwlock: a writer is excluded by the readers",
          pthread_rwlock_trywrlock(&s_rw) != 0);
    __atomic_store_n(&s_readers_release, 1, __ATOMIC_RELEASE);
    pthread_join(a, NULL);
    pthread_join(b, NULL);
    check("rwlock: the writer gets in once the readers are out",
          pthread_rwlock_wrlock(&s_rw) == 0);
    check("rwlock: a reader is excluded by the writer",
          pthread_rwlock_tryrdlock(&s_rw) != 0);
    pthread_rwlock_unlock(&s_rw);
    check("rwlock: destroy", pthread_rwlock_destroy(&s_rw) == 0);
}

/* 4. pthread_once ---------------------------------------------------------- */

#define ONCE_THREADS 4
static pthread_once_t s_once = PTHREAD_ONCE_INIT;
static volatile int s_once_runs;

static void once_routine(void)
{
    pause_us(20 * USEC_PER_MSEC);
    __atomic_add_fetch(&s_once_runs, 1, __ATOMIC_ACQ_REL);
}

static void *once_thread(void *arg)
{
    (void)arg;
    pthread_once(&s_once, once_routine);
    return NULL;
}

static void test_once(void)
{
    pthread_t t[ONCE_THREADS];
    int made = 0;
    for (int i = 0; i < ONCE_THREADS; i++)
        if (pthread_create(&t[i], NULL, once_thread, NULL) == 0) made++;
    for (int i = 0; i < made; i++) pthread_join(t[i], NULL);
    check("once: four threads, one run", made == ONCE_THREADS && s_once_runs == 1);
}

/* 5. keys ------------------------------------------------------------------ */

static pthread_key_t s_key;
static volatile int s_destructed;
static volatile int s_key_ok;

static void key_destructor(void *v)
{
    (void)v;
    __atomic_add_fetch(&s_destructed, 1, __ATOMIC_ACQ_REL);
}

static void *key_thread(void *arg)
{
    pthread_setspecific(s_key, arg);
    pause_us(30 * USEC_PER_MSEC);
    if (pthread_getspecific(s_key) == arg) __atomic_add_fetch(&s_key_ok, 1, __ATOMIC_ACQ_REL);
    return NULL;
}

static void test_keys(void)
{
    static int one = 1, two = 2;
    pthread_t a, b;
    check("key: create", pthread_key_create(&s_key, key_destructor) == 0);
    check("key: delete of a key never made is EINVAL",
          pthread_key_delete((pthread_key_t)0x7fff) == EINVAL);
    pthread_create(&a, NULL, key_thread, &one);
    pthread_create(&b, NULL, key_thread, &two);
    pthread_join(a, NULL);
    pthread_join(b, NULL);
    check("key: two threads, two values", s_key_ok == 2);
    check("key: the destructor ran at each thread's exit", s_destructed == 2);
    check("key: the main thread's value is its own",
          pthread_setspecific(s_key, &one) == 0 && pthread_getspecific(s_key) == &one);
    check("key: delete", pthread_key_delete(s_key) == 0);
}

/* 6-8. thread attributes --------------------------------------------------- */

static volatile int s_big_ok;
static volatile int s_detached_ran;

static void *big_stack_thread(void *arg)
{
    (void)arg;
    volatile unsigned char buf[BIG_LOCAL];
    for (unsigned i = 0; i < sizeof(buf); i++) buf[i] = (unsigned char)i;
    unsigned sum = 0;
    for (unsigned i = 0; i < sizeof(buf); i++) sum += buf[i];
    s_big_ok = sum != 0;
    return NULL;
}

static void *detached_thread(void *arg)
{
    (void)arg;
    __atomic_store_n(&s_detached_ran, 1, __ATOMIC_RELEASE);
    return NULL;
}

static void test_thread_attributes(void)
{
    pthread_attr_t attr;
    size_t size = 0;
    int state = -1;
    pthread_t t;

    pthread_attr_init(&attr);
    check("attr: setstacksize 8192", pthread_attr_setstacksize(&attr, BIG_STACK) == 0 &&
          pthread_attr_getstacksize(&attr, &size) == 0 && size == BIG_STACK);
    check("attr: a stack below the minimum is EINVAL",
          pthread_attr_setstacksize(&attr, 1) == EINVAL);
    check("attr: a 6 KiB local fits an 8 KiB stack",
          pthread_create(&t, &attr, big_stack_thread, NULL) == 0 &&
          pthread_join(t, NULL) == 0 && s_big_ok);

    pthread_attr_setstacksize(&attr, HUGE_STACK);
    int rc = pthread_create(&t, &attr, big_stack_thread, NULL);
    check("attr: a 1 MiB stack is refused, the board keeps running", rc != 0);

    pthread_attr_init(&attr);
    check("attr: detachstate", pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED) == 0 &&
          pthread_attr_getdetachstate(&attr, &state) == 0 && state == PTHREAD_CREATE_DETACHED);
    check("attr: a detached thread ends with no join",
          pthread_create(&t, &attr, detached_thread, NULL) == 0 && wait_flag(&s_detached_ran, 1));
    pthread_attr_destroy(&attr);

    pthread_mutexattr_t mattr;
    int type = -1;
    check("mutexattr: recursive type",
          pthread_mutexattr_init(&mattr) == 0 &&
          pthread_mutexattr_settype(&mattr, PTHREAD_MUTEX_RECURSIVE) == 0 &&
          pthread_mutexattr_gettype(&mattr, &type) == 0 && type == PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_t m;
    check("mutex: a recursive mutex locks twice",
          pthread_mutex_init(&m, &mattr) == 0 && pthread_mutex_lock(&m) == 0 &&
          pthread_mutex_lock(&m) == 0 && pthread_mutex_unlock(&m) == 0 &&
          pthread_mutex_unlock(&m) == 0);
    pthread_mutex_destroy(&m);
    pthread_mutexattr_destroy(&mattr);
}

/* 9-14. semaphore, clocks, cancellation, time ------------------------------ */

static void test_semaphore_and_clocks(void)
{
    sem_t sem;
    int value = -1;
    sem_init(&sem, 0, 1);
    check("sem: getvalue", sem_getvalue(&sem, &value) == 0 && value == 1);
    check("sem: wait takes it", sem_wait(&sem) == 0);

    int64_t start = now_us(CLOCK_REALTIME);
    struct timespec abs = at_us(start + 200 * USEC_PER_MSEC);
    errno = 0;
    int rc = sem_timedwait(&sem, &abs);
    int64_t took_ms = (now_us(CLOCK_REALTIME) - start) / USEC_PER_MSEC;
    check("sem: timedwait 200 ms is -1/ETIMEDOUT",
          rc == -1 && errno == ETIMEDOUT && took_ms >= 190 && took_ms <= 500);
    sem_destroy(&sem);

    start = now_us(CLOCK_MONOTONIC);
    abs = at_us(start + 300 * USEC_PER_MSEC);
    rc = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &abs, NULL);
    took_ms = (now_us(CLOCK_MONOTONIC) - start) / USEC_PER_MSEC;
    check("clock_nanosleep: absolute 300 ms returns 0 after 290-400 ms",
          rc == 0 && took_ms >= 290 && took_ms <= 400);
    abs = at_us(now_us(CLOCK_MONOTONIC) - USEC_PER_SEC);
    check("clock_nanosleep: a deadline in the past returns 0",
          clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &abs, NULL) == 0);
    struct timespec bad = { .tv_sec = 0, .tv_nsec = 1000000000L };
    check("clock_nanosleep: tv_nsec out of range is EINVAL",
          clock_nanosleep(CLOCK_MONOTONIC, 0, &bad, NULL) == EINVAL);

    struct timespec res = { .tv_sec = 9, .tv_nsec = 9 };
    check("clock_getres: CLOCK_MONOTONIC is 1 ms or finer",
          clock_getres(CLOCK_MONOTONIC, &res) == 0 && res.tv_sec == 0 &&
          res.tv_nsec <= 1000000L);
}

static void test_cancellation_and_time(void)
{
    int old = -1;
    check("cancel: pthread_cancel is ENOSYS", pthread_cancel(pthread_self()) == ENOSYS);
    check("cancel: the state set is the state reported",
          pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &old) == 0 &&
          old == PTHREAD_CANCEL_ENABLE &&
          pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, &old) == 0 &&
          old == PTHREAD_CANCEL_DISABLE);
    check("cancel: a bad state is EINVAL", pthread_setcancelstate(7, NULL) == EINVAL);
    pthread_testcancel();
    check("pthread_equal and pthread_self", pthread_equal(pthread_self(), pthread_self()));

    time_t zero = 0;
    struct tm tm;
    memset(&tm, 0xff, sizeof(tm));
    check("gmtime_r(0) is 1970-01-01 00:00:00",
          gmtime_r(&zero, &tm) == &tm && tm.tm_year == 70 && tm.tm_mon == 0 &&
          tm.tm_mday == 1 && tm.tm_hour == 0 && tm.tm_min == 0 && tm.tm_sec == 0);
    time_t now = time(NULL);
    struct timeval tv;
    gettimeofday(&tv, NULL);
    check("time() follows gettimeofday", now >= tv.tv_sec - 1 && now <= tv.tv_sec + 1);
}

/* Calendar time and the zone (slice B) -------------------------------------- */

#define NOV_2023        1700000000L
#define JUL_2023        1690000000L
#define CAL_THREADS     3
#define CAL_ROUNDS      200

static void *calendar_worker(void *arg)
{
    intptr_t bad = 0;
    for (int i = 0; i < CAL_ROUNDS; i++) {
        time_t t = NOV_2023 + i * 3600L, back;
        struct tm tm;
        char out[32];
        localtime_r(&t, &tm);
        back = mktime(&tm);
        if (back != t) bad++;
        if (strftime(out, sizeof(out), "%H:%M", &tm) != 5) bad++;
    }
    (void)arg;
    return (void *)bad;
}

static void test_calendar(void)
{
    time_t t = NOV_2023;
    struct tm tm;
    char out[64];

    gmtime_r(&t, &tm);
    size_t n = strftime(out, sizeof(out), "%Y-%m-%d", &tm);
    check("strftime(%Y-%m-%d, gmtime_r(1700000000)) is 2023-11-14",
          n == 10 && !strcmp(out, "2023-11-14"));
    check("strftime %H:%M:%S %a %b", strftime(out, sizeof(out), "%H:%M:%S %a %b", &tm) > 0 &&
          !strcmp(out, "22:13:20 Tue Nov"));
    check("strftime refuses a buffer that is too small",
          strftime(out, 4, "%Y-%m-%d", &tm) == 0);
    check("asctime_r", asctime_r(&tm, out) == out && !strcmp(out, "Tue Nov 14 22:13:20 2023\n"));
    check("timegm(gmtime_r(t)) is t", timegm(&tm) == t);

    unsetenv("TZ");
    tzset();
    localtime_r(&t, &tm);
    check("TZ unset: localtime_r is UTC", tm.tm_hour == 22 && tm.tm_isdst == 0);

    setenv("TZ", "EST5", 1);
    tzset();
    localtime_r(&t, &tm);
    check("TZ=EST5: 17:13:20, no DST", tm.tm_hour == 17 && tm.tm_min == 13 && tm.tm_isdst == 0);
    check("TZ=EST5: mktime(localtime_r(t)) is t", mktime(&tm) == t);

    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
    tzset();
    localtime_r(&t, &tm);
    check("TZ=CET: November is 23:13:20 standard time",
          tm.tm_hour == 23 && tm.tm_isdst == 0);
    time_t summer = JUL_2023;
    localtime_r(&summer, &tm);
    check("TZ=CET: July is 06:26:40 daylight time", tm.tm_hour == 6 && tm.tm_min == 26 &&
          tm.tm_isdst == 1);
    check("TZ=CET: strftime %Z names the zone",
          strftime(out, sizeof(out), "%Z", &tm) > 0 && !strcmp(out, "CEST"));
    check("TZ=CET: mktime(localtime_r(t)) is t", mktime(&tm) == summer);
    struct tm *lt = localtime(&t);
    check("localtime returns the static struct", lt != NULL && lt->tm_hour == 23);
    char *c = ctime(&t);
    check("ctime follows the zone", c && !strcmp(c, "Tue Nov 14 23:13:20 2023\n"));

    pthread_t th[CAL_THREADS];
    int made = 0;
    for (int i = 0; i < CAL_THREADS; i++)
        if (pthread_create(&th[i], NULL, calendar_worker, NULL) == 0) made++;
    intptr_t bad = made == CAL_THREADS ? 0 : 1;
    for (int i = 0; i < made; i++) {
        void *r = NULL;
        pthread_join(th[i], &r);
        bad += (intptr_t)r;
    }
    check("three threads convert and format together, none wrong", bad == 0);

    unsetenv("TZ");
    tzset();
}

/* The stop matrix and pthread_exit ----------------------------------------- */

static void *sleeper(void *arg)
{
    (void)arg;
    sleep(BLOCK_SECONDS);
    return NULL;
}

static int block(const char *mode)
{
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static pthread_cond_t cond = PTHREAD_COND_INITIALIZER;
    sem_t sem;
    struct timespec rel = { .tv_sec = BLOCK_SECONDS, .tv_nsec = 0 };

    if (!strcmp(mode, "cond")) {
        pthread_mutex_lock(&lock);
        pthread_cond_wait(&cond, &lock);
    } else if (!strcmp(mode, "sem")) {
        sem_init(&sem, 0, 0);
        sem_wait(&sem);
    } else if (!strcmp(mode, "join")) {
        pthread_t t;
        if (pthread_create(&t, NULL, sleeper, NULL) != 0) return 1;
        pthread_join(t, NULL);
    } else if (!strcmp(mode, "clock_nanosleep")) {
        clock_nanosleep(CLOCK_MONOTONIC, 0, &rel, NULL);
    } else if (!strcmp(mode, "sleep")) {
        sleep(BLOCK_SECONDS);
    } else {
        return 2;
    }
    return 0;
}

void app_main(void)
{
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[ARGV_MAX];
    char *cwd;
    int argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, ARGV_MAX);

    if (argc >= 3 && !strcmp(argv[1], "block")) duneos_exit(block(argv[2]));
    if (argc >= 2 && !strcmp(argv[1], "exit-main")) {
        write(STDOUT_FILENO, "pthread_exit from app_main\r\n", 28);
        pthread_exit(NULL);
    }

    test_producer_consumer();
    test_monotonic_cond();
    test_rwlock();
    test_once();
    test_keys();
    test_thread_attributes();
    test_semaphore_and_clocks();
    test_cancellation_and_time();
    test_calendar();

    char line[LINE_MAX_CHARS];
    int n = snprintf(line, sizeof(line), "test_posix_threads: %d checks, %d failed\r\n",
                     s_checks, s_failed);
    write(STDOUT_FILENO, line, (size_t)n);
    duneos_exit(s_failed ? 1 : 0);
}
