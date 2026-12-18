#include <pthread.h>
#include <sched.h>

#include "tf.h"

#define WORKERS  3
#define ROUNDS   5
#define STEPS    1500
#define YIELD_EVERY 25

static float series(int id)
{
    float x = 1.0f + 0.125f * (float)id;
    float y = 0.5f * (float)(id + 1);
    for (int i = 0; i < STEPS; i++) {
        x = x * 0.9999f + y * 0.001f;
        y = y * 1.0001f - x * 0.0005f;
        if (i % YIELD_EVERY == 0) sched_yield();
    }
    return x * y;
}

static uint32_t s_ref[WORKERS + 1];
static uint32_t s_got[WORKERS + 1][ROUNDS];

static void *worker(void *arg)
{
    int id = (int)(intptr_t)arg;
    for (int r = 0; r < ROUNDS; r++) s_got[id][r] = tf_bits(series(id));
    return NULL;
}

int tf_threads(void)
{
    for (int id = 0; id <= WORKERS; id++) s_ref[id] = tf_bits(series(id));

    pthread_t t[WORKERS];
    int started = 0;
    for (int id = 1; id <= WORKERS; id++) {
        if (pthread_create(&t[id - 1], NULL, worker, (void *)(intptr_t)id) != 0) break;
        started++;
    }
    tf_check(started == WORKERS, "three pthreads started", (uint32_t)started, WORKERS);

    worker((void *)(intptr_t)0);
    for (int i = 0; i < started; i++) pthread_join(t[i], NULL);

    for (int id = 0; id <= started; id++) {
        for (int r = 0; r < ROUNDS; r++) {
            tf_check(s_got[id][r] == s_ref[id], id == 0 ? "main series" : "pthread series",
                     s_got[id][r], s_ref[id]);
        }
    }
    return tf_failed();
}
