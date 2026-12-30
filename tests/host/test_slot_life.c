/*
 * The life of an app slot (slot_life.c), the shipped source, between two threads that launch and reap
 * apps with real blocks: under AddressSanitizer, a stack freed while its app lives is found. The order
 * the supervisor had before, the slot free first and its stack after, runs in a child process that must die.
 */
#include "duneos/slot_life.h"

#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

#include "tassert.h"

#define SLOTS 6
#define STACK 5200

typedef struct {
    duneos_slot_life_t life;
    unsigned char     *stack;
} slot_t;

static slot_t          s_slot[SLOTS];
static int             s_running;
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;

static void lock(void)   { pthread_mutex_lock(&s_lock); }
static void unlock(void) { pthread_mutex_unlock(&s_lock); }

static slot_t *launch(void)
{
    lock();
    slot_t *s = NULL;
    for (int i = 0; i < SLOTS && !s; i++)
        if (duneos_slot_take(&s_slot[i].life)) s = &s_slot[i];
    unlock();
    if (!s) return NULL;
    s->stack = malloc(STACK);
    memset(s->stack, 0xa5, STACK);
    lock();
    duneos_slot_run(&s->life, &s_running);
    unlock();
    return s;
}

/* `between`: what another task does after the app is gone and before its memory is freed. */
static void reap(slot_t *s, void (*between)(void), bool old_order)
{
    lock();
    duneos_slot_end(&s->life);
    if (old_order) duneos_slot_give_back(&s->life, &s_running);
    unlock();
    if (between) between();
    free(s->stack);
    s->stack = NULL;
    if (old_order) return;
    lock();
    duneos_slot_give_back(&s->life, &s_running);
    unlock();
}

static bool alive(const slot_t *s)
{
    for (int i = 0; i < STACK; i++)
        if (s->stack[i] != 0xa5) return false;
    return true;
}

/* ---- one launch in the middle of a reap, each on its own thread ---------------- */

static slot_t *s_next;

static void *launcher(void *arg)
{
    (void)arg;
    s_next = launch();
    return NULL;
}

static void launch_elsewhere(void)
{
    pthread_t t;
    pthread_create(&t, NULL, launcher, NULL);
    pthread_join(t, NULL);
}

static void launch_during_a_reap(bool old_order)
{
    slot_t *first = launch();
    reap(first, launch_elsewhere, old_order);
    CHECK(s_next != NULL && s_next->stack != NULL && alive(s_next));
    CHECK(s_next != first);
}

static void test_a_launch_during_a_reap(void)
{
    launch_during_a_reap(false);
    CHECK_INT(s_running, 1);
    reap(s_next, NULL, false);
    CHECK_INT(s_running, 0);
    for (int i = 0; i < SLOTS; i++) CHECK(duneos_slot_is_free(&s_slot[i].life));
}

static void test_the_old_order_dies(void)
{
    fflush(NULL);
    pid_t p = fork();
    if (p == 0) {
        int null = open("/dev/null", O_WRONLY);
        dup2(null, 2);
        t_fail = 0;
        launch_during_a_reap(true);
        _exit(t_fail ? 1 : 0);
    }
    int st = 0;
    waitpid(p, &st, 0);
    CHECK(!WIFEXITED(st) || WEXITSTATUS(st) != 0);
}

/* ---- both at once, as they come ------------------------------------------------- */

#define ROUNDS 20000

static slot_t         *s_ring[SLOTS];
static int             s_in, s_out;
static volatile bool   s_done;

static void *reaper(void *arg)
{
    int *bad = arg;
    for (;;) {
        lock();
        slot_t *s = s_out < s_in ? s_ring[s_out % SLOTS] : NULL;
        if (s) s_out++;
        bool over = !s && s_done;
        unlock();
        if (over) return NULL;
        if (!s) { sched_yield(); continue; }
        if (!alive(s)) (*bad)++;
        reap(s, NULL, false);
    }
}

static void test_launches_and_reaps_at_once(void)
{
    int bad = 0, launched = 0, most = 0;
    pthread_t t;
    pthread_create(&t, NULL, reaper, &bad);
    while (launched < ROUNDS) {
        slot_t *s = launch();
        if (!s) { sched_yield(); continue; }
        launched++;
        lock();
        if (s_running > most) most = s_running;
        s_ring[s_in % SLOTS] = s;
        s_in++;
        unlock();
    }
    lock();
    s_done = true;
    unlock();
    pthread_join(t, NULL);
    CHECK_INT(bad, 0);
    CHECK(most <= SLOTS);
    CHECK_INT(s_running, 0);
    for (int i = 0; i < SLOTS; i++) CHECK(duneos_slot_is_free(&s_slot[i].life) && !s_slot[i].stack);
}

/* ---- the states ------------------------------------------------------------------ */

static void test_a_failed_launch_is_never_counted(void)
{
    duneos_slot_life_t s = { 0 };
    int n = 3;
    CHECK(duneos_slot_take(&s));
    CHECK(!duneos_slot_take(&s));
    duneos_slot_give_back(&s, &n);
    CHECK_INT(n, 3);
    CHECK(duneos_slot_take(&s));
    duneos_slot_run(&s, &n);
    duneos_slot_run(&s, &n);
    CHECK_INT(n, 4);
    duneos_slot_give_back(&s, &n);      /* its task could not be created */
    CHECK_INT(n, 3);
    CHECK(duneos_slot_is_free(&s));
}

static void test_the_count_drops_with_the_memory(void)
{
    duneos_slot_life_t s = { 0 };
    int n = 0;
    CHECK(duneos_slot_take(&s));
    duneos_slot_run(&s, &n);
    duneos_slot_end(&s);
    CHECK(!s.active);
    CHECK_INT(n, 1);
    CHECK(!duneos_slot_take(&s));
    duneos_slot_give_back(&s, &n);
    duneos_slot_give_back(&s, &n);
    CHECK_INT(n, 0);
}

static void test_a_stopped_record_is_kept(void)
{
    duneos_slot_life_t s = { 0 };
    int n = 0;
    CHECK(duneos_slot_take(&s));
    duneos_slot_run(&s, &n);
    s.stopped = true;
    duneos_slot_end(&s);
    s.stopped = false;                  /* started again while its last instance is still reaped */
    CHECK(!duneos_slot_take(&s));
    s.stopped = true;
    duneos_slot_give_back(&s, &n);
    CHECK(!duneos_slot_take(&s));
    s.stopped = false;
    CHECK(duneos_slot_take(&s));
}

int main(void)
{
    test_a_failed_launch_is_never_counted();
    test_the_count_drops_with_the_memory();
    test_a_stopped_record_is_kept();
    test_a_launch_during_a_reap();
    test_the_old_order_dies();
    test_launches_and_reaps_at_once();
    return t_report("test_slot_life");
}
