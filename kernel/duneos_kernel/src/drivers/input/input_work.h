#pragma once

#include <stdint.h>

/* One task for the input chips that need a bus transfer after their interrupt. */

#define INPUT_WORK_IDLE  UINT32_MAX

/* Runs in the task when any chip raised its line, and again after the milliseconds it
 * returns (INPUT_WORK_IDLE: only on an interrupt). */
typedef uint32_t (*input_work_fn)(void);

/* Calls `fn` when `irq_pin` falls. The first call starts the task and `fn` runs once at
 * once, for a line already low. 0 or -errno. Boot context only. */
int input_work_add(input_work_fn fn, int irq_pin);
