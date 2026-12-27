/*
 * rtos_internal.h — FreeRTOS's API answered over dsched: what the files of the adapter share. The API's own headers
 * are ESP-IDF's (or upstream's, in the PC tests); no line of FreeRTOS's kernel is compiled.
 */
#pragma once

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/list.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_attr.h"
/* Reached by an interrupt that may come while a flash write has the caches off. */
#define RTOS_ISR IRAM_ATTR
#else
#include "FreeRTOS.h"
#include "event_groups.h"
#include "list.h"
#include "queue.h"
#include "semphr.h"
#include "task.h"
#include "timers.h"
#define RTOS_ISR
#endif

#include "duneos/osal.h"
#include "dsched_internal.h"

static inline uint64_t rtos_us(TickType_t ticks)
{
    return ticks == portMAX_DELAY ? DSCHED_FOREVER : (uint64_t)ticks * (1000000u / configTICK_RATE_HZ);
}

/* False in an interrupt above the level the scheduler masks: it may have cut into the scheduler itself. The call is
 * then refused, with a line that gives its address (rtos_port.c). */
bool rtos_isr_level_ok(void);

/* The scheduler's state is set up; any number of calls. */
void rtos_ready(void);

/* This core's vectors and interrupt stack; among the first acts of each. */
void rtos_vectors_start(void);

/* start.c, on each core, once the chip is set up: neither returns. */
void rtos_start_core(void);
void rtos_start_other_core(void);

/* The conformance build, check.c. */
void rtos_check_ipi_sent(unsigned core);
void rtos_check_ipi_cleared(unsigned core);

/* A probe build, chip_state.c. */
void chip_state_take(void);
void chip_state_report(void);

/* The end of the start (start.c), on each core: neither returns. */
void rtos_start_core0(void);
void rtos_start_core1(void);

/* From the main task (system.c). */
void rtos_watchdog_start(void);

/* From the idle task of a core each time it has nothing to run: feeds the task watchdog. */
void rtos_idle_ran(unsigned core);

/* One line of klog: how much of the scheduler's own stacks was never used. */
void rtos_report_stacks(void);

/* No task runs on this core yet: ESP-IDF's start-up code uses locks and semaphores before the scheduler. */
static inline bool rtos_before_tasks(void)
{
    return dsched_current() == NULL;
}
