#pragma once
/* What this layer keeps with each task (osal_static_tcb_t.local), and the clocks. */
#include <stdint.h>
#include <time.h>

typedef struct posix_key_value {
    struct posix_key_value *next;
    uint32_t                key;
    const void             *value;
} posix_key_value_t;

/* Milliseconds from now to a CLOCK_REALTIME deadline, rounded up, 0 when it has passed. */
uint32_t posix_ms_until(const struct timespec *abstime);
