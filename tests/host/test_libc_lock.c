/* The C library's locks (platform/esp_idf/esp_libc/lock.c) over mutexes this file counts. */
#include <pthread.h>
#include <setjmp.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/lock.h>

#include "duneos/osal.h"
#include "tassert.h"

typedef struct { pthread_mutex_t m; atomic_int depth; bool recursive; } fake_t;

static bool       g_tasks = true, g_isr;
static atomic_int g_live, g_made;
static jmp_buf    g_aborted;
static int        g_task;

osal_task_t osal_task_current(void) { return g_tasks ? (osal_task_t)&g_task : NULL; }
bool        osal_in_isr(void)       { return g_isr; }

/* lock.c is built with -Dabort=fake_abort. */
void fake_abort(void);
void fake_abort(void) { longjmp(g_aborted, 1); }

static fake_t *make(bool recursive)
{
    fake_t *f = calloc(1, sizeof(*f));
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, recursive ? PTHREAD_MUTEX_RECURSIVE : PTHREAD_MUTEX_ERRORCHECK);
    pthread_mutex_init(&f->m, &a);
    f->recursive = recursive;
    g_live++;
    g_made++;
    return f;
}

static void drop(void *p, bool recursive)
{
    fake_t *f = p;
    CHECK(f->recursive == recursive);
    CHECK_INT(f->depth, 0);
    pthread_mutex_destroy(&f->m);
    free(f);
    g_live--;
}

static int take(void *p, bool recursive, bool wait)
{
    fake_t *f = p;
    CHECK(f->recursive == recursive);
    int r = wait ? pthread_mutex_lock(&f->m) : pthread_mutex_trylock(&f->m);
    if (r == 0) f->depth++;
    return -r;
}

static int give(void *p, bool recursive)
{
    fake_t *f = p;
    CHECK(f->recursive == recursive);
    f->depth--;
    return -pthread_mutex_unlock(&f->m);
}

osal_mutex_t  osal_mutex_create(void)                         { return make(false); }
int           osal_mutex_lock(osal_mutex_t m)                 { return take(m, false, true); }
int           osal_mutex_trylock(osal_mutex_t m)              { return take(m, false, false); }
int           osal_mutex_unlock(osal_mutex_t m)               { return give(m, false); }
void          osal_mutex_destroy(osal_mutex_t m)              { drop(m, false); }
osal_rmutex_t osal_rmutex_create(void)                        { return make(true); }
int           osal_rmutex_lock(osal_rmutex_t m, uint32_t ms)  { return take(m, true, ms != 0); }
int           osal_rmutex_unlock(osal_rmutex_t m)             { return give(m, true); }
void          osal_rmutex_destroy(osal_rmutex_t m)            { drop(m, true); }

extern struct __lock __lock___libc_recursive_mutex;
#define LIBRARY (&__lock___libc_recursive_mutex)

static _lock_t    g_shared;
static long       g_count;
static atomic_int g_go;

static void *worker(void *arg)
{
    (void)arg;
    while (!g_go) continue;
    for (int i = 0; i < 20000; i++) {
        _lock_acquire(&g_shared);
        g_count++;
        _lock_release(&g_shared);
    }
    return NULL;
}

static void *takes(void *arg)
{
    *(int *)arg = __retarget_lock_try_acquire_recursive(LIBRARY);
    return NULL;
}

int main(void)
{
    /* Before the first task nothing is made, everything succeeds. */
    g_tasks = false;
    _lock_t early = NULL;
    _lock_acquire(&early);
    CHECK_INT(_lock_try_acquire_recursive(&early), 0);
    _lock_release(&early);
    __retarget_lock_acquire_recursive(LIBRARY);
    CHECK_INT(g_made, 0);
    g_tasks = true;
    __retarget_lock_release_recursive(LIBRARY);     /* taken before, given after: no mutex yet */
    CHECK_INT(g_made, 0);

    /* The library's own lock, recursive, made once. */
    __retarget_lock_acquire_recursive(LIBRARY);
    __retarget_lock_acquire_recursive(LIBRARY);
    CHECK_INT(g_made, 1);
    int       other = 0;
    pthread_t t;
    pthread_create(&t, NULL, takes, &other);
    pthread_join(t, NULL);
    CHECK_INT(other, -1);
    __retarget_lock_release_recursive(LIBRARY);
    __retarget_lock_release_recursive(LIBRARY);

    /* One a stream makes for itself: by value, then closed. */
    _LOCK_T s;
    memset(&s, 0xa5, sizeof(s));
    __retarget_lock_init_recursive(&s);
    CHECK_INT(__retarget_lock_try_acquire_recursive(s), 0);
    CHECK_INT(__retarget_lock_try_acquire_recursive(s), 0);
    __retarget_lock_release_recursive(s);
    __retarget_lock_release_recursive(s);
    __retarget_lock_close_recursive(s);
    CHECK_INT(g_live, 1);

    /* First use from many threads at once: one mutex stays, no count is lost. */
    pthread_t w[8];
    for (int i = 0; i < 8; i++) pthread_create(&w[i], NULL, worker, NULL);
    g_go = 1;
    for (int i = 0; i < 8; i++) pthread_join(w[i], NULL);
    CHECK_INT((int)g_count, 160000);
    CHECK_INT(g_live, 2);
    _lock_close(&g_shared);
    CHECK(g_shared == NULL);
    CHECK_INT(g_live, 1);

    /* An interrupt: at once or not at all. */
    _lock_init(&g_shared);
    g_isr = true;
    CHECK_INT(_lock_try_acquire(&g_shared), 0);
    CHECK_INT(_lock_try_acquire(&g_shared), -1);
    volatile int aborts = 0;
    if (setjmp(g_aborted) == 0) _lock_acquire(&g_shared);
    else aborts++;
    if (setjmp(g_aborted) == 0) _lock_acquire_recursive(&early);
    else aborts++;
    CHECK_INT(aborts, 2);
    g_isr = false;
    _lock_release(&g_shared);
    _lock_close(&g_shared);
    CHECK_INT(g_live, 1);
    return t_report("test_libc_lock");
}
