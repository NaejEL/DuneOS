/* The atomics the compiler calls by name (platform/esp_idf/esp_libc/atomic.c), with PSRAM kept from the instruction:
 * the lock is counted, so each operation is seen to go the way its address says. */
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

#include "duneos/osal.h"
#include "tassert.h"

_Alignas(8) unsigned char fake_psram[64];
static _Alignas(8) unsigned char g_internal[64];

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int             g_locked;

void osal_critical_enter_safe(osal_spinlock_t *l) { (void)l; pthread_mutex_lock(&g_lock); g_locked++; }
void osal_critical_exit_safe(osal_spinlock_t *l)  { (void)l; pthread_mutex_unlock(&g_lock); }

#define DECLARE(T, n)                                                                              \
    T    f_add##n(volatile void *, T, int) __asm__("__atomic_fetch_add_" #n);                       \
    T    sub_f##n(volatile void *, T, int) __asm__("__atomic_sub_fetch_" #n);                       \
    T    f_and##n(volatile void *, T, int) __asm__("__atomic_fetch_and_" #n);                       \
    T    or_f##n(volatile void *, T, int) __asm__("__atomic_or_fetch_" #n);                         \
    T    xor_f##n(volatile void *, T, int) __asm__("__atomic_xor_fetch_" #n);                       \
    T    nand_f##n(volatile void *, T, int) __asm__("__atomic_nand_fetch_" #n);                     \
    T    load##n(const volatile void *, int) __asm__("__atomic_load_" #n);                          \
    void store##n(volatile void *, T, int) __asm__("__atomic_store_" #n);                           \
    T    swap##n(volatile void *, T, int) __asm__("__atomic_exchange_" #n);                         \
    bool cas##n(volatile void *, void *, T, bool, int, int) __asm__("__atomic_compare_exchange_" #n); \
    static void run##n(void *at, bool locked)                                                      \
    {                                                                                             \
        const T top = (T)~(T)0;                                                                   \
        g_locked = 0;                                                                             \
        store##n(at, top, 5);                                                                     \
        CHECK(f_add##n(at, 3, 5) == top && load##n(at, 5) == 2);                                   \
        CHECK(sub_f##n(at, 4, 5) == (T)-2);                                                       \
        CHECK(f_and##n(at, 0x3c, 5) == (T)-2 && load##n(at, 5) == 0x3c);                           \
        CHECK(or_f##n(at, 0x41, 5) == 0x7d);                                                      \
        CHECK(xor_f##n(at, 0x0f, 5) == 0x72);                                                     \
        CHECK(nand_f##n(at, 0x12, 5) == (T)~(T)0x12);                                             \
        CHECK(swap##n(at, 7, 5) == (T)~(T)0x12);                                                  \
        T seen = 8;                                                                               \
        CHECK(!cas##n(at, &seen, 9, false, 5, 5) && seen == 7 && load##n(at, 5) == 7);             \
        CHECK(cas##n(at, &seen, 9, false, 5, 5) && load##n(at, 5) == 9);                           \
        CHECK_INT(g_locked, locked ? 14 : 0);                                                     \
    }

DECLARE(uint8_t, 1)
DECLARE(uint16_t, 2)
DECLARE(uint32_t, 4)
DECLARE(uint64_t, 8)
bool tas(volatile void *, int) __asm__("__atomic_test_and_set");

static void *adds(void *at)
{
    for (int i = 0; i < 50000; i++) f_add8(at, 0x100000001ull, 5);
    return NULL;
}

int main(void)
{
    run1(g_internal, false);
    run2(g_internal, false);
    run4(g_internal, false);
    run8(g_internal, true);
    run1(fake_psram, true);
    run2(fake_psram, true);
    run4(fake_psram, true);
    run8(fake_psram, true);

    fake_psram[63] = 0;
    CHECK(!tas(&fake_psram[63], 5));
    CHECK(tas(&fake_psram[63], 5));

    store8(g_internal, 0, 5);
    pthread_t t[4];
    for (int i = 0; i < 4; i++) pthread_create(&t[i], NULL, adds, g_internal);
    for (int i = 0; i < 4; i++) pthread_join(t[i], NULL);
    CHECK(load8(g_internal, 5) == 200000ull * 0x100000001ull);
    return t_report("test_libc_atomic");
}
