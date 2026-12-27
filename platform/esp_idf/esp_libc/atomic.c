/*
 * atomic.c — the atomic operations the compiler calls by name because the processor has no instruction for them:
 * 64-bit ones everywhere; 1, 2 and 4 bytes on a chip without atomics (ESP32-C3), and on one whose atomics must not
 * reach PSRAM (ESP32, ESP32-S3). There the instruction still serves internal RAM and the lock serves PSRAM, so a
 * variable always goes the same way. In internal RAM: an interrupt may use them during a flash write.
 */
#include <stdbool.h>
#include <stdint.h>

#include "duneos/osal.h"
#include "sdkconfig.h"
#include "soc/soc.h"

#if CONFIG_STDATOMIC_S32C1I_SPIRAM_WORKAROUND
#define SMALL 1
#define HARDWARE(p) (!((uintptr_t)(p) >= SOC_EXTRAM_DATA_LOW && (uintptr_t)(p) < SOC_EXTRAM_DATA_HIGH))
#elif defined(__riscv) && !defined(__riscv_atomic)
#define SMALL 1
#define HARDWARE(p) false
#else
#define SMALL 0
#define HARDWARE(p) false
#endif

/* The instruction exists for up to four bytes. */
#define BY_HARDWARE(n, p) ((n) <= 4 && HARDWARE(p))

/* The names are the compiler's own: the functions have others here and take these at the link. */
#define NAMED(name) __asm__("__atomic_" name)
#define SEQ __ATOMIC_SEQ_CST

static osal_spinlock_t s_lock = OSAL_SPINLOCK_INIT;

#define MODIFY(T, n, op, now)                                                             \
    static inline T modify_##op##_##n(volatile T *at, T v, bool after)                     \
    {                                                                                     \
        osal_critical_enter_safe(&s_lock);                                                \
        const T was = *at;                                                                \
        const T is = (T)(now);                                                            \
        *at = is;                                                                         \
        osal_critical_exit_safe(&s_lock);                                                 \
        return after ? is : was;                                                          \
    }                                                                                     \
    T fetch_##op##_##n(volatile T *at, T v, int order) NAMED("fetch_" #op "_" #n);         \
    T fetch_##op##_##n(volatile T *at, T v, int order)                                     \
    {                                                                                     \
        (void)order;                                                                      \
        if (BY_HARDWARE(n, at)) return __atomic_fetch_##op(at, v, SEQ);                    \
        return modify_##op##_##n(at, v, false);                                            \
    }                                                                                     \
    T op##_fetch_##n(volatile T *at, T v, int order) NAMED(#op "_fetch_" #n);              \
    T op##_fetch_##n(volatile T *at, T v, int order)                                       \
    {                                                                                     \
        (void)order;                                                                      \
        if (BY_HARDWARE(n, at)) return __atomic_##op##_fetch(at, v, SEQ);                  \
        return modify_##op##_##n(at, v, true);                                             \
    }

#define FAMILY(T, n)                                                                      \
    MODIFY(T, n, add, was + v)                                                            \
    MODIFY(T, n, sub, was - v)                                                            \
    MODIFY(T, n, and, was & v)                                                            \
    MODIFY(T, n, or, was | v)                                                             \
    MODIFY(T, n, xor, was ^ v)                                                            \
    MODIFY(T, n, nand, ~(was & v))                                                        \
    T load_##n(const volatile T *at, int order) NAMED("load_" #n);                         \
    T load_##n(const volatile T *at, int order)                                            \
    {                                                                                     \
        (void)order;                                                                      \
        if (BY_HARDWARE(n, at)) return __atomic_load_n(at, SEQ);                           \
        osal_critical_enter_safe(&s_lock);                                                \
        const T v = *at;                                                                  \
        osal_critical_exit_safe(&s_lock);                                                 \
        return v;                                                                         \
    }                                                                                     \
    void store_##n(volatile T *at, T v, int order) NAMED("store_" #n);                     \
    void store_##n(volatile T *at, T v, int order)                                         \
    {                                                                                     \
        (void)order;                                                                      \
        if (BY_HARDWARE(n, at)) {                                                         \
            __atomic_store_n(at, v, SEQ);                                                 \
            return;                                                                       \
        }                                                                                 \
        osal_critical_enter_safe(&s_lock);                                                \
        *at = v;                                                                          \
        osal_critical_exit_safe(&s_lock);                                                 \
    }                                                                                     \
    T exchange_##n(volatile T *at, T v, int order) NAMED("exchange_" #n);                  \
    T exchange_##n(volatile T *at, T v, int order)                                         \
    {                                                                                     \
        (void)order;                                                                      \
        if (BY_HARDWARE(n, at)) return __atomic_exchange_n(at, v, SEQ);                    \
        osal_critical_enter_safe(&s_lock);                                                \
        const T was = *at;                                                                \
        *at = v;                                                                          \
        osal_critical_exit_safe(&s_lock);                                                 \
        return was;                                                                       \
    }                                                                                     \
    bool compare_exchange_##n(volatile T *at, T *seen, T v, bool weak, int ok, int no)     \
        NAMED("compare_exchange_" #n);                                                    \
    bool compare_exchange_##n(volatile T *at, T *seen, T v, bool weak, int ok, int no)     \
    {                                                                                     \
        (void)weak;                                                                       \
        (void)ok;                                                                         \
        (void)no;                                                                         \
        if (BY_HARDWARE(n, at)) return __atomic_compare_exchange_n(at, seen, v, false, SEQ, SEQ); \
        osal_critical_enter_safe(&s_lock);                                                \
        const T    was  = *at;                                                            \
        const bool same = was == *seen;                                                   \
        if (same) *at = v;                                                                \
        osal_critical_exit_safe(&s_lock);                                                 \
        if (!same) *seen = was;                                                           \
        return same;                                                                      \
    }

FAMILY(uint64_t, 8)

#if SMALL
FAMILY(uint8_t, 1)
FAMILY(uint16_t, 2)
FAMILY(uint32_t, 4)

bool test_and_set(volatile uint8_t *at, int order) NAMED("test_and_set");
bool test_and_set(volatile uint8_t *at, int order)
{
    return exchange_1(at, 1, order) != 0;
}
#endif
