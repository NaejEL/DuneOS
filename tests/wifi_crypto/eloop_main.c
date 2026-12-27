/* The supplicant's event loop on the PC's OSAL. The handlers run in one task, as esp_wifi_ipc_internal() runs them in
 * the WiFi task on the chip. */
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>

#include "utils/includes.h"
#include "utils/common.h"
#include "utils/eloop.h"
#include "esp_wifi_driver.h"

#include "duneos/hal_time.h"
#include "duneos/osal.h"

const wifi_osi_funcs_t *wifi_funcs;
static _Atomic int s_failed, s_checks;
#define CHECK(x) do { s_checks++; if (!(x)) { s_failed++; printf("FAILED line %d: %s\n", __LINE__, #x); } } while (0)

uint64_t duneos_hal_monotonic_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

/* The wall clock hostap would have used, ten years ahead after a step. */
int os_get_time(struct os_time *t) { t->sec = time(NULL) + 315360000; t->usec = 0; return 0; }

/* The WiFi task and its queue. */
static pthread_mutex_t s_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_cv = PTHREAD_COND_INITIALIZER;
static wifi_ipc_config_t s_call;
static int s_posted;

int esp_wifi_ipc_internal(wifi_ipc_config_t *cfg, bool sync)
{
    CHECK(!sync);
    pthread_mutex_lock(&s_m);
    s_call = *cfg;
    s_posted++;
    pthread_cond_signal(&s_cv);
    pthread_mutex_unlock(&s_m);
    return 0;
}

static void *wifi_task(void *arg)
{
    for (;;) {
        pthread_mutex_lock(&s_m);
        while (!s_posted) pthread_cond_wait(&s_cv, &s_m);
        s_posted--;
        wifi_ipc_config_t call = s_call;
        pthread_mutex_unlock(&s_m);
        call.fn(call.arg);
    }
    return arg;
}

static _Atomic char s_order[32];
static _Atomic int s_n, s_in_handler, s_chain;
static void mark(void *eloop, void *user)
{
    (void)eloop;
    s_order[s_n] = *(char *)user;
    s_n++;
}
static void slow(void *a, void *b) { (void)a; (void)b; s_in_handler = 1; osal_delay_ms(80); s_in_handler = 2; }
static void again(void *a, void *b)
{
    if (++s_chain < 5) CHECK(eloop_register_timeout(0, 2000, again, a, b) == 0);
    CHECK(eloop_cancel_timeout(mark, a, "z") == (s_chain == 1));  /* a handler may cancel another */
}

static _Atomic int s_stop, s_fired;
static void tick(void *a, void *b) { (void)a; (void)b; s_fired++; }
static void *hammer(void *arg)
{
    while (!s_stop) {
        eloop_register_timeout(0, 300, tick, arg, NULL);
        if (rand() % 3 == 0) eloop_cancel_timeout(tick, arg, ELOOP_ALL_CTX);
        nanosleep(&(struct timespec){ 0, 50000 }, NULL);
    }
    return NULL;
}

int main(void)
{
    int ctx, other;
    pthread_t w;
    pthread_create(&w, NULL, wifi_task, NULL);
    CHECK(eloop_register_timeout(0, 0, mark, &ctx, "x") < 0);
    CHECK(eloop_cancel_timeout(mark, &ctx, "x") == 0);
    eloop_destroy();
    CHECK(eloop_init() == 0 && eloop_init() == 0);

    uint64_t t = duneos_hal_monotonic_us();
    CHECK(!eloop_register_timeout(0, 60000, mark, &ctx, "c"));
    CHECK(!eloop_register_timeout(0, 20000, mark, &ctx, "a"));
    CHECK(!eloop_register_timeout(0, 40000, mark, &ctx, "b"));
    CHECK(!eloop_register_timeout(0, 40000, mark, &ctx, "B"));  /* the same moment or later: in the order given */
    CHECK(!eloop_register_timeout(3000, 0, mark, &ctx, "never"));
    CHECK(eloop_is_timeout_registered(mark, &ctx, "never") && !eloop_is_timeout_registered(mark, &other, "never"));
    osal_delay_ms(10);
    CHECK(s_n == 0);
    while (s_n < 4 && duneos_hal_monotonic_us() - t < 2000000) osal_delay_ms(1);
    CHECK(s_order[0] == 'a' && s_order[1] == 'b' && s_order[2] == 'B' && s_order[3] == 'c' && duneos_hal_monotonic_us() - t >= 60000);
    CHECK(eloop_cancel_timeout(mark, &ctx, "never") == 1 && !eloop_is_timeout_registered(mark, &ctx, "never"));

    for (int i = 0; i < 3; i++) eloop_register_timeout(100, 0, mark, i ? &ctx : &other, i == 2 ? "p" : "q");
    CHECK(eloop_cancel_timeout(mark, &ctx, ELOOP_ALL_CTX) == 2);
    CHECK(eloop_cancel_timeout(mark, ELOOP_ALL_CTX, ELOOP_ALL_CTX) == 1);

    eloop_register_timeout(5, 0, mark, &ctx, "z");
    eloop_register_timeout(0, 0, again, &ctx, NULL);
    for (int i = 0; i < 2000 && s_chain < 5; i++) osal_delay_ms(1);
    CHECK(s_chain == 5);

    /* destroy waits for the handler that runs, and drops the rest */
    eloop_register_timeout(0, 0, slow, NULL, NULL);
    eloop_register_timeout(0, 100, mark, &ctx, "late");
    while (!s_in_handler) osal_delay_ms(1);
    int before = s_n;
    eloop_destroy();
    CHECK(s_in_handler == 2);
    CHECK(eloop_register_timeout(0, 0, mark, &ctx, "x") < 0);
    osal_delay_ms(20);
    CHECK(s_n == before);

    for (int round = 0; round < 30; round++) {
        CHECK(eloop_init() == 0);
        s_stop = 0;
        pthread_t a, b;
        pthread_create(&a, NULL, hammer, &ctx);
        pthread_create(&b, NULL, hammer, &other);
        osal_delay_ms(10);
        if (round & 1) eloop_destroy();  /* under the feet of both */
        s_stop = 1;
        pthread_join(a, NULL);
        pthread_join(b, NULL);
        eloop_destroy();
    }
    CHECK(s_fired > 0);
    printf("eloop %s: %d checks, %d failed, %d timeouts under load\n", s_failed ? "FAILED" : "PASSED", s_checks, s_failed, s_fired);
    return s_failed != 0;
}
