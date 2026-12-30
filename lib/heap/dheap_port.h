#pragma once

/*
 * The lock of a region: this core's interrupts are masked, then one word is taken. The interrupt level that was in
 * force is the caller's to keep, so it nests in a critical section of any scheduler and works before there is one.
 */

#include <stdint.h>

#if defined(__XTENSA__)

/* XCHAL_EXCM_LEVEL of the ESP32 and the ESP32-S3: the highest level a C interrupt handler runs at. */
#define DHEAP_XTENSA_LEVEL 3

static inline __attribute__((always_inline)) uint32_t dheap_mask(void)
{
    uint32_t ps;
    __asm__ volatile("rsil %0, %1" : "=a"(ps) : "i"(DHEAP_XTENSA_LEVEL) : "memory");
    return ps;
}

static inline __attribute__((always_inline)) void dheap_unmask(uint32_t ps)
{
    __asm__ volatile("wsr %0, ps; rsync" : : "a"(ps) : "memory");
}

#elif defined(__riscv)

#define DHEAP_MSTATUS_MIE "8"

static inline __attribute__((always_inline)) uint32_t dheap_mask(void)
{
    uint32_t was;
    __asm__ volatile("csrrci %0, mstatus, " DHEAP_MSTATUS_MIE : "=r"(was) : : "memory");
    return was;
}

static inline __attribute__((always_inline)) void dheap_unmask(uint32_t was)
{
    __asm__ volatile("csrs mstatus, %0" : : "r"(was & 8u) : "memory");
}

#elif defined(__arm__)

static inline __attribute__((always_inline)) uint32_t dheap_mask(void)
{
    uint32_t was;
    __asm__ volatile("mrs %0, primask\n\tcpsid i" : "=r"(was) : : "memory");
    return was;
}

static inline __attribute__((always_inline)) void dheap_unmask(uint32_t was)
{
    __asm__ volatile("msr primask, %0" : : "r"(was) : "memory");
}

#else

static inline uint32_t dheap_mask(void) { return 0; }
static inline void dheap_unmask(uint32_t was) { (void)was; }

#endif

/* DHEAP_ONE_CORE: a chip with one core and no atomic instruction. */
static inline __attribute__((always_inline)) uint32_t dheap_lock(uint32_t *word)
{
    uint32_t was = dheap_mask();
#ifndef DHEAP_ONE_CORE
    while (__atomic_exchange_n(word, 1u, __ATOMIC_ACQUIRE) != 0u) {
    }
#else
    (void)word;
#endif
    return was;
}

static inline __attribute__((always_inline)) void dheap_unlock(uint32_t *word, uint32_t was)
{
#ifndef DHEAP_ONE_CORE
    __atomic_store_n(word, 0u, __ATOMIC_RELEASE);
#else
    (void)word;
#endif
    dheap_unmask(was);
}
