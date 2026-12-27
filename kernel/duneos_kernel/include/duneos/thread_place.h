#pragma once

#include <stdint.h>

/*
 * Where an app's pthread runs, from what its pthread_attr_t asks for.
 *
 * The request is attr->schedparam.sched_priority: the low 8 bits are a priority, 0 meaning the
 * default one, and DUNEOS_SCHED_CORE(n) OR-ed in pins the thread to core n. The core hint is a
 * non-portable extension; a chip with one core ignores it. The priority is clamped to a ceiling
 * the caller derives from the WiFi task's, so an app can never be at or above the radio.
 *
 * Pure: tests/host/test_thread_place.c compiles the shipped source.
 */

#define DUNEOS_SCHED_PRIO_MASK   0xffu
#define DUNEOS_SCHED_CORE_SHIFT  8
#define DUNEOS_SCHED_CORE(n)     ((uint32_t)((n) + 1) << DUNEOS_SCHED_CORE_SHIFT)

typedef struct {
    int prio;   /* 0: keep the default priority */
    int core;   /* -1: no affinity */
} duneos_thread_place_t;

/* `ceiling` is the highest priority an app may ask for (the WiFi task's minus one); `ncores` the
 * chip's core count. A request above the ceiling is lowered to it, a core out of range or any
 * core on a single-core chip is dropped. */
duneos_thread_place_t duneos_thread_place(int request, int ceiling, int ncores);
