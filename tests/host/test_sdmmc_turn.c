/* The turns of the two slots (arch/riscv32/hal/ll_sdmmc_turn.h), the shipped file, with two real threads. */
#include "ll_sdmmc_turn.h"
#include "tassert.h"

#include <pthread.h>
#include <stdatomic.h>
#include <string.h>
#include <time.h>

static osal_spinlock_t s_lock = OSAL_SPINLOCK_INIT;
static ll_sdmmc_turn_t t;
static atomic_int  inside, clashes, refused[2], worst[2];
static atomic_uint made[2];
static atomic_bool stop;

static void hold(unsigned us) { nanosleep(&(struct timespec){ .tv_nsec = us * 1000l }, NULL); }

typedef struct { unsigned slot, us, rest; } load_t;

static void *busy(void *arg)
{
    const load_t *l = arg;
    unsigned other = l->slot ^ 1u;
    while (!atomic_load(&stop)) {
        unsigned before = atomic_load(&made[other]);
        if (ll_sdmmc_turn_take(&t, l->slot, 2000) != 0) { atomic_fetch_add(&refused[l->slot], 1); continue; }
        int passed = (int)(atomic_load(&made[other]) - before);
        if (passed > atomic_load(&worst[l->slot])) atomic_store(&worst[l->slot], passed);
        if (atomic_fetch_add(&inside, 1) != 0) atomic_fetch_add(&clashes, 1);
        hold(l->us);
        atomic_fetch_sub(&inside, 1);
        atomic_fetch_add(&made[l->slot], 1);
        ll_sdmmc_turn_give(&t, l->slot);
        if (l->rest) hold(l->rest);
    }
    return NULL;
}

int main(void)
{
    CHECK_INT(ll_sdmmc_turn_init(&t, &s_lock), 0);
    /* both without a pause, then one with; a slow slot 0 and a quick slot 1, as the card and the chip */
    for (int round = 0; round < 3; round++) {
        load_t a = { 0, 400, round == 1 ? 300 : 0 }, b = { 1, 20, round == 2 ? 100 : 0 };
        atomic_store(&stop, false);
        pthread_t p[2];
        pthread_create(&p[0], NULL, busy, &a);
        pthread_create(&p[1], NULL, busy, &b);
        hold(400000);
        atomic_store(&stop, true);
        pthread_join(p[0], NULL);
        pthread_join(p[1], NULL);
    }
    CHECK_INT(atomic_load(&clashes), 0);
    CHECK_INT(atomic_load(&refused[0]) + atomic_load(&refused[1]), 0);
    CHECK(atomic_load(&made[0]) > 300 && atomic_load(&made[1]) > 300);
    /* The one under way, and one that ended between the reading of the count and the request. */
    CHECK(atomic_load(&worst[0]) <= 2);
    CHECK(atomic_load(&worst[1]) <= 2);
    printf("turns made: %u and %u; the other's transfers seen in one wait, at most: %d and %d\n",
           atomic_load(&made[0]), atomic_load(&made[1]), atomic_load(&worst[0]), atomic_load(&worst[1]));

    /* A turn that is not given back: the wait ends, and nothing of it is left over. */
    CHECK_INT(ll_sdmmc_turn_take(&t, 0, 10), 0);
    CHECK_INT(ll_sdmmc_turn_take(&t, 1, 30), -ETIMEDOUT);
    ll_sdmmc_turn_give(&t, 0);
    CHECK_INT(t.owner, -1);
    CHECK_INT(ll_sdmmc_turn_take(&t, 1, 10), 0);
    CHECK_INT(ll_sdmmc_turn_take(&t, 0, 30), -ETIMEDOUT);
    ll_sdmmc_turn_give(&t, 1);
    CHECK_INT(ll_sdmmc_turn_take(&t, 0, 10), 0);
    ll_sdmmc_turn_give(&t, 0);
    return t_report("test_sdmmc_turn");
}
